// macOS desktop platform layer for the native host. Uses Cocoa/AppKit for the
// window, events, text input (NSTextInputClient) and dialogs, CoreAudio
// AudioUnit for playback, and wgpu Metal through the shared Rust presenter
// (attached to the content view's CAMetalLayer).
#include "macos_internal.h"
#include "AudioCallbackLifetime.h"
#include "macos_output.h"

#include "tjsCommHead.h"
#include "Platform.h"
#include "PlatformView.h"
#include "PlatformAudio.h"
#include "PlatformFile.h"
#include "WaveFormatConverter.h"
#include "common/PlatformServices.h"
#include "common/HostUi.h"
#include "common/PlatformPump.h"
#include "RustBridge.h"
#include "TVPDebug.h"
#include "TVPStorage.h"
#include "TVPSystem.h"
#include "TVPCompositor.h"
#include "tvpinputdefs.h"

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>

#include <dispatch/dispatch.h>
#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

@class KRContentView;
@class KRWindow;
@class KRWindowDelegate;

@interface KRContentView : NSView <NSTextInputClient>
{
    NSString* _markedText;
    NSRange _markedRange;
    NSRange _selectedRange;
    BOOL _hasMarkedText;
    NSTrackingArea* _trackingArea;
    BOOL _layerHosting;
}
- (void)updateLayerGeometry;
@end

@interface KRWindow : NSWindow
@end

@interface KRWindowDelegate : NSObject <NSWindowDelegate, NSApplicationDelegate>
@end

// Strong references owned by the host (ARC). NSWindow.delegate and
// NSApplication.delegate are weak, so the delegate is retained separately and
// cleared only after the window no longer references it.
static KRContentView* g_contentView = nil;
static KRWindow* g_window = nil;
static KRWindowDelegate* g_windowDelegate = nil;

namespace
{
std::string g_title = "TVP Engine";
bool g_fullscreen = false;
bool g_fullscreenApplied = false;
NSRect g_savedFrame;
NSUInteger g_savedStyleMask = 0;
NSInteger g_savedLevel = 0;
uint64_t g_outputGeneration = 1;
std::atomic<uint64_t> g_session{0};
std::atomic<uint64_t> g_wakeSequence{0};
std::atomic<bool> g_appReady{false};
std::atomic<bool> g_textInputEnabled{true};
std::mutex g_pumpMutex;
std::condition_variable g_pumpCv;
bool g_quitPosted = false;
bool g_inBackground = false;
bool g_foregroundPending = false;
uint64_t g_foregroundPendingAt = 0;
int g_lastLogicalW = 0;
int g_lastLogicalH = 0;
int g_lastPixelW = 0;
int g_lastPixelH = 0;
std::atomic<int> g_cachedLogicalW{0};
std::atomic<int> g_cachedLogicalH{0};
std::atomic<int> g_cachedPixelW{0};
std::atomic<int> g_cachedPixelH{0};

uint64_t NowMs()
{
    using clock = std::chrono::steady_clock;
    static const clock::time_point start = clock::now();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start).count());
}

NSString* KrNSStringFromUtf8(const std::string& text)
{
    if (text.empty())
        return @"";
    NSString* value = [[NSString alloc] initWithBytes:text.data()
                                               length:text.size()
                                             encoding:NSUTF8StringEncoding];
    return value ? value : @"";
}

std::string KrStdStringFromNSString(NSString* text)
{
    if (!text)
        return {};
    NSData* data = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
    if (!data || data.length == 0)
        return {};
    return std::string(static_cast<const char*>(data.bytes), data.length);
}

void KrPostLifecycle(krkrwgpu3::EventType type)
{
    const bool background = type == krkrwgpu3::EventType::EnterBackground;
    if (background)
        g_foregroundPending = false;
    if (background == g_inBackground)
        return;
    g_inBackground = background;
    if (!background)
        g_foregroundPending = false;
    krkrwgpu3::EngineEvent event;
    event.type = type;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    krkrwgpu3::mac::PostEvent(event);
}

void KrScheduleForeground()
{
    if (g_window && [g_window isMiniaturized])
    {
        // Wait for the deminiaturize animation (windowDidDeminiaturize:) or a
        // bounded fallback before telling the scheduler to resume presenting.
        g_foregroundPending = true;
        g_foregroundPendingAt = NowMs();
        return;
    }
    g_foregroundPending = false;
    KrPostLifecycle(krkrwgpu3::EventType::EnterForeground);
}

void KrFlushPendingForeground()
{
    if (!g_foregroundPending)
        return;
    if (g_window && NowMs() - g_foregroundPendingAt < 500)
        return;
    g_foregroundPending = false;
    KrPostLifecycle(krkrwgpu3::EventType::EnterForeground);
}

void KrPostCloseEvent()
{
    if (g_quitPosted)
        return;
    g_quitPosted = true;
    krkrwgpu3::EngineEvent event;
    event.type = krkrwgpu3::EventType::Close;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    krkrwgpu3::mac::PostEvent(event);
}

void KrRefreshCloseGuard()
{
    if (!g_quitPosted)
        return;
    const uint64_t id = krkrwgpu3::mac::SessionId();
    if (!id || kr_session_pending_quit(id) == 0)
        g_quitPosted = false;
}

void KrPostTextInputString(NSString* text)
{
    if (!text || !g_textInputEnabled.load(std::memory_order_acquire))
        return;
    NSData* data = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    if (!data || data.length == 0)
        return;
    krkrwgpu3::EngineEvent event;
    event.type = krkrwgpu3::EventType::TextInput;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    event.text.assign(static_cast<const char*>(data.bytes), data.length);
    krkrwgpu3::mac::PostEvent(event);
}

krkrwgpu3::EngineEvent KrMakePointerEvent(krkrwgpu3::EventType type, float x, float y)
{
    krkrwgpu3::EngineEvent event;
    event.type = type;
    event.phase = type == krkrwgpu3::EventType::PointerDown
                      ? krkrwgpu3::InputPhase::Down
                      : (type == krkrwgpu3::EventType::PointerUp
                             ? krkrwgpu3::InputPhase::Up
                             : krkrwgpu3::InputPhase::Move);
    event.timestampNs = krkrwgpu3::platform::NowNs();
    event.deviceId = 1;
    event.pointerId = 0;
    event.space = krkrwgpu3::CoordinateSpace::Normalized;
    event.x = std::clamp(x, 0.0f, 1.0f);
    event.y = std::clamp(y, 0.0f, 1.0f);
    return event;
}

void KrPostPointerEvent(krkrwgpu3::EventType type, NSEvent* event)
{
    if (!g_contentView || !event)
        return;
    NSPoint point = [g_contentView convertPoint:event.locationInWindow fromView:nil];
    NSRect bounds = g_contentView.bounds;
    const float width = bounds.size.width > 0 ? static_cast<float>(bounds.size.width) : 1.0f;
    const float height = bounds.size.height > 0 ? static_cast<float>(bounds.size.height) : 1.0f;
    const float nx =
        static_cast<float>((point.x - bounds.origin.x) / static_cast<double>(width));
    const float ny = 1.0f - static_cast<float>(
                                (point.y - bounds.origin.y) / static_cast<double>(height));
    krkrwgpu3::mac::PostEvent(KrMakePointerEvent(type, nx, ny));
}

// macOS hardware virtual key codes -> USB HID usage ids (the engine's
// scancode convention: A-Z=4..29, 0-9=30..39, Return=40, Escape=41,
// Backspace=42, Tab=43, Space=44, F1-F12=58..69, arrows=79..82).
int KrScancodeFromMacKey(unsigned short keyCode)
{
    switch (keyCode)
    {
        case 0x00: return 4;   // A
        case 0x01: return 22;  // S
        case 0x02: return 7;   // D
        case 0x03: return 9;   // F
        case 0x04: return 11;  // H
        case 0x05: return 10;  // G
        case 0x06: return 29;  // Z
        case 0x07: return 27;  // X
        case 0x08: return 6;   // C
        case 0x09: return 25;  // V
        case 0x0B: return 5;   // B
        case 0x0C: return 20;  // Q
        case 0x0D: return 26;  // W
        case 0x0E: return 8;   // E
        case 0x0F: return 21;  // R
        case 0x10: return 28;  // Y
        case 0x11: return 23;  // T
        case 0x12: return 30;  // 1
        case 0x13: return 31;  // 2
        case 0x14: return 32;  // 3
        case 0x15: return 33;  // 4
        case 0x16: return 35;  // 6
        case 0x17: return 34;  // 5
        case 0x18: return 46;  // =
        case 0x19: return 38;  // 9
        case 0x1A: return 36;  // 7
        case 0x1B: return 45;  // -
        case 0x1C: return 37;  // 8
        case 0x1D: return 39;  // 0
        case 0x1E: return 48;  // ]
        case 0x1F: return 18;  // O
        case 0x20: return 24;  // U
        case 0x21: return 47;  // [
        case 0x22: return 12;  // I
        case 0x23: return 19;  // P
        case 0x24: return 40;  // Return
        case 0x25: return 15;  // L
        case 0x26: return 13;  // J
        case 0x27: return 52;  // '
        case 0x28: return 14;  // K
        case 0x29: return 51;  // ;
        case 0x2A: return 49;  // backslash
        case 0x2B: return 54;  // ,
        case 0x2C: return 56;  // /
        case 0x2D: return 17;  // N
        case 0x2E: return 16;  // M
        case 0x2F: return 55;  // .
        case 0x30: return 43;  // Tab
        case 0x31: return 44;  // Space
        case 0x32: return 53;  // `
        case 0x33: return 42;  // Delete (Backspace)
        case 0x35: return 41;  // Escape
        case 0x36: return 231; // Right Command
        case 0x37: return 227; // Command
        case 0x38: return 225; // Left Shift
        case 0x39: return 57;  // Caps Lock
        case 0x3A: return 226; // Left Option
        case 0x3B: return 224; // Left Control
        case 0x3C: return 229; // Right Shift
        case 0x3D: return 230; // Right Option
        case 0x3E: return 228; // Right Control
        case 0x40: return 108; // F17
        case 0x41: return 99;  // Keypad Decimal
        case 0x43: return 85;  // Keypad Multiply
        case 0x45: return 87;  // Keypad Plus
        case 0x47: return 83;  // Keypad Clear / Num Lock
        case 0x4B: return 84;  // Keypad Divide
        case 0x4C: return 88;  // Keypad Enter
        case 0x4E: return 86;  // Keypad Minus
        case 0x4F: return 109; // F18
        case 0x50: return 110; // F19
        case 0x51: return 103; // Keypad Equals
        case 0x52: return 98;  // Keypad 0
        case 0x53: return 89;  // Keypad 1
        case 0x54: return 90;  // Keypad 2
        case 0x55: return 91;  // Keypad 3
        case 0x56: return 92;  // Keypad 4
        case 0x57: return 93;  // Keypad 5
        case 0x58: return 94;  // Keypad 6
        case 0x59: return 95;  // Keypad 7
        case 0x5A: return 111; // F20
        case 0x5B: return 96;  // Keypad 8
        case 0x5C: return 97;  // Keypad 9
        case 0x60: return 62;  // F5
        case 0x61: return 63;  // F6
        case 0x62: return 64;  // F7
        case 0x63: return 60;  // F3
        case 0x64: return 65;  // F8
        case 0x65: return 66;  // F9
        case 0x67: return 68;  // F11
        case 0x69: return 104; // F13
        case 0x6A: return 107; // F16
        case 0x6B: return 105; // F14
        case 0x6D: return 67;  // F10
        case 0x6F: return 69;  // F12
        case 0x71: return 106; // F15
        case 0x72: return 73;  // Help / Insert
        case 0x73: return 74;  // Home
        case 0x74: return 75;  // Page Up
        case 0x75: return 76;  // Forward Delete
        case 0x76: return 61;  // F4
        case 0x77: return 77;  // End
        case 0x78: return 59;  // F2
        case 0x79: return 78;  // Page Down
        case 0x7A: return 58;  // F1
        case 0x7B: return 80;  // Left Arrow
        case 0x7C: return 79;  // Right Arrow
        case 0x7D: return 81;  // Down Arrow
        case 0x7E: return 82;  // Up Arrow
        default: return 0;
    }
}

int KrModFromFlags(NSEventModifierFlags flags)
{
    int mod = 0;
    if (flags & NSEventModifierFlagShift)
        mod |= 0x0001;
    if (flags & NSEventModifierFlagControl)
        mod |= 0x0040;
    if (flags & NSEventModifierFlagOption)
        mod |= 0x0100;
    if (flags & NSEventModifierFlagCommand)
        mod |= 0x0400;
    if (flags & NSEventModifierFlagCapsLock)
        mod |= 0x2000;
    return mod;
}

void KrPostKeyEvent(krkrwgpu3::EventType type, int scancode, NSEventModifierFlags flags)
{
    if (scancode == 0)
        return;
    krkrwgpu3::EngineEvent event;
    event.type = type;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    event.scancode = scancode;
    event.keycode = TVPConvertKeyCodeToVKCode(scancode);
    event.mod = KrModFromFlags(flags);
    krkrwgpu3::mac::PostEvent(event);
}

bool g_modifierPressed[256] = {};

void KrResetModifierState()
{
    std::memset(g_modifierPressed, 0, sizeof(g_modifierPressed));
}

void KrHandleFlagsChanged(unsigned short keyCode, NSEventModifierFlags flags)
{
    const int scancode = KrScancodeFromMacKey(keyCode);
    if (scancode == 0)
        return;
    switch (keyCode)
    {
        case 0x36:
        case 0x37:
        case 0x38:
        case 0x39:
        case 0x3A:
        case 0x3B:
        case 0x3C:
        case 0x3D:
        case 0x3E:
            break;
        default:
            return;
    }
    const size_t index = static_cast<size_t>(keyCode & 0xFFu);
    const bool pressed = !g_modifierPressed[index];
    g_modifierPressed[index] = pressed;
    KrPostKeyEvent(pressed ? krkrwgpu3::EventType::KeyDown : krkrwgpu3::EventType::KeyUp,
                   scancode, flags);
}

int KrKeyNameToScancode(const std::string& raw)
{
    if (raw.empty())
        return 0;
    if (raw.size() == 1)
    {
        const unsigned char ch = static_cast<unsigned char>(raw[0]);
        const char lower = static_cast<char>(std::tolower(ch));
        if (lower >= 'a' && lower <= 'z')
            return 4 + (lower - 'a');
        if (ch >= '1' && ch <= '9')
            return 30 + (ch - '1');
        if (ch == '0')
            return 39;
        switch (ch)
        {
            case '-': return 45;
            case '=': return 46;
            case '[': return 47;
            case ']': return 48;
            case '\\': return 49;
            case ';': return 51;
            case '\'': return 52;
            case '`': return 53;
            case ',': return 54;
            case '.': return 55;
            case '/': return 56;
            default: return 0;
        }
    }
    std::string name;
    for (unsigned char ch : raw)
    {
        if (std::isalnum(ch))
            name.push_back(static_cast<char>(std::tolower(ch)));
    }
    if (name.empty())
        return 0;
    if (name == "return" || name == "enter")
        return 40;
    if (name == "escape" || name == "esc")
        return 41;
    if (name == "backspace" || name == "back")
        return 42;
    if (name == "tab")
        return 43;
    if (name == "space" || name == "spacebar")
        return 44;
    if (name == "delete" || name == "del" || name == "forwarddelete")
        return 76;
    if (name == "insert" || name == "ins")
        return 73;
    if (name == "home")
        return 74;
    if (name == "end")
        return 77;
    if (name == "pageup" || name == "pgup")
        return 75;
    if (name == "pagedown" || name == "pgdn")
        return 78;
    if (name == "up" || name == "uparrow")
        return 82;
    if (name == "down" || name == "downarrow")
        return 81;
    if (name == "left" || name == "leftarrow")
        return 80;
    if (name == "right" || name == "rightarrow")
        return 79;
    if (name == "capslock")
        return 57;
    if (name == "leftshift" || name == "lshift" || name == "shift")
        return 225;
    if (name == "rightshift" || name == "rshift")
        return 229;
    if (name == "leftctrl" || name == "leftcontrol" || name == "lctrl" || name == "ctrl" ||
        name == "control")
        return 224;
    if (name == "rightctrl" || name == "rightcontrol" || name == "rctrl")
        return 228;
    if (name == "leftalt" || name == "leftoption" || name == "lalt" || name == "alt" ||
        name == "option")
        return 226;
    if (name == "rightalt" || name == "rightoption" || name == "ralt")
        return 230;
    if (name.size() == 4 && name.rfind("key", 0) == 0)
        return KrKeyNameToScancode(std::string(1, name[3]));
    if (name.size() >= 2 && name[0] == 'f')
    {
        const int number = std::atoi(name.c_str() + 1);
        if (number >= 1 && number <= 12)
            return 58 + (number - 1);
    }
    return 0;
}

void KrComputeWindowSizes(int& logicalW, int& logicalH, int& pixelW, int& pixelH)
{
    logicalW = logicalH = pixelW = pixelH = 0;
    if (!g_window || !g_contentView || ![NSThread isMainThread])
        return;
    const NSRect bounds = g_contentView.bounds;
    logicalW = static_cast<int>(std::lround(bounds.size.width));
    logicalH = static_cast<int>(std::lround(bounds.size.height));
    const NSRect backing = [g_contentView convertRectToBacking:bounds];
    pixelW = static_cast<int>(std::lround(backing.size.width));
    pixelH = static_cast<int>(std::lround(backing.size.height));
    if (pixelW <= 0 || pixelH <= 0)
    {
        CGFloat scale = g_window.backingScaleFactor;
        if (scale <= 0.0)
            scale = 1.0;
        pixelW = static_cast<int>(std::lround(logicalW * scale));
        pixelH = static_cast<int>(std::lround(logicalH * scale));
    }
}

void WindowLogicalSize(int& w, int& h)
{
    w = h = 0;
    if ([NSThread isMainThread] && g_contentView)
    {
        const NSRect bounds = g_contentView.bounds;
        w = static_cast<int>(std::lround(bounds.size.width));
        h = static_cast<int>(std::lround(bounds.size.height));
    }
    if (w <= 0 || h <= 0)
    {
        w = g_cachedLogicalW.load(std::memory_order_acquire);
        h = g_cachedLogicalH.load(std::memory_order_acquire);
    }
}

void WindowPixelSize(int& w, int& h)
{
    w = h = 0;
    if ([NSThread isMainThread] && g_window && g_contentView)
    {
        const NSRect bounds = g_contentView.bounds;
        const int lw = static_cast<int>(std::lround(bounds.size.width));
        const int lh = static_cast<int>(std::lround(bounds.size.height));
        const NSRect backing = [g_contentView convertRectToBacking:bounds];
        w = static_cast<int>(std::lround(backing.size.width));
        h = static_cast<int>(std::lround(backing.size.height));
        if ((w <= 0 || h <= 0) && lw > 0 && lh > 0)
        {
            CGFloat scale = g_window.backingScaleFactor;
            if (scale <= 0.0)
                scale = 1.0;
            w = static_cast<int>(std::lround(lw * scale));
            h = static_cast<int>(std::lround(lh * scale));
        }
    }
    if (w <= 0 || h <= 0)
    {
        w = g_cachedPixelW.load(std::memory_order_acquire);
        h = g_cachedPixelH.load(std::memory_order_acquire);
    }
}

void KrSyncWindowSize(bool force)
{
    if (!g_window || !g_contentView || ![NSThread isMainThread])
        return;
    int lw = 0, lh = 0, pw = 0, ph = 0;
    KrComputeWindowSizes(lw, lh, pw, ph);
    if (lw <= 0 || lh <= 0)
        return;
    if (!force && lw == g_lastLogicalW && lh == g_lastLogicalH && pw == g_lastPixelW &&
        ph == g_lastPixelH)
        return;
    g_lastLogicalW = lw;
    g_lastLogicalH = lh;
    g_lastPixelW = pw;
    g_lastPixelH = ph;
    g_cachedLogicalW.store(lw, std::memory_order_release);
    g_cachedLogicalH.store(lh, std::memory_order_release);
    g_cachedPixelW.store(pw, std::memory_order_release);
    g_cachedPixelH.store(ph, std::memory_order_release);
    TVPConsoleLog("[KRKRWGPU3] native size logical=%dx%d pixel=%dx%d", lw, lh, pw, ph);
    if (pw > 0 && ph > 0)
    {
        krkrwgpu3::mac::ResizeOutput(pw, ph);
        krkrwgpu3::EngineEvent event;
        event.type = krkrwgpu3::EventType::Resize;
        event.timestampNs = krkrwgpu3::platform::NowNs();
        event.logicalW = lw;
        event.logicalH = lh;
        event.pixelsW = pw;
        event.pixelsH = ph;
        krkrwgpu3::mac::PostEvent(event);
    }
}

void KrPostWakeEvent()
{
    if (!NSApp)
        return;
    NSEvent* event =
        [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                           location:NSZeroPoint
                     modifierFlags:0
                         timestamp:[[NSProcessInfo processInfo] systemUptime]
                      windowNumber:0
                           context:nil
                            subtype:0
                              data1:0
                              data2:0];
    if (event)
        [NSApp postEvent:event atStart:NO];
}

void KrWakeOnMain(void*)
{
    if (g_appReady.load(std::memory_order_acquire))
        KrPostWakeEvent();
}

void KrInstallMainMenu()
{
    NSMenu* mainMenu = [[NSMenu alloc] initWithTitle:@""];
    NSMenuItem* appMenuItem = [[NSMenuItem alloc] initWithTitle:@""
                                                         action:nil
                                                  keyEquivalent:@""];
    [mainMenu addItem:appMenuItem];
    NSMenu* appMenu = [[NSMenu alloc] initWithTitle:@"TVP Engine"];
    NSMenuItem* quitItem = [[NSMenuItem alloc] initWithTitle:@"Quit TVP Engine"
                                                      action:@selector(terminate:)
                                               keyEquivalent:@"q"];
    [appMenu addItem:quitItem];
    [appMenuItem setSubmenu:appMenu];

    NSMenuItem* editMenuItem = [[NSMenuItem alloc] initWithTitle:@""
                                                          action:nil
                                                   keyEquivalent:@""];
    [mainMenu addItem:editMenuItem];
    NSMenu* editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Cut"
                                                 action:@selector(cut:)
                                          keyEquivalent:@"x"]];
    [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Copy"
                                                 action:@selector(copy:)
                                          keyEquivalent:@"c"]];
    [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Paste"
                                                 action:@selector(paste:)
                                          keyEquivalent:@"v"]];
    [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Select All"
                                                 action:@selector(selectAll:)
                                          keyEquivalent:@"a"]];
    [editMenuItem setSubmenu:editMenu];
    [NSApp setMainMenu:mainMenu];
}

void KrPumpNativeEvents()
{
    if (!NSApp)
        return;
    for (int i = 0; i < 512; ++i)
    {
        NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                             untilDate:[NSDate distantPast]
                                                inMode:NSDefaultRunLoopMode
                                               dequeue:YES];
        if (!event)
            break;
        if (event.type == NSEventTypeApplicationDefined)
            continue;
        [NSApp sendEvent:event];
    }
}

bool KrWaitNativeEvent(int timeoutMs)
{
    if (!NSApp || timeoutMs <= 0)
        return false;
    const NSTimeInterval seconds = static_cast<NSTimeInterval>(timeoutMs) / 1000.0;
    NSDate* until = [NSDate dateWithTimeIntervalSinceNow:seconds];
    NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                         untilDate:until
                                            inMode:NSDefaultRunLoopMode
                                           dequeue:YES];
    if (!event)
        return false;
    if (event.type == NSEventTypeApplicationDefined)
        return false;
    [NSApp sendEvent:event];
    return true;
}

void KrDestroyHostObjects()
{
    if (![NSThread isMainThread])
        return;
    @autoreleasepool
    {
        if (g_window)
        {
            [g_window setDelegate:nil];
            [g_window orderOut:nil];
            [g_window close];
        }
        if (NSApp)
            NSApp.delegate = nil;
        g_contentView = nil;
        g_windowDelegate = nil;
        g_window = nil;
    }
}

// Test-only automation driven directly through EngineEvent posting (and native
// window operations) so the complete game uses the same Rust session queue.
enum class AutoKind
{
    Click,
    Key,
    Shot,
    Quit,
    Resize,
    Minimize,
    Restore
};

struct AutoAction
{
    double atSec = 0.0;
    AutoKind kind = AutoKind::Shot;
    float nx = 0.0f;
    float ny = 0.0f;
    int scancode = 0;
    int width = 0;
    int height = 0;
    std::string shotPath;
};

void CaptureWindowToFile(const std::string& path)
{
    std::vector<uint8_t> rgba;
    int frameW = 0, frameH = 0;
    if (krkrwgpu3::mac::CaptureOutputFrame(rgba, frameW, frameH) && !rgba.empty())
    {
        CFDataRef data = CFDataCreate(nullptr, rgba.data(), static_cast<CFIndex>(rgba.size()));
        CGDataProviderRef provider = data ? CGDataProviderCreateWithCFData(data) : nullptr;
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        CGImageRef image = (provider && space)
            ? CGImageCreate(static_cast<size_t>(frameW), static_cast<size_t>(frameH), 8, 32,
                            static_cast<size_t>(frameW) * 4, space,
                            kCGBitmapByteOrderDefault | kCGImageAlphaLast, provider, nullptr,
                            false, kCGRenderingIntentDefault)
            : nullptr;
        if (image)
        {
            NSURL* fileUrl = [NSURL fileURLWithPath:KrNSStringFromUtf8(path)];
            CGImageDestinationRef dest = CGImageDestinationCreateWithURL(
                (__bridge CFURLRef)fileUrl, CFSTR("public.png"), 1, nullptr);
            bool ok = false;
            if (dest)
            {
                CGImageDestinationAddImage(dest, image, nullptr);
                ok = CGImageDestinationFinalize(dest);
                CFRelease(dest);
            }
            TVPConsoleLog("[KRKRWGPU3] screenshot %s size=%dx%d ok=%d (frame)", path.c_str(),
                          frameW, frameH, ok ? 1 : 0);
            CGImageRelease(image);
        }
        if (space)
            CGColorSpaceRelease(space);
        if (provider)
            CGDataProviderRelease(provider);
        if (data)
            CFRelease(data);
        if (image)
            return;
    }
    if (!g_window)
        return;
    const long number = static_cast<long>([g_window windowNumber]);
    using CaptureFn = CGImageRef (*)(CGRect, CGWindowListOption, CGWindowID, CGWindowImageOption);
    CaptureFn capture =
        reinterpret_cast<CaptureFn>(dlsym(RTLD_DEFAULT, "CGWindowListCreateImage"));
    CGImageRef image = capture ? capture(CGRectNull, kCGWindowListOptionIncludingWindow,
                                         static_cast<CGWindowID>(number),
                                         kCGWindowImageBoundsIgnoreFraming)
                               : nullptr;
    if (!image)
    {
        TVPConsoleLog("[KRKRWGPU3] screenshot %s window=%ld failed (CGWindowListCreateImage)",
                      path.c_str(), number);
        return;
    }
    NSURL* fileUrl = [NSURL fileURLWithPath:KrNSStringFromUtf8(path)];
    CGImageDestinationRef dest = CGImageDestinationCreateWithURL(
        (__bridge CFURLRef)fileUrl, CFSTR("public.png"), 1, nullptr);
    if (dest)
    {
        CGImageDestinationAddImage(dest, image, nullptr);
        const bool ok = CGImageDestinationFinalize(dest);
        CFRelease(dest);
        TVPConsoleLog("[KRKRWGPU3] screenshot %s window=%ld size=%zux%zu ok=%d", path.c_str(),
                      number, CGImageGetWidth(image), CGImageGetHeight(image), ok ? 1 : 0);
    }
    CGImageRelease(image);
}

std::vector<AutoAction> g_autoActions;
size_t g_autoIndex = 0;
double g_autoStart = 0.0;

void AddClick(std::vector<AutoAction>& list, double atSec, float nx, float ny)
{
    AutoAction action;
    action.atSec = atSec;
    action.kind = AutoKind::Click;
    action.nx = nx;
    action.ny = ny;
    list.push_back(action);
}

void AddQuit(std::vector<AutoAction>& list, double atSec)
{
    AutoAction action;
    action.atSec = atSec;
    action.kind = AutoKind::Quit;
    list.push_back(action);
}

void AddKey(std::vector<AutoAction>& list, double atSec, int scancode)
{
    if (scancode == 0)
        return;
    AutoAction action;
    action.atSec = atSec;
    action.kind = AutoKind::Key;
    action.scancode = scancode;
    list.push_back(action);
}

void InitAutomation()
{
    const char* script = std::getenv("KR_MAC_AUTOMATION");
    if (!script || !*script)
        return;
    std::string s(script);
    // Script syntax: comma separated actions, time:type:args
    // 1.0,click,0.5,0.5; 2.0,key,return; 3.0,quit
    size_t pos = 0;
    while (pos < s.size())
    {
        const size_t end = s.find(';', pos);
        std::string part = s.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? s.size() : end + 1;
        std::vector<std::string> fields;
        size_t p = 0;
        while (p <= part.size())
        {
            const size_t q = part.find(',', p);
            fields.push_back(part.substr(p, q == std::string::npos ? std::string::npos : q - p));
            if (q == std::string::npos)
                break;
            p = q + 1;
        }
        if (fields.size() < 2)
            continue;
        const double at = std::strtod(fields[0].c_str(), nullptr);
        if (fields[1] == "click" && fields.size() >= 4)
        {
            AddClick(g_autoActions, at, std::strtof(fields[2].c_str(), nullptr),
                     std::strtof(fields[3].c_str(), nullptr));
        }
        else if (fields[1] == "key" && fields.size() >= 3)
        {
            AddKey(g_autoActions, at, KrKeyNameToScancode(fields[2]));
        }
        else if (fields[1] == "quit")
        {
            AddQuit(g_autoActions, at);
        }
        else if (fields[1] == "resize" && fields.size() >= 4)
        {
            AutoAction action;
            action.atSec = at;
            action.kind = AutoKind::Resize;
            action.width = std::atoi(fields[2].c_str());
            action.height = std::atoi(fields[3].c_str());
            g_autoActions.push_back(action);
        }
        else if (fields[1] == "minimize")
        {
            AutoAction action;
            action.atSec = at;
            action.kind = AutoKind::Minimize;
            g_autoActions.push_back(action);
        }
        else if (fields[1] == "restore")
        {
            AutoAction action;
            action.atSec = at;
            action.kind = AutoKind::Restore;
            g_autoActions.push_back(action);
        }
        else if (fields[1] == "shot" && fields.size() >= 3)
        {
            AutoAction action;
            action.atSec = at;
            action.kind = AutoKind::Shot;
            action.shotPath = fields[2];
            g_autoActions.push_back(action);
        }
    }
    g_autoStart = static_cast<double>(NowMs()) / 1000.0;
}

void RunAutomation()
{
    if (g_autoActions.empty())
        return;
    const double now = static_cast<double>(NowMs()) / 1000.0 - g_autoStart;
    while (g_autoIndex < g_autoActions.size() && g_autoActions[g_autoIndex].atSec <= now)
    {
        const AutoAction& action = g_autoActions[g_autoIndex++];
        switch (action.kind)
        {
            case AutoKind::Shot:
                TVPConsoleLog("[KRKRWGPU3] automation shot %s", action.shotPath.c_str());
                CaptureWindowToFile(action.shotPath);
                break;
            case AutoKind::Click:
            {
                int w = 1280, h = 720;
                WindowLogicalSize(w, h);
                if (w <= 0)
                    w = 1280;
                if (h <= 0)
                    h = 720;
                const float x = action.nx * w;
                const float y = action.ny * h;
                TVPConsoleLog("[KRKRWGPU3] automation click %.3f,%.3f logical=%.1f,%.1f t=%.2f",
                              action.nx, action.ny, x, y, action.atSec);
                krkrwgpu3::mac::PostEvent(
                    KrMakePointerEvent(krkrwgpu3::EventType::PointerMove, action.nx, action.ny));
                krkrwgpu3::mac::PostEvent(
                    KrMakePointerEvent(krkrwgpu3::EventType::PointerDown, action.nx, action.ny));
                krkrwgpu3::mac::PostEvent(
                    KrMakePointerEvent(krkrwgpu3::EventType::PointerUp, action.nx, action.ny));
                break;
            }
            case AutoKind::Key:
            {
                TVPConsoleLog("[KRKRWGPU3] automation key %d t=%.2f", action.scancode, action.atSec);
                krkrwgpu3::EngineEvent down;
                down.type = krkrwgpu3::EventType::KeyDown;
                down.timestampNs = krkrwgpu3::platform::NowNs();
                down.scancode = action.scancode;
                down.keycode = TVPConvertKeyCodeToVKCode(action.scancode);
                down.mod = 0;
                krkrwgpu3::mac::PostEvent(down);
                krkrwgpu3::EngineEvent up = down;
                up.type = krkrwgpu3::EventType::KeyUp;
                up.timestampNs = krkrwgpu3::platform::NowNs();
                krkrwgpu3::mac::PostEvent(up);
                break;
            }
            case AutoKind::Quit:
            {
                TVPConsoleLog("[KRKRWGPU3] automation quit t=%.2f", action.atSec);
                KrPostCloseEvent();
                break;
            }
            case AutoKind::Resize:
            {
                TVPConsoleLog("[KRKRWGPU3] automation resize %dx%d t=%.2f", action.width,
                              action.height, action.atSec);
                if (g_window && action.width > 0 && action.height > 0 &&
                    [NSThread isMainThread])
                {
                    @autoreleasepool
                    {
                        [g_window setContentSize:NSMakeSize(action.width, action.height)];
                    }
                    KrSyncWindowSize(false);
                }
                break;
            }
            case AutoKind::Minimize:
            {
                TVPConsoleLog("[KRKRWGPU3] automation minimize t=%.2f", action.atSec);
                if (g_window && [NSThread isMainThread])
                {
                    @autoreleasepool
                    {
                        [g_window miniaturize:nil];
                    }
                }
                KrPostLifecycle(krkrwgpu3::EventType::EnterBackground);
                break;
            }
            case AutoKind::Restore:
            {
                TVPConsoleLog("[KRKRWGPU3] automation restore t=%.2f", action.atSec);
                if (g_window && [NSThread isMainThread])
                {
                    const bool wasMiniaturized = [g_window isMiniaturized];
                    if (wasMiniaturized)
                    {
                        g_foregroundPending = true;
                        g_foregroundPendingAt = NowMs();
                    }
                    @autoreleasepool
                    {
                        if (wasMiniaturized)
                            [g_window deminiaturize:nil];
                        if (NSApp && [NSApp isHidden])
                            [NSApp unhide:nil];
                        [g_window makeKeyAndOrderFront:nil];
                        [g_window orderFrontRegardless];
                    }
                    if (!wasMiniaturized)
                        KrScheduleForeground();
                }
                else
                {
                    KrScheduleForeground();
                }
                break;
            }
        }
    }
}
} // namespace

@implementation KRContentView

- (instancetype)initWithFrame:(NSRect)frameRect
{
    self = [super initWithFrame:frameRect];
    if (self)
    {
        _markedRange = NSMakeRange(NSNotFound, 0);
        _selectedRange = NSMakeRange(0, 0);
        _hasMarkedText = NO;
        _layerHosting = NO;
        self.wantsLayer = YES;
        if (![self.layer isKindOfClass:[CAMetalLayer class]])
        {
            CAMetalLayer* layer = [CAMetalLayer layer];
            layer.frame = self.bounds;
            layer.contentsScale = 1.0;
            layer.backgroundColor = [[NSColor blackColor] CGColor];
            self.layer = layer;
            _layerHosting = YES;
        }
        else if ([self.layer isKindOfClass:[CAMetalLayer class]])
        {
            self.layer.backgroundColor = [[NSColor blackColor] CGColor];
        }
    }
    return self;
}

- (CALayer*)makeBackingLayer
{
    return [CAMetalLayer layer];
}

- (void)updateLayerGeometry
{
    CALayer* layer = self.layer;
    if (!layer)
        return;
    CGFloat scale = self.window ? self.window.backingScaleFactor : 1.0;
    if (scale <= 0.0)
        scale = 1.0;
    layer.contentsScale = scale;
    if (_layerHosting)
        layer.frame = self.bounds;
}

- (void)viewDidMoveToWindow
{
    [super viewDidMoveToWindow];
    [self updateLayerGeometry];
}

- (void)setFrameSize:(NSSize)newSize
{
    [super setFrameSize:newSize];
    [self updateLayerGeometry];
}

- (void)viewDidChangeBackingProperties
{
    [super viewDidChangeBackingProperties];
    [self updateLayerGeometry];
}

- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (_trackingArea)
    {
        [self removeTrackingArea:_trackingArea];
        _trackingArea = nil;
    }
    const NSTrackingAreaOptions options = NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                          NSTrackingActiveAlways | NSTrackingInVisibleRect;
    _trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                                options:options
                                                  owner:self
                                               userInfo:nil];
    if (_trackingArea)
        [self addTrackingArea:_trackingArea];
}

- (BOOL)acceptsFirstResponder
{
    return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event
{
    (void)event;
    return YES;
}

- (BOOL)becomeFirstResponder
{
    return [super becomeFirstResponder];
}

- (BOOL)resignFirstResponder
{
    const BOOL ok = [super resignFirstResponder];
    if (ok)
    {
        [self unmarkText];
        KrResetModifierState();
    }
    return ok;
}

- (BOOL)isOpaque
{
    return YES;
}

- (void)mouseDown:(NSEvent*)event
{
    if (self.window)
        [self.window makeFirstResponder:self];
    KrPostPointerEvent(krkrwgpu3::EventType::PointerDown, event);
}

- (void)mouseUp:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerUp, event);
}

- (void)mouseDragged:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerMove, event);
}

- (void)mouseMoved:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerMove, event);
}

- (void)rightMouseDown:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerDown, event);
}

- (void)rightMouseUp:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerUp, event);
}

- (void)rightMouseDragged:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerMove, event);
}

- (void)otherMouseDown:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerDown, event);
}

- (void)otherMouseUp:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerUp, event);
}

- (void)otherMouseDragged:(NSEvent*)event
{
    KrPostPointerEvent(krkrwgpu3::EventType::PointerMove, event);
}

- (void)keyDown:(NSEvent*)event
{
    const int scancode = KrScancodeFromMacKey(event.keyCode);
    if (!event.isARepeat && scancode != 0)
        KrPostKeyEvent(krkrwgpu3::EventType::KeyDown, scancode, event.modifierFlags);
    [self interpretKeyEvents:@[event]];
}

- (void)keyUp:(NSEvent*)event
{
    const int scancode = KrScancodeFromMacKey(event.keyCode);
    if (scancode != 0)
        KrPostKeyEvent(krkrwgpu3::EventType::KeyUp, scancode, event.modifierFlags);
}

- (void)flagsChanged:(NSEvent*)event
{
    KrHandleFlagsChanged(event.keyCode, event.modifierFlags);
}

// --- NSTextInputClient ---

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange
{
    (void)replacementRange;
    NSString* text = nil;
    if ([string isKindOfClass:[NSAttributedString class]])
        text = [(NSAttributedString*)string string];
    else if ([string isKindOfClass:[NSString class]])
        text = (NSString*)string;
    [self unmarkText];
    if (text)
        KrPostTextInputString(text);
    _selectedRange = NSMakeRange(0, 0);
}

- (void)insertText:(id)string
{
    [self insertText:string replacementRange:NSMakeRange(NSNotFound, 0)];
}

- (void)setMarkedText:(id)string
        selectedRange:(NSRange)selectedRange
     replacementRange:(NSRange)replacementRange
{
    (void)replacementRange;
    NSString* text = nil;
    if ([string isKindOfClass:[NSAttributedString class]])
        text = [(NSAttributedString*)string string];
    else if ([string isKindOfClass:[NSString class]])
        text = (NSString*)string;
    if (!text || text.length == 0)
    {
        [self unmarkText];
        return;
    }
    _markedText = [text copy];
    _hasMarkedText = YES;
    _markedRange = NSMakeRange(0, _markedText.length);
    const NSUInteger length = _markedText.length;
    const NSUInteger location = MIN(selectedRange.location, length);
    const NSUInteger selectedLength = MIN(selectedRange.length, length - location);
    _selectedRange = NSMakeRange(location, selectedLength);
}

- (void)unmarkText
{
    _markedText = nil;
    _hasMarkedText = NO;
    _markedRange = NSMakeRange(NSNotFound, 0);
    _selectedRange = NSMakeRange(0, 0);
}

- (BOOL)hasMarkedText
{
    return _hasMarkedText;
}

- (NSRange)markedRange
{
    return _hasMarkedText ? _markedRange : NSMakeRange(NSNotFound, 0);
}

- (NSRange)selectedRange
{
    return _selectedRange;
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range
                                                actualRange:(NSRangePointer)actualRange
{
    if (actualRange)
        *actualRange = NSMakeRange(0, 0);
    if (!_markedText || range.location == NSNotFound)
        return nil;
    if (range.location > _markedText.length || range.length > _markedText.length - range.location)
        return nil;
    if (actualRange)
        *actualRange = range;
    return [[NSAttributedString alloc] initWithString:[_markedText substringWithRange:range]];
}

- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText
{
    return @[];
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actualRange
{
    if (actualRange)
        *actualRange = range;
    if (!self.window)
        return NSZeroRect;
    const NSRect local = NSMakeRect(0, 0, 1, 20);
    const NSRect windowRect = [self convertRect:local toView:nil];
    return [self.window convertRectToScreen:windowRect];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point
{
    (void)point;
    return 0;
}

- (void)doCommandBySelector:(SEL)selector
{
    (void)selector;
}

@end

@implementation KRWindow

- (BOOL)canBecomeKeyWindow
{
    return YES;
}

- (BOOL)canBecomeMainWindow
{
    return YES;
}

- (NSRect)constrainFrameRect:(NSRect)frameRect toScreen:(NSScreen*)screen
{
    if (g_fullscreenApplied)
        return frameRect;
    return [super constrainFrameRect:frameRect toScreen:screen];
}

@end

@implementation KRWindowDelegate

- (BOOL)windowShouldClose:(NSWindow*)sender
{
    (void)sender;
    KrPostCloseEvent();
    return NO;
}

- (void)windowDidResize:(NSNotification*)notification
{
    (void)notification;
    KrSyncWindowSize(false);
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification
{
    (void)notification;
    KrSyncWindowSize(false);
}

- (void)windowDidChangeOcclusionState:(NSNotification*)notification
{
    (void)notification;
    if (g_window && ([g_window occlusionState] & NSWindowOcclusionStateVisible))
    {
        krkrwgpu3::TVPRequestPresent();
        KrPostWakeEvent();
    }
}

- (void)windowDidChangeScreen:(NSNotification*)notification
{
    (void)notification;
    KrSyncWindowSize(false);
}

- (void)windowWillMiniaturize:(NSNotification*)notification
{
    (void)notification;
    KrPostLifecycle(krkrwgpu3::EventType::EnterBackground);
}

- (void)windowDidMiniaturize:(NSNotification*)notification
{
    (void)notification;
    KrPostLifecycle(krkrwgpu3::EventType::EnterBackground);
}

- (void)windowDidDeminiaturize:(NSNotification*)notification
{
    (void)notification;
    g_foregroundPending = false;
    KrPostLifecycle(krkrwgpu3::EventType::EnterForeground);
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
    (void)sender;
    KrPostCloseEvent();
    return NSTerminateCancel;
}

- (void)applicationWillHide:(NSNotification*)notification
{
    (void)notification;
    KrPostLifecycle(krkrwgpu3::EventType::EnterBackground);
}

- (void)applicationDidHide:(NSNotification*)notification
{
    (void)notification;
    KrPostLifecycle(krkrwgpu3::EventType::EnterBackground);
}

- (void)applicationDidUnhide:(NSNotification*)notification
{
    (void)notification;
    KrPostLifecycle(krkrwgpu3::EventType::EnterForeground);
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender
{
    (void)sender;
    return NO;
}

@end

namespace krkrwgpu3::mac
{
void SetSession(uint64_t session)
{
    g_session.store(session, std::memory_order_release);
}

void RestartAutomation()
{
    g_autoIndex = 0;
    g_autoStart = static_cast<double>(NowMs()) / 1000.0;
    if (!g_autoActions.empty())
        TVPConsoleLog("[KRKRWGPU3] automation start actions=%zu", g_autoActions.size());
}

uint64_t SessionId()
{
    return g_session.load(std::memory_order_acquire);
}

void PostEvent(const EngineEvent& event)
{
    const uint64_t id = g_session.load(std::memory_order_acquire);
    if (!id)
        return;
    KrEngineEvent raw{};
    raw.size = static_cast<uint32_t>(sizeof(raw));
    raw.type = static_cast<uint32_t>(event.type);
    raw.timestamp_ns = event.timestampNs;
    raw.device_id = event.deviceId;
    raw.pointer_id = event.pointerId;
    raw.phase = static_cast<uint32_t>(event.phase);
    raw.space = static_cast<uint32_t>(event.space);
    raw.x = event.x;
    raw.y = event.y;
    raw.logical_w = event.logicalW;
    raw.logical_h = event.logicalH;
    raw.pixels_w = event.pixelsW;
    raw.pixels_h = event.pixelsH;
    raw.keycode = event.keycode;
    raw.scancode = event.scancode;
    raw.mod = event.mod;
    raw.text = event.text.empty() ? nullptr : event.text.data();
    raw.text_len = static_cast<uint32_t>(event.text.size());
    kr_session_post(id, &raw);
    platform::Wake();
}

void PumpEvents()
{
    @autoreleasepool
    {
        KrRefreshCloseGuard();
        RunAutomation();
        KrPumpNativeEvents();
        KrFlushPendingForeground();
    }
}

bool WaitEvent(int timeoutMs)
{
    @autoreleasepool
    {
        const uint64_t sequenceBefore = g_wakeSequence.load(std::memory_order_acquire);
        KrRefreshCloseGuard();
        RunAutomation();
        KrFlushPendingForeground();
        if (timeoutMs <= 0)
            return false;
        if (g_wakeSequence.load(std::memory_order_acquire) != sequenceBefore)
            return true;
        const bool processed = KrWaitNativeEvent(std::min(timeoutMs, 16));
        KrFlushPendingForeground();
        return processed;
    }
}

void* Window()
{
    return (__bridge void*)g_window;
}

void* MetalView()
{
    return (__bridge void*)g_contentView;
}

uint64_t OutputGeneration()
{
    return g_outputGeneration;
}

void BumpOutputGeneration()
{
    ++g_outputGeneration;
}

bool InitHost()
{
    if (![NSThread isMainThread])
    {
        std::fprintf(stderr, "InitHost must run on the main thread\n");
        return false;
    }
    bool ok = false;
    @autoreleasepool
    {
        [NSApplication sharedApplication];
        NSApplication* app = NSApp;
        if (!app)
        {
            std::fprintf(stderr, "NSApplication initialization failed\n");
        }
        else
        {
            [app setActivationPolicy:NSApplicationActivationPolicyRegular];
            g_windowDelegate = [[KRWindowDelegate alloc] init];
            app.delegate = g_windowDelegate;
            KrInstallMainMenu();
            [app finishLaunching];

            const NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                            NSWindowStyleMaskMiniaturizable |
                                            NSWindowStyleMaskResizable;
            KRWindow* window = [[KRWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1280, 720)
                                                           styleMask:style
                                                             backing:NSBackingStoreBuffered
                                                               defer:NO];
            if (!window)
            {
                std::fprintf(stderr, "NSWindow creation failed\n");
            }
            else
            {
                g_window = window;
                window.title = KrNSStringFromUtf8(g_title);
                window.releasedWhenClosed = NO;
                window.acceptsMouseMovedEvents = YES;
                window.contentMinSize = NSMakeSize(160, 90);
                window.delegate = g_windowDelegate;

                KRContentView* view =
                    [[KRContentView alloc] initWithFrame:NSMakeRect(0, 0, 1280, 720)];
                if (!view)
                {
                    std::fprintf(stderr, "NSView creation failed\n");
                }
                else
                {
                    g_contentView = view;
                    view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
                    window.contentView = view;
                    [window setInitialFirstResponder:view];
                    [window makeFirstResponder:view];
                    [view updateLayerGeometry];
                    [window center];
                    [window makeKeyAndOrderFront:nil];
                    [window orderFrontRegardless];
                    [view updateLayerGeometry];

                    int lw = 0, lh = 0, pw = 0, ph = 0;
                    KrComputeWindowSizes(lw, lh, pw, ph);
                    if (lw <= 0 || lh <= 0)
                    {
                        lw = 1280;
                        lh = 720;
                    }
                    if (pw <= 0 || ph <= 0)
                    {
                        CGFloat scale = window.backingScaleFactor;
                        if (scale <= 0.0)
                            scale = 1.0;
                        pw = static_cast<int>(std::lround(lw * scale));
                        ph = static_cast<int>(std::lround(lh * scale));
                    }
                    g_lastLogicalW = lw;
                    g_lastLogicalH = lh;
                    g_lastPixelW = pw;
                    g_lastPixelH = ph;
                    g_cachedLogicalW.store(lw, std::memory_order_release);
                    g_cachedLogicalH.store(lh, std::memory_order_release);
                    g_cachedPixelW.store(pw, std::memory_order_release);
                    g_cachedPixelH.store(ph, std::memory_order_release);
                    SetOutputView((__bridge void*)view, pw, ph);
                    KrSyncWindowSize(true);
                    g_inBackground = false;
                    g_foregroundPending = false;
                    g_quitPosted = false;
                    g_fullscreenApplied = false;
                    g_textInputEnabled.store(true, std::memory_order_release);
                    g_appReady.store(true, std::memory_order_release);
                    ok = true;
                }
            }
        }
        if (!ok)
            KrDestroyHostObjects();
    }
    if (ok)
        InitAutomation();
    return ok;
}

void ShutdownHost()
{
    g_appReady.store(false, std::memory_order_release);
    ClearOutputView();
    KrDestroyHostObjects();
    g_inBackground = false;
    g_foregroundPending = false;
    g_quitPosted = false;
    g_fullscreenApplied = false;
    g_lastLogicalW = g_lastLogicalH = g_lastPixelW = g_lastPixelH = 0;
    g_cachedLogicalW.store(0, std::memory_order_release);
    g_cachedLogicalH.store(0, std::memory_order_release);
    g_cachedPixelW.store(0, std::memory_order_release);
    g_cachedPixelH.store(0, std::memory_order_release);
}
} // namespace krkrwgpu3::mac

namespace krkrwgpu3::software
{
bool PresentFrame(const uint8_t*, int, int, int) { return false; }
bool LastPresentOK() { return false; }
} // namespace krkrwgpu3::software

namespace krkrwgpu3
{
namespace platform
{
void InitializePump()
{
    {
        std::lock_guard<std::mutex> lock(g_pumpMutex);
        g_wakeSequence.fetch_add(1, std::memory_order_acq_rel);
    }
    g_pumpCv.notify_all();
}

void ShutdownPump()
{
    {
        std::lock_guard<std::mutex> lock(g_pumpMutex);
        g_wakeSequence.fetch_add(1, std::memory_order_acq_rel);
    }
    g_pumpCv.notify_all();
}

int PollEvent(EngineEvent&) { return 0; }

int WaitEvent(EngineEvent&, int timeoutMs, uint64_t seenSequence)
{
    if (timeoutMs <= 0 || g_wakeSequence.load(std::memory_order_acquire) != seenSequence)
        return 0;
    const auto bounded = std::chrono::milliseconds(std::min(timeoutMs, 16));
    std::unique_lock<std::mutex> lock(g_pumpMutex);
    if (g_wakeSequence.load(std::memory_order_acquire) != seenSequence)
        return 0;
    g_pumpCv.wait_for(lock, bounded, [seenSequence] {
        return g_wakeSequence.load(std::memory_order_acquire) != seenSequence;
    });
    return 0;
}

uint64_t WakeSequence()
{
    return g_wakeSequence.load(std::memory_order_acquire);
}

void Wake()
{
    {
        std::lock_guard<std::mutex> lock(g_pumpMutex);
        g_wakeSequence.fetch_add(1, std::memory_order_acq_rel);
    }
    g_pumpCv.notify_all();
    if (!g_appReady.load(std::memory_order_acquire) || [NSThread isMainThread])
        return;
    dispatch_async_f(dispatch_get_main_queue(), nullptr, &KrWakeOnMain);
}

bool QuitPending() { return false; }

uint64_t NowNs()
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}
} // namespace platform
} // namespace krkrwgpu3

// --- PlatformView.h ---
void TVPSetWindowTitle(const char* title)
{
    if (!title)
        return;
    g_title = title;
    if (g_window && [NSThread isMainThread])
    {
        @autoreleasepool
        {
            g_window.title = KrNSStringFromUtf8(g_title);
        }
    }
}

std::string TVPGetWindowTitle()
{
    return g_title;
}

void TVPSetWindowFullscreen(bool isFullscreen)
{
    g_fullscreen = isFullscreen;
    if (!g_window || ![NSThread isMainThread])
        return;
    if (g_fullscreenApplied == isFullscreen)
        return;
    @autoreleasepool
    {
        if (isFullscreen)
        {
            g_savedFrame = g_window.frame;
            g_savedStyleMask = g_window.styleMask;
            g_savedLevel = g_window.level;
            g_fullscreenApplied = true;
            NSScreen* screen = [g_window screen];
            if (!screen)
                screen = [NSScreen mainScreen];
            const NSRect frame = screen ? [screen frame] : [g_window frame];
            // Keep the original style mask/level: changing them after the Metal
            // layer exists can recreate the layer-backed content view and make
            // the next wgpu acquire fail.
            [g_window setFrame:frame display:YES];
            TVPConsoleLog("[KRKRWGPU3] native fullscreen on frame=%.0fx%.0f",
                          frame.size.width, frame.size.height);
        }
        else
        {
            g_fullscreenApplied = false;
            [g_window setFrame:g_savedFrame display:YES];
            TVPConsoleLog("[KRKRWGPU3] native fullscreen off");
        }
        KrSyncWindowSize(false);
    }
}

void TVPGetWindowSize(int* w, int* h)
{
    int width = 0, height = 0;
    @autoreleasepool
    {
        WindowPixelSize(width, height);
    }
    if (w)
        *w = width;
    if (h)
        *h = height;
}

void TVPSetWindowSize(int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    if (!g_window || ![NSThread isMainThread] || g_fullscreenApplied)
        return;
    @autoreleasepool
    {
        [g_window setContentSize:NSMakeSize(w, h)];
        KrSyncWindowSize(false);
    }
}

std::vector<std::string> TVPListAllRenderBackend()
{
    std::vector<std::string> backends;
    backends.emplace_back("wgpu");
    TVPAddImportantLog(ttstr(TJS_N("Available Render: wgpu")));
    return backends;
}

void TVPShowIME(int, int, int, int)
{
    g_textInputEnabled.store(true, std::memory_order_release);
    if (g_window && g_contentView && [NSThread isMainThread])
    {
        @autoreleasepool
        {
            [g_window makeFirstResponder:g_contentView];
        }
    }
}

void TVPHideIME()
{
    g_textInputEnabled.store(false, std::memory_order_release);
    if (g_contentView && [NSThread isMainThread])
    {
        @autoreleasepool
        {
            [g_contentView unmarkText];
        }
    }
}

int TVPConvertKeyCodeToVKCode(int keyCode)
{
    switch (keyCode)
    {
        case 39: return VK_0;
        case 30: return VK_1;
        case 31: return VK_2;
        case 32: return VK_3;
        case 33: return VK_4;
        case 34: return VK_5;
        case 35: return VK_6;
        case 36: return VK_7;
        case 37: return VK_8;
        case 38: return VK_9;
        case 4: return VK_A;
        case 5: return VK_B;
        case 6: return VK_C;
        case 7: return VK_D;
        case 8: return VK_E;
        case 9: return VK_F;
        case 10: return VK_G;
        case 11: return VK_H;
        case 12: return VK_I;
        case 13: return VK_J;
        case 14: return VK_K;
        case 15: return VK_L;
        case 16: return VK_M;
        case 17: return VK_N;
        case 18: return VK_O;
        case 19: return VK_P;
        case 20: return VK_Q;
        case 21: return VK_R;
        case 22: return VK_S;
        case 23: return VK_T;
        case 24: return VK_U;
        case 25: return VK_V;
        case 26: return VK_W;
        case 27: return VK_X;
        case 28: return VK_Y;
        case 29: return VK_Z;
        case 58: return VK_F1;
        case 59: return VK_F2;
        case 60: return VK_F3;
        case 61: return VK_F4;
        case 62: return VK_F5;
        case 63: return VK_F6;
        case 64: return VK_F7;
        case 65: return VK_F8;
        case 66: return VK_F9;
        case 67: return VK_F10;
        case 68: return VK_F11;
        case 69: return VK_F12;
        case 72: return VK_PAUSE;
        case 41: return VK_ESCAPE;
        case 155: return VK_CANCEL;
        case 73: return VK_INSERT;
        case 74: return VK_HOME;
        case 76: return VK_DELETE;
        case 77: return VK_END;
        case 44: return VK_SPACE;
        case 70: return VK_PRINT;
        case 43: return VK_TAB;
        case 40: return VK_RETURN;
        case 71: return VK_SCROLL;
        case 154: return VK_SNAPSHOT;
        case 42: return VK_BACK;
        case 57: return VK_CAPITAL;
        case 225: return VK_SHIFT;
        case 229: return VK_SHIFT;
        case 224: return VK_CONTROL;
        case 228: return VK_CONTROL;
        case 226: return VK_MENU;
        case 230: return VK_MENU;
        case 118: return VK_APPS;
        case 75: return VK_PRIOR;
        case 78: return VK_NEXT;
        case 80: return VK_LEFT;
        case 79: return VK_RIGHT;
        case 82: return VK_UP;
        case 81: return VK_DOWN;
        case 83: return VK_NUMLOCK;
        case 87: return VK_ADD;
        case 86: return VK_SUBTRACT;
        case 85: return VK_MULTIPLY;
        case 84: return VK_DIVIDE;
        case 88: return VK_RETURN;
        case 54: return VK_OEM_COMMA;
        case 45: return VK_OEM_MINUS;
        case 55: return VK_OEM_PERIOD;
        case 46: return VK_OEM_PLUS;
        case 56: return VK_OEM_2;
        case 51: return VK_OEM_1;
        case 49: return VK_OEM_5;
        case 47: return VK_OEM_4;
        case 48: return VK_OEM_6;
        case 262: return VK_PLAY;
        default: return 0;
    }
}

// --- Platform.h / package metadata / resources ---
std::string TVPGetPackageVersionString()
{
    return "macos";
}

ttstr TVPGetOSName()
{
    return ttstr(TJS_N("macOS"));
}

tTVPMemoryStream* GetResourceStream(const ttstr& filename)
{
    std::string name = filename.AsStdString();
    std::vector<std::string> candidates;
    candidates.push_back(name);
    if (!TVPNativeExeDir.IsEmpty())
    {
        const std::string exeDir = TVPNativeExeDir.AsStdString();
        const std::string base = exeDir.empty() ? std::string() : exeDir + "/";
        candidates.push_back(base + name);
        candidates.push_back(base + "Res/" + name);
        candidates.push_back(base + "../Res/" + name);
    }
    if (!TVPNativeProjectDir.IsEmpty())
    {
        const std::string project = TVPNativeProjectDir.AsStdString();
        candidates.push_back(project + name);
    }
    for (const auto& path : candidates)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            continue;
        in.seekg(0, std::ios::end);
        const std::streamoff size = in.tellg();
        if (size < 0)
            continue;
        in.seekg(0, std::ios::beg);
        auto* ret = new tTVPMemoryStream(nullptr, static_cast<tjs_uint>(size));
        if (size > 0)
        {
            in.read(static_cast<char*>(ret->GetInternalBuffer()), size);
            if (in.gcount() != size)
                ret->SetSize(0);
        }
        return ret;
    }
    return nullptr;
}

// --- Host UI backend (synchronous; main/engine thread) ---
namespace
{
class MacUiBackend final : public krkrwgpu3::hostui::Backend
{
public:
    bool ShowInput(uint64_t request,
                   const std::string& title,
                   const std::string& prompt,
                   const std::string& text,
                   const std::vector<std::string>& buttons) override
    {
        if (!g_appReady.load(std::memory_order_acquire) || !NSApp ||
            ![NSThread isMainThread])
            return false;
        std::string value;
        int code = -1;
        @autoreleasepool
        {
            NSAlert* alert = [[NSAlert alloc] init];
            alert.alertStyle = NSAlertStyleInformational;
            alert.messageText = title.empty() ? @"Input" : KrNSStringFromUtf8(title);
            alert.informativeText = KrNSStringFromUtf8(prompt);
            NSTextField* field = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 320, 24)];
            field.stringValue = KrNSStringFromUtf8(text);
            alert.accessoryView = field;
            std::vector<std::string> effective = buttons;
            if (effective.empty())
            {
                effective.emplace_back("OK");
                effective.emplace_back("Cancel");
            }
            for (const auto& button : effective)
                [alert addButtonWithTitle:KrNSStringFromUtf8(button)];
            [alert layout];
            [alert.window setInitialFirstResponder:field];
            const NSModalResponse response = [alert runModal];
            if (response == NSAlertFirstButtonReturn)
            {
                value = KrStdStringFromNSString(field.stringValue);
                code = 0;
            }
            else
            {
                code = -1;
            }
        }
        krkrwgpu3::hostui::CompleteRequest(0, request, code, value);
        return true;
    }

    bool ShowMessage(uint64_t request,
                     const std::string& title,
                     const std::string& text,
                     const std::vector<std::string>& buttons) override
    {
        if (!g_appReady.load(std::memory_order_acquire) || !NSApp ||
            ![NSThread isMainThread])
            return false;
        int code = -1;
        @autoreleasepool
        {
            NSAlert* alert = [[NSAlert alloc] init];
            alert.alertStyle = NSAlertStyleInformational;
            alert.messageText = title.empty() ? @"TVP" : KrNSStringFromUtf8(title);
            alert.informativeText = KrNSStringFromUtf8(text);
            std::vector<std::string> effective = buttons;
            if (effective.empty())
                effective.emplace_back("OK");
            for (const auto& button : effective)
                [alert addButtonWithTitle:KrNSStringFromUtf8(button)];
            const NSModalResponse response = [alert runModal];
            const NSInteger index = response - NSAlertFirstButtonReturn;
            if (index >= 0 && static_cast<size_t>(index) < effective.size())
                code = static_cast<int>(index);
            else
                code = -1;
        }
        krkrwgpu3::hostui::CompleteRequest(1, request, code, "");
        return true;
    }

    bool ShowMenu(uint64_t request,
                  int,
                  int,
                  const std::vector<std::string>& captions,
                  const std::vector<int>& types,
                  const std::vector<bool>& checked) override
    {
        if (!g_appReady.load(std::memory_order_acquire) || !NSApp ||
            ![NSThread isMainThread])
            return false;
        int selected = -1;
        @autoreleasepool
        {
            NSAlert* alert = [[NSAlert alloc] init];
            alert.alertStyle = NSAlertStyleInformational;
            alert.messageText = @"Menu";
            NSMutableArray<NSNumber*>* map = [NSMutableArray array];
            int added = 0;
            for (size_t i = 0; i < captions.size(); ++i)
            {
                const int type = i < types.size() ? types[i] : 0;
                if (type == 3)
                    continue;
                std::string caption = captions[i];
                if (i < checked.size() && checked[i])
                    caption = "\xE2\x9C\x93 " + caption;
                if (type == 2)
                    caption += " \xE2\x96\xB8";
                [alert addButtonWithTitle:KrNSStringFromUtf8(caption)];
                [map addObject:[NSNumber numberWithInt:static_cast<int>(i)]];
                ++added;
            }
            if (added > 0)
            {
                const NSModalResponse response = [alert runModal];
                const NSInteger index = response - NSAlertFirstButtonReturn;
                if (index >= 0 && index < static_cast<NSInteger>(map.count))
                {
                    NSNumber* number = [map objectAtIndex:static_cast<NSUInteger>(index)];
                    selected = [number intValue];
                }
            }
        }
        krkrwgpu3::hostui::CompleteRequest(2, request, selected, "");
        return true;
    }

    bool ShowFile(uint64_t request,
                  int mode,
                  const std::string& title,
                  const std::string& initial) override
    {
        if (!g_appReady.load(std::memory_order_acquire) || !NSApp ||
            ![NSThread isMainThread])
            return false;
        std::string selected;
        int code = -1;
        @autoreleasepool
        {
            if (mode == 1)
            {
                NSSavePanel* panel = [NSSavePanel savePanel];
                if (!title.empty())
                    panel.title = KrNSStringFromUtf8(title);
                if (!initial.empty())
                {
                    std::string directory = initial;
                    std::string name = initial;
                    const size_t slash = initial.find_last_of('/');
                    if (slash != std::string::npos)
                    {
                        directory = initial.substr(0, slash);
                        name = initial.substr(slash + 1);
                    }
                    else
                    {
                        directory.clear();
                    }
                    if (!directory.empty() &&
                        [[NSFileManager defaultManager]
                            fileExistsAtPath:KrNSStringFromUtf8(directory)])
                    {
                        panel.directoryURL =
                            [NSURL fileURLWithPath:KrNSStringFromUtf8(directory) isDirectory:YES];
                    }
                    if (!name.empty())
                        panel.nameFieldStringValue = KrNSStringFromUtf8(name);
                }
                if ([panel runModal] == NSModalResponseOK)
                {
                    NSURL* url = panel.URL;
                    if (url)
                    {
                        selected = KrStdStringFromNSString(url.path);
                        if (!selected.empty())
                            code = 0;
                    }
                }
            }
            else
            {
                NSOpenPanel* panel = [NSOpenPanel openPanel];
                panel.canChooseFiles = mode != 2;
                panel.canChooseDirectories = mode == 2;
                panel.allowsMultipleSelection = NO;
                if (!title.empty())
                    panel.title = KrNSStringFromUtf8(title);
                if (!initial.empty())
                {
                    NSFileManager* manager = [NSFileManager defaultManager];
                    NSString* path = KrNSStringFromUtf8(initial);
                    BOOL isDirectory = NO;
                    if ([manager fileExistsAtPath:path isDirectory:&isDirectory])
                    {
                        if (isDirectory)
                        {
                            panel.directoryURL = [NSURL fileURLWithPath:path isDirectory:YES];
                        }
                        else
                        {
                            NSString* parent = [path stringByDeletingLastPathComponent];
                            if (parent.length > 0)
                                panel.directoryURL =
                                    [NSURL fileURLWithPath:parent isDirectory:YES];
                        }
                    }
                }
                if ([panel runModal] == NSModalResponseOK)
                {
                    NSArray<NSURL*>* urls = panel.URLs;
                    if (urls.count > 0)
                    {
                        NSURL* url = [urls objectAtIndex:0];
                        selected = KrStdStringFromNSString(url.path);
                        if (!selected.empty())
                            code = 0;
                    }
                }
            }
        }
        krkrwgpu3::hostui::CompleteRequest(3, request, code, selected);
        return true;
    }

    void CancelAll() override {}
    void Dismiss(uint64_t) override {}
};
MacUiBackend g_uiBackend;
} // namespace

// --- CoreAudio backend (macOS host) ---
namespace
{
class tTVPSoundBufferCoreAudio : public iTVPSoundBuffer
{
public:
    std::mutex _controlMtx;
    std::mutex _mtx;
    std::atomic<bool> _playing{false};
    std::atomic<bool> _closing{false};
    AudioCallbackLifetime _lifetime;
    std::atomic<float> _volume{1.0f};
    std::atomic<float> _pan{0.0f};
    uint32_t _bufCount = 0;
    uint32_t _channels = 0;
    uint32_t _sourceRate = 0;
    uint32_t _bytesPerSample = 0;
    bool _sourceIsS16 = true;
    tTVPWaveFormat _format{};
    uint32_t _streamFrameBytes = 0;
    AudioUnit _unit = nullptr;
    bool _initialized = false;
    bool _started = false;
    std::vector<int16_t> _ring;
    uint32_t _ringCapacityFrames = 0;
    uint32_t _ringHead = 0;
    uint32_t _ringTail = 0;
    uint32_t _ringUsedFrames = 0;
    std::vector<int16_t> _convertScratch;
    uint64_t _submittedBytes = 0;
    uint64_t _consumedBytes = 0;
    uint64_t _consumedFrames = 0;
    uint64_t _processedBlocks = 0;
    uint64_t _generation = 0;
    std::deque<uint32_t> _blocks;

    tTVPSoundBufferCoreAudio(const tTVPWaveFormat& fmt, int bufcount)
      : _bufCount(bufcount > 0 ? static_cast<uint32_t>(bufcount) : 0),
        _channels(fmt.Channels),
        _sourceRate(fmt.SamplesPerSec),
        _bytesPerSample(fmt.BytesPerSample ? fmt.BytesPerSample : fmt.BitsPerSample / 8),
        _format(fmt)
    {
    }

    ~tTVPSoundBufferCoreAudio() override
    {
        _closing.store(true, std::memory_order_release);
        _playing.store(false, std::memory_order_release);
        if (_unit)
        {
            if (_started)
                AudioOutputUnitStop(_unit);
            if (_initialized)
                AudioUnitUninitialize(_unit);
            AudioComponentInstanceDispose(_unit);
            _unit = nullptr;
            _started = false;
            _initialized = false;
        }
    }

    bool Init() override
    {
        if (_bufCount == 0 || _bufCount > 256 || _sourceRate == 0 || _channels == 0 ||
            _channels > 2 || _bytesPerSample == 0)
        {
            TVPConsoleLog(
                "[KRKRWGPU3] audio open failed rate=%u channels=%u bits=%u float=%d: invalid format",
                static_cast<unsigned>(_sourceRate), static_cast<unsigned>(_channels),
                static_cast<unsigned>(_format.BitsPerSample), _format.IsFloat ? 1 : 0);
            return false;
        }
        _sourceIsS16 = !_format.IsFloat && _format.BitsPerSample == 16 && _bytesPerSample == 2;
        _streamFrameBytes = _channels * static_cast<uint32_t>(sizeof(int16_t));

        const uint64_t ringBytes = std::max<uint64_t>(
            256ull * 1024ull, static_cast<uint64_t>(_bufCount) * 8ull * 1024ull);
        const uint32_t ringFrames = static_cast<uint32_t>(
            std::max<uint64_t>(4096ull, ringBytes / (static_cast<uint64_t>(_channels) * 2ull)));
        _ring.assign(static_cast<size_t>(ringFrames) * _channels, 0);
        _ringCapacityFrames = ringFrames;
        _ringHead = _ringTail = _ringUsedFrames = 0;
        _convertScratch.reserve(static_cast<size_t>(16384u) * _channels);
        _blocks.clear();
        _processedBlocks = 0;
        _submittedBytes = 0;
        _consumedBytes = 0;
        _consumedFrames = 0;

        AudioComponentDescription desc{};
        desc.componentType = kAudioUnitType_Output;
        desc.componentSubType = kAudioUnitSubType_DefaultOutput;
        desc.componentManufacturer = kAudioUnitManufacturer_Apple;
        desc.componentFlags = 0;
        desc.componentFlagsMask = 0;
        AudioComponent component = AudioComponentFindNext(nullptr, &desc);
        if (!component)
        {
            TVPConsoleLog("[KRKRWGPU3] audio open failed rate=%u channels=%u bits=%u float=%d: "
                          "AudioComponentFindNext failed",
                          static_cast<unsigned>(_sourceRate), static_cast<unsigned>(_channels),
                          static_cast<unsigned>(_format.BitsPerSample), _format.IsFloat ? 1 : 0);
            return false;
        }
        OSStatus status = AudioComponentInstanceNew(component, &_unit);
        if (status != noErr || !_unit)
        {
            _unit = nullptr;
            TVPConsoleLog("[KRKRWGPU3] audio open failed rate=%u channels=%u bits=%u float=%d: "
                          "AudioComponentInstanceNew status=%d",
                          static_cast<unsigned>(_sourceRate), static_cast<unsigned>(_channels),
                          static_cast<unsigned>(_format.BitsPerSample), _format.IsFloat ? 1 : 0,
                          static_cast<int>(status));
            return false;
        }

        AudioStreamBasicDescription asbd{};
        asbd.mSampleRate = static_cast<Float64>(_sourceRate);
        asbd.mFormatID = kAudioFormatLinearPCM;
        asbd.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
        asbd.mBytesPerPacket = _streamFrameBytes;
        asbd.mFramesPerPacket = 1;
        asbd.mBytesPerFrame = _streamFrameBytes;
        asbd.mChannelsPerFrame = _channels;
        asbd.mBitsPerChannel = 16;
        asbd.mReserved = 0;
        status = AudioUnitSetProperty(_unit, kAudioUnitProperty_StreamFormat,
                                      kAudioUnitScope_Input, 0, &asbd, sizeof(asbd));
        if (status != noErr)
        {
            TVPConsoleLog("[KRKRWGPU3] audio open failed rate=%u channels=%u bits=%u float=%d: "
                          "StreamFormat status=%d",
                          static_cast<unsigned>(_sourceRate), static_cast<unsigned>(_channels),
                          static_cast<unsigned>(_format.BitsPerSample), _format.IsFloat ? 1 : 0,
                          static_cast<int>(status));
            DisposeUnitLocked();
            return false;
        }

        AURenderCallbackStruct callback{};
        callback.inputProc = &tTVPSoundBufferCoreAudio::RenderProc;
        callback.inputProcRefCon = this;
        status = AudioUnitSetProperty(_unit, kAudioUnitProperty_SetRenderCallback,
                                      kAudioUnitScope_Input, 0, &callback, sizeof(callback));
        if (status != noErr)
        {
            TVPConsoleLog("[KRKRWGPU3] audio open failed rate=%u channels=%u bits=%u float=%d: "
                          "SetRenderCallback status=%d",
                          static_cast<unsigned>(_sourceRate), static_cast<unsigned>(_channels),
                          static_cast<unsigned>(_format.BitsPerSample), _format.IsFloat ? 1 : 0,
                          static_cast<int>(status));
            DisposeUnitLocked();
            return false;
        }

        status = AudioUnitInitialize(_unit);
        if (status != noErr)
        {
            TVPConsoleLog("[KRKRWGPU3] audio open failed rate=%u channels=%u bits=%u float=%d: "
                          "AudioUnitInitialize status=%d",
                          static_cast<unsigned>(_sourceRate), static_cast<unsigned>(_channels),
                          static_cast<unsigned>(_format.BitsPerSample), _format.IsFloat ? 1 : 0,
                          static_cast<int>(status));
            DisposeUnitLocked();
            return false;
        }
        _initialized = true;
        return true;
    }

    void Release() override
    {
        {
            std::lock_guard<std::mutex> ctl(_controlMtx);
            if (_closing.load(std::memory_order_acquire))
                return;
            _closing.store(true, std::memory_order_release);
            _playing.store(false, std::memory_order_release);
            DisposeUnitLocked();
        }
        // Disposal prevents new callbacks. A callback already inside Render
        // may still hold a reference and will arrange final destruction.
        if (_lifetime.DropLast())
            delete this;
    }

    void Play() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        if (_closing.load(std::memory_order_acquire) || !_unit)
            return;
        if (_playing.load(std::memory_order_acquire))
            return;
        _playing.store(true, std::memory_order_release);
        if (!_started)
        {
            const OSStatus status = AudioOutputUnitStart(_unit);
            if (status != noErr)
            {
                _playing.store(false, std::memory_order_release);
                TVPConsoleLog("[KRKRWGPU3] audio start failed: %d", static_cast<int>(status));
                return;
            }
            _started = true;
        }
    }

    void Pause() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        _playing.store(false, std::memory_order_release);
    }

    void Stop() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        _playing.store(false, std::memory_order_release);
        if (_unit && _started)
        {
            AudioOutputUnitStop(_unit);
            _started = false;
        }
        std::lock_guard<std::mutex> lk(_mtx);
        ClearQueueLocked();
    }

    void Reset() override
    {
        std::lock_guard<std::mutex> ctl(_controlMtx);
        std::lock_guard<std::mutex> lk(_mtx);
        ClearQueueLocked();
    }

    bool IsPlaying() override
    {
        return _playing.load(std::memory_order_acquire) &&
               !_closing.load(std::memory_order_acquire);
    }

    void SetVolume(float v) override
    {
        if (v < 0.0f)
            v = 0.0f;
        _volume.store(v, std::memory_order_relaxed);
    }

    float GetVolume() override { return _volume.load(std::memory_order_relaxed); }

    void SetPan(float v) override
    {
        v = std::clamp(v, -1.0f, 1.0f);
        _pan.store(v, std::memory_order_relaxed);
    }

    float GetPan() override { return _pan.load(std::memory_order_relaxed); }

    void AppendBuffer(const void* inbuf, unsigned int inlen) override
    {
        if (!inbuf || inlen == 0)
            return;
        std::lock_guard<std::mutex> ctl(_controlMtx);
        if (_closing.load(std::memory_order_acquire))
            return;
        const uint32_t srcFrameBytes = _channels * _bytesPerSample;
        if (srcFrameBytes == 0)
            return;
        const uint32_t sourceFrames = inlen / srcFrameBytes;
        if (sourceFrames == 0)
            return;

        const int16_t* sourceS16 = nullptr;
        if (_sourceIsS16)
        {
            sourceS16 = static_cast<const int16_t*>(inbuf);
        }
        else
        {
            const size_t need = static_cast<size_t>(sourceFrames) * _channels;
            if (_convertScratch.size() < need)
                _convertScratch.resize(need);
            TVPConvertPCMTo16bits(_convertScratch.data(), inbuf,
                                  static_cast<tjs_int>(_channels),
                                  static_cast<tjs_int>(_bytesPerSample),
                                  static_cast<tjs_int>(_format.BitsPerSample), _format.IsFloat,
                                  static_cast<tjs_int>(sourceFrames), false);
            sourceS16 = _convertScratch.data();
        }

        std::lock_guard<std::mutex> lk(_mtx);
        UpdateProgressLocked();
        if (_blocks.size() >= _bufCount)
            return;
        if (sourceFrames > _ringCapacityFrames - _ringUsedFrames)
            return;
        const uint32_t first = std::min(sourceFrames, _ringCapacityFrames - _ringTail);
        std::memcpy(_ring.data() + static_cast<size_t>(_ringTail) * _channels, sourceS16,
                    static_cast<size_t>(first) * _channels * sizeof(int16_t));
        if (sourceFrames > first)
        {
            std::memcpy(_ring.data(), sourceS16 + static_cast<size_t>(first) * _channels,
                        static_cast<size_t>(sourceFrames - first) * _channels * sizeof(int16_t));
        }
        _ringTail = (_ringTail + sourceFrames) % _ringCapacityFrames;
        _ringUsedFrames += sourceFrames;
        const uint32_t blockBytes = sourceFrames * _streamFrameBytes;
        _blocks.push_back(blockBytes);
        _submittedBytes += blockBytes;
    }

    bool IsBufferValid() override
    {
        std::lock_guard<std::mutex> lk(_mtx);
        UpdateProgressLocked();
        if (_processedBlocks > 0)
            return true;
        return _processedBlocks + _blocks.size() < _bufCount;
    }

    bool IsValidFormat(tTVPWaveFormat& fmt) override
    {
        return _format.SamplesPerSec == fmt.SamplesPerSec &&
               _format.Channels == fmt.Channels &&
               _format.BitsPerSample == fmt.BitsPerSample &&
               _format.BytesPerSample == fmt.BytesPerSample &&
               _format.IsFloat == fmt.IsFloat;
    }

    tjs_uint GetCurrentPlaySamples() override
    {
        std::lock_guard<std::mutex> lk(_mtx);
        UpdateProgressLocked();
        return static_cast<tjs_uint>(_consumedBytes /
                                     std::max<uint32_t>(1, _streamFrameBytes));
    }

    tjs_uint GetLatencySamples() override { return 0; }

    float GetLatencySeconds() override { return 0.0f; }

    int GetRemainBuffers() override
    {
        std::lock_guard<std::mutex> lk(_mtx);
        UpdateProgressLocked();
        return static_cast<int>(_blocks.size());
    }

    void SetPosition(float, float, float) override {}

private:
    void DisposeUnitLocked()
    {
        if (!_unit)
            return;
        if (_started)
            AudioOutputUnitStop(_unit);
        if (_initialized)
            AudioUnitUninitialize(_unit);
        AudioComponentInstanceDispose(_unit);
        _unit = nullptr;
        _started = false;
        _initialized = false;
    }

    void UpdateProgressLocked()
    {
        if (_streamFrameBytes == 0)
            return;
        const uint64_t consumed = _consumedFrames * _streamFrameBytes;
        if (consumed <= _consumedBytes)
            return;
        uint64_t delta = consumed - _consumedBytes;
        _consumedBytes = consumed;
        while (delta > 0 && !_blocks.empty())
        {
            if (delta >= _blocks.front())
            {
                delta -= _blocks.front();
                _blocks.pop_front();
                ++_processedBlocks;
            }
            else
            {
                _blocks.front() -= static_cast<uint32_t>(delta);
                delta = 0;
            }
        }
    }

    void ClearQueueLocked()
    {
        _ringHead = _ringTail = _ringUsedFrames = 0;
        _submittedBytes = 0;
        _consumedBytes = 0;
        _consumedFrames = 0;
        _processedBlocks = 0;
        _blocks.clear();
        ++_generation;
    }

    static void ZeroOutput(AudioBufferList* ioData)
    {
        if (!ioData)
            return;
        for (UInt32 b = 0; b < ioData->mNumberBuffers; ++b)
        {
            if (ioData->mBuffers[b].mData && ioData->mBuffers[b].mDataByteSize > 0)
                std::memset(ioData->mBuffers[b].mData, 0,
                            ioData->mBuffers[b].mDataByteSize);
        }
    }

    static OSStatus RenderProc(void* inRefCon,
                               AudioUnitRenderActionFlags*,
                               const AudioTimeStamp*,
                               UInt32,
                               UInt32 inNumberFrames,
                               AudioBufferList* ioData)
    {
        auto* self = static_cast<tTVPSoundBufferCoreAudio*>(inRefCon);
        if (!self || !ioData)
            return noErr;
        self->_lifetime.Enter();
        if (self->_closing.load(std::memory_order_acquire))
            ZeroOutput(ioData);
        else
            self->Render(ioData, inNumberFrames);

        if (self->_lifetime.DropLast())
        {
            // Keep buffer deallocation off the realtime audio thread.
            dispatch_async_f(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), self, [](void* p) {
                delete static_cast<tTVPSoundBufferCoreAudio*>(p);
            });
        }
        return noErr;
    }

    void Render(AudioBufferList* ioData, UInt32 inNumberFrames)
    {
        ZeroOutput(ioData);
        if (!_playing.load(std::memory_order_acquire) ||
            _closing.load(std::memory_order_acquire) || _channels == 0)
            return;

        const uint32_t channels = _channels;
        float volume = _volume.load(std::memory_order_relaxed);
        if (volume < 0.0f)
            volume = 0.0f;
        const float pan = std::clamp(_pan.load(std::memory_order_relaxed), -1.0f, 1.0f);
        float leftGain = volume;
        float rightGain = volume;
        if (channels == 2)
        {
            if (pan > 0.0f)
                leftGain *= (1.0f - pan);
            else if (pan < 0.0f)
                rightGain *= (1.0f + pan);
        }

        bool single = ioData->mNumberBuffers == 1 && ioData->mBuffers[0].mData;
        UInt32 outChannels = channels;
        if (single)
        {
            outChannels = ioData->mBuffers[0].mNumberChannels;
            if (outChannels == 0)
                outChannels = channels;
        }
        else if (ioData->mNumberBuffers < channels)
        {
            return;
        }

        int16_t scratch[1024 * 2];
        uint32_t frameBase = 0;
        while (frameBase < inNumberFrames)
        {
            uint32_t cap = std::min<uint32_t>(inNumberFrames - frameBase, 1024u);
            uint32_t taken = 0;
            {
                std::lock_guard<std::mutex> lk(_mtx);
                if (_playing.load(std::memory_order_acquire) && _ringUsedFrames > 0)
                {
                    taken = std::min(cap, _ringUsedFrames);
                    const uint32_t first =
                        std::min(taken, _ringCapacityFrames - _ringHead);
                    std::memcpy(scratch,
                                _ring.data() + static_cast<size_t>(_ringHead) * channels,
                                static_cast<size_t>(first) * channels * sizeof(int16_t));
                    if (taken > first)
                    {
                        std::memcpy(scratch + static_cast<size_t>(first) * channels,
                                    _ring.data(),
                                    static_cast<size_t>(taken - first) * channels *
                                        sizeof(int16_t));
                    }
                    _ringHead = (_ringHead + taken) % _ringCapacityFrames;
                    _ringUsedFrames -= taken;
                    _consumedFrames += taken;
                }
            }
            if (taken == 0)
                break;

            if (single)
            {
                int16_t* dst = static_cast<int16_t*>(ioData->mBuffers[0].mData);
                const size_t capacitySamples =
                    ioData->mBuffers[0].mDataByteSize / sizeof(int16_t);
                if (outChannels == channels)
                {
                    if (leftGain == 1.0f && rightGain == 1.0f)
                    {
                        const size_t offset =
                            static_cast<size_t>(frameBase) * outChannels;
                        const size_t samples = static_cast<size_t>(taken) * channels;
                        if (offset + samples <= capacitySamples)
                            std::memcpy(dst + offset, scratch,
                                        samples * sizeof(int16_t));
                    }
                    else
                    {
                        for (uint32_t f = 0; f < taken; ++f)
                        {
                            const size_t frameOffset =
                                (static_cast<size_t>(frameBase) + f) * outChannels;
                            if (frameOffset + outChannels > capacitySamples)
                                break;
                            for (uint32_t c = 0; c < channels; ++c)
                            {
                                const float gain = c == 0 ? leftGain
                                                          : (channels == 2 ? rightGain
                                                                           : leftGain);
                                float v = static_cast<float>(scratch[f * channels + c]) * gain;
                                long rounded = std::lround(v);
                                if (rounded > 32767)
                                    rounded = 32767;
                                else if (rounded < -32768)
                                    rounded = -32768;
                                dst[frameOffset + c] = static_cast<int16_t>(rounded);
                            }
                        }
                    }
                }
                else if (outChannels == 1 && channels == 2)
                {
                    for (uint32_t f = 0; f < taken; ++f)
                    {
                        const size_t offset = static_cast<size_t>(frameBase) + f;
                        if (offset >= capacitySamples)
                            break;
                        const float mix = (static_cast<float>(scratch[f * 2]) +
                                           static_cast<float>(scratch[f * 2 + 1])) *
                                          0.5f * leftGain;
                        long rounded = std::lround(mix);
                        if (rounded > 32767)
                            rounded = 32767;
                        else if (rounded < -32768)
                            rounded = -32768;
                        dst[offset] = static_cast<int16_t>(rounded);
                    }
                }
                else if (outChannels == 2 && channels == 1)
                {
                    for (uint32_t f = 0; f < taken; ++f)
                    {
                        const size_t offset =
                            (static_cast<size_t>(frameBase) + f) * 2;
                        if (offset + 2 > capacitySamples)
                            break;
                        const float v = static_cast<float>(scratch[f]) * leftGain;
                        long rounded = std::lround(v);
                        if (rounded > 32767)
                            rounded = 32767;
                        else if (rounded < -32768)
                            rounded = -32768;
                        dst[offset] = static_cast<int16_t>(rounded);
                        dst[offset + 1] = static_cast<int16_t>(rounded);
                    }
                }
            }
            else
            {
                for (uint32_t c = 0; c < channels; ++c)
                {
                    const AudioBuffer& buffer = ioData->mBuffers[c];
                    if (!buffer.mData)
                        continue;
                    int16_t* dst = static_cast<int16_t*>(buffer.mData);
                    const size_t capacitySamples = buffer.mDataByteSize / sizeof(int16_t);
                    const float gain = c == 0 ? leftGain : rightGain;
                    for (uint32_t f = 0; f < taken; ++f)
                    {
                        const size_t offset = static_cast<size_t>(frameBase) + f;
                        if (offset >= capacitySamples)
                            break;
                        const float v =
                            static_cast<float>(scratch[f * channels + c]) * gain;
                        long rounded = std::lround(v);
                        if (rounded > 32767)
                            rounded = 32767;
                        else if (rounded < -32768)
                            rounded = -32768;
                        dst[offset] = static_cast<int16_t>(rounded);
                    }
                }
            }
            frameBase += taken;
        }
    }
};
} // namespace

static bool g_soundInitialized = false;
void TVPInitDirectSound(int)
{
    if (!g_soundInitialized)
        g_soundInitialized = true;
}

void TVPUninitDirectSound() {}

iTVPSoundBuffer* TVPCreateSoundBuffer(tTVPWaveFormat& fmt, int bufcount)
{
    auto* s = new tTVPSoundBufferCoreAudio(fmt, bufcount);
    if (s->Init())
        return s;
    delete s;
    return nullptr;
}

// Register the host UI backend before the engine starts. Implemented as a
// constructor-priority-free hook called from macos_entry StartEngine.
namespace krkrwgpu3::mac
{
void RegisterUiBackend()
{
    hostui::SetBackend(&g_uiBackend);
}
} // namespace krkrwgpu3::mac
