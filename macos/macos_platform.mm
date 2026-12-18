// macOS desktop platform layer for the S9 host. Uses SDL3 for the Cocoa
// window, mouse/keyboard events, text input and audio; rendering is wgpu Metal
// through the shared Rust presenter.
#include "macos_internal.h"
#include "macos_output.h"

#include "tjsCommHead.h"
#include "Platform.h"
#include "PlatformView.h"
#include "PlatformAudio.h"
#include "PlatformFile.h"
#include "PlatformMutex.h"
#include "WaveFormatConverter.h"
#include "common/PlatformServices.h"
#include "common/HostUi.h"
#include "RustBridge.h"
#include <atomic>
#include "TVPDebug.h"
#include "TVPStorage.h"
#include "TVPSystem.h"
#include "tvpinputdefs.h"
#include "common/PlatformPump.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#include <cstdlib>
#include <deque>
#include <dlfcn.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace
{
SDL_Window* g_window = nullptr;
SDL_MetalView g_metalView = nullptr;
std::string g_title = "TVP Engine";
bool g_fullscreen = false;
uint64_t g_outputGeneration = 1;
std::atomic<uint64_t> g_session{0};
std::atomic<uint64_t> g_wakeSequence{0};
bool g_quitPosted = false;

uint64_t NowMs()
{
    using clock = std::chrono::steady_clock;
    static const clock::time_point start = clock::now();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start).count());
}

void WindowPixelSize(int& w, int& h)
{
    w = h = 0;
    if (g_window)
    {
        if (!SDL_GetWindowSizeInPixels(g_window, &w, &h) || w <= 0 || h <= 0)
            SDL_GetWindowSize(g_window, &w, &h);
    }
}

void WindowLogicalSize(int& w, int& h)
{
    w = h = 0;
    if (g_window)
        SDL_GetWindowSize(g_window, &w, &h);
}

krkrsdl3::EngineEvent MakePointer(SDL_EventType type, float x, float y)
{
    krkrsdl3::EngineEvent event;
    event.type = type == SDL_EVENT_MOUSE_BUTTON_DOWN
                     ? krkrsdl3::EventType::PointerDown
                     : (type == SDL_EVENT_MOUSE_BUTTON_UP
                            ? krkrsdl3::EventType::PointerUp
                            : krkrsdl3::EventType::PointerMove);
    event.phase = event.type == krkrsdl3::EventType::PointerDown
                      ? krkrsdl3::InputPhase::Down
                      : (event.type == krkrsdl3::EventType::PointerUp
                             ? krkrsdl3::InputPhase::Up
                             : krkrsdl3::InputPhase::Move);
    event.timestampNs = krkrsdl3::platform::NowNs();
    event.deviceId = 1;
    event.pointerId = 0;
    event.space = krkrsdl3::CoordinateSpace::Normalized;
    event.x = std::clamp(x, 0.0f, 1.0f);
    event.y = std::clamp(y, 0.0f, 1.0f);
    return event;
}

void PumpOneEvent(const SDL_Event& ev)
{
    int ww = 1, wh = 1;
    WindowLogicalSize(ww, wh);
    if (ww <= 0)
        ww = 1;
    if (wh <= 0)
        wh = 1;
    switch (ev.type)
    {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        {
            if (!g_quitPosted)
            {
                g_quitPosted = true;
                krkrsdl3::EngineEvent event;
                event.type = krkrsdl3::EventType::Close;
                event.timestampNs = krkrsdl3::platform::NowNs();
                krkrsdl3::mac::PostEvent(event);
            }
            break;
        }
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_METAL_VIEW_RESIZED:
        case SDL_EVENT_WINDOW_RESIZED:
        {
            int w = 0, h = 0;
            WindowPixelSize(w, h);
            if (w > 0 && h > 0)
            {
                krkrsdl3::mac::ResizeOutput(w, h);
                krkrsdl3::EngineEvent event;
                event.type = krkrsdl3::EventType::Resize;
                event.timestampNs = krkrsdl3::platform::NowNs();
                event.logicalW = ww;
                event.logicalH = wh;
                event.pixelsW = w;
                event.pixelsH = h;
                krkrsdl3::mac::PostEvent(event);
            }
            break;
        }
        case SDL_EVENT_WINDOW_MINIMIZED:
        case SDL_EVENT_WINDOW_HIDDEN:
        {
            krkrsdl3::EngineEvent event;
            event.type = krkrsdl3::EventType::EnterBackground;
            event.timestampNs = krkrsdl3::platform::NowNs();
            krkrsdl3::mac::PostEvent(event);
            break;
        }
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_SHOWN:
        {
            krkrsdl3::EngineEvent event;
            event.type = krkrsdl3::EventType::EnterForeground;
            event.timestampNs = krkrsdl3::platform::NowNs();
            krkrsdl3::mac::PostEvent(event);
            break;
        }
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            float x = 0, y = 0;
            if (ev.type == SDL_EVENT_MOUSE_MOTION)
            {
                x = ev.motion.x / ww;
                y = ev.motion.y / wh;
            }
            else
            {
                x = ev.button.x / ww;
                y = ev.button.y / wh;
            }
            krkrsdl3::mac::PostEvent(MakePointer(static_cast<SDL_EventType>(ev.type), x, y));
            break;
        }
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
        {
            if (ev.key.repeat)
                break;
            krkrsdl3::EngineEvent event;
            event.type = ev.type == SDL_EVENT_KEY_DOWN ? krkrsdl3::EventType::KeyDown
                                                       : krkrsdl3::EventType::KeyUp;
            event.timestampNs = krkrsdl3::platform::NowNs();
            event.scancode = ev.key.scancode;
            event.keycode = TVPConvertKeyCodeToVKCode(ev.key.scancode);
            event.mod = 0;
            krkrsdl3::mac::PostEvent(event);
            break;
        }
        case SDL_EVENT_TEXT_INPUT:
        {
            if (!ev.text.text || !*ev.text.text)
                break;
            krkrsdl3::EngineEvent event;
            event.type = krkrsdl3::EventType::TextInput;
            event.timestampNs = krkrsdl3::platform::NowNs();
            event.text = ev.text.text;
            krkrsdl3::mac::PostEvent(event);
            break;
        }
        default:
            break;
    }
}

// Test-only automation driven through SDL_PushEvent so the complete game uses
// the same SDL event path as a real desktop user.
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
    SDL_Scancode scancode = SDL_SCANCODE_UNKNOWN;
    SDL_Keycode key = 0;
    int width = 0;
    int height = 0;
    std::string shotPath;
};

void CaptureWindowToFile(const std::string& path)
{
    std::vector<uint8_t> rgba;
    int frameW = 0, frameH = 0;
    if (krkrsdl3::mac::CaptureOutputFrame(rgba, frameW, frameH))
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
            CFURLRef url =
                (CFURLRef)[NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
            CGImageDestinationRef dest =
                CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
            bool ok = false;
            if (dest)
            {
                CGImageDestinationAddImage(dest, image, nullptr);
                ok = CGImageDestinationFinalize(dest);
                CFRelease(dest);
            }
            TVPConsoleLog("[KRSDL3] screenshot %s size=%dx%d ok=%d (frame)", path.c_str(),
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
    SDL_PropertiesID props = SDL_GetWindowProperties(g_window);
    NSWindow* nsWindow = (NSWindow*)SDL_GetPointerProperty(
        props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    if (!nsWindow)
    {
        TVPConsoleLog("[KRSDL3] screenshot unavailable (no NSWindow)");
        return;
    }
    const long number = static_cast<long>([nsWindow windowNumber]);
    using CaptureFn = CGImageRef (*)(CGRect, CGWindowListOption, CGWindowID,
                                     CGWindowImageOption);
    CaptureFn capture = reinterpret_cast<CaptureFn>(
        dlsym(RTLD_DEFAULT, "CGWindowListCreateImage"));
    CGImageRef image = capture ? capture(CGRectNull, kCGWindowListOptionIncludingWindow,
                                         (CGWindowID)number,
                                         kCGWindowImageBoundsIgnoreFraming)
                               : nullptr;
    if (!image)
    {
        TVPConsoleLog("[KRSDL3] screenshot %s window=%ld failed (CGWindowListCreateImage)",
                      path.c_str(), number);
        return;
    }
    CFURLRef url = (CFURLRef)[NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
    CGImageDestinationRef dest = CGImageDestinationCreateWithURL(
        url, CFSTR("public.png"), 1, nullptr);
    if (dest)
    {
        CGImageDestinationAddImage(dest, image, nullptr);
        const bool ok = CGImageDestinationFinalize(dest);
        CFRelease(dest);
        TVPConsoleLog("[KRSDL3] screenshot %s window=%ld size=%zux%zu ok=%d", path.c_str(),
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

void AddKey(std::vector<AutoAction>& list, double atSec, SDL_Scancode scancode, SDL_Keycode key)
{
    AutoAction action;
    action.atSec = atSec;
    action.kind = AutoKind::Key;
    action.scancode = scancode;
    action.key = key;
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
            const SDL_Scancode sc = SDL_GetScancodeFromName(fields[2].c_str());
            AddKey(g_autoActions, at, sc, SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false));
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
        const SDL_WindowID windowId = g_window ? SDL_GetWindowID(g_window) : 0;
        switch (action.kind)
        {
            case AutoKind::Shot:
                TVPConsoleLog("[KRSDL3] automation shot %s", action.shotPath.c_str());
                CaptureWindowToFile(action.shotPath);
                break;
            case AutoKind::Click:
            {
                int w = 1280, h = 720;
                WindowLogicalSize(w, h);
                const float x = action.nx * w;
                const float y = action.ny * h;
                TVPConsoleLog("[KRSDL3] automation click %.3f,%.3f logical=%.1f,%.1f t=%.2f",
                              action.nx, action.ny, x, y, action.atSec);
                SDL_Event motion{};
                motion.type = SDL_EVENT_MOUSE_MOTION;
                motion.motion.windowID = windowId;
                motion.motion.x = x;
                motion.motion.y = y;
                SDL_PushEvent(&motion);
                SDL_Event down{};
                down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
                down.button.windowID = windowId;
                down.button.button = SDL_BUTTON_LEFT;
                down.button.x = x;
                down.button.y = y;
                down.button.clicks = 1;
                SDL_PushEvent(&down);
                SDL_Event up{};
                up.type = SDL_EVENT_MOUSE_BUTTON_UP;
                up.button.windowID = windowId;
                up.button.button = SDL_BUTTON_LEFT;
                up.button.x = x;
                up.button.y = y;
                up.button.clicks = 1;
                SDL_PushEvent(&up);
                break;
            }
            case AutoKind::Key:
            {
                TVPConsoleLog("[KRSDL3] automation key %d t=%.2f",
                              static_cast<int>(action.scancode), action.atSec);
                SDL_Event down{};
                down.type = SDL_EVENT_KEY_DOWN;
                down.key.windowID = windowId;
                down.key.scancode = action.scancode;
                down.key.key = action.key;
                SDL_PushEvent(&down);
                SDL_Event up{};
                up.type = SDL_EVENT_KEY_UP;
                up.key.windowID = windowId;
                up.key.scancode = action.scancode;
                up.key.key = action.key;
                SDL_PushEvent(&up);
                break;
            }
            case AutoKind::Quit:
            {
                TVPConsoleLog("[KRSDL3] automation quit t=%.2f", action.atSec);
                SDL_Event quit{};
                quit.type = SDL_EVENT_QUIT;
                SDL_PushEvent(&quit);
                break;
            }
            case AutoKind::Resize:
            {
                TVPConsoleLog("[KRSDL3] automation resize %dx%d t=%.2f", action.width,
                              action.height, action.atSec);
                if (g_window && action.width > 0 && action.height > 0)
                    SDL_SetWindowSize(g_window, action.width, action.height);
                break;
            }
            case AutoKind::Minimize:
            {
                TVPConsoleLog("[KRSDL3] automation minimize t=%.2f", action.atSec);
                if (g_window)
                    SDL_MinimizeWindow(g_window);
                break;
            }
            case AutoKind::Restore:
            {
                TVPConsoleLog("[KRSDL3] automation restore t=%.2f", action.atSec);
                if (g_window)
                    SDL_RestoreWindow(g_window);
                break;
            }
        }
    }
}
} // namespace

namespace krkrsdl3::mac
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
        TVPConsoleLog("[KRSDL3] automation start actions=%zu", g_autoActions.size());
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

void PumpSdlEvents()
{
    RunAutomation();
    SDL_Event ev;
    while (SDL_PollEvent(&ev))
        PumpOneEvent(ev);
}

bool WaitSdlEvent(int timeoutMs)
{
    RunAutomation();
    SDL_Event ev;
    if (timeoutMs <= 0)
        return false;
    if (!SDL_WaitEventTimeout(&ev, std::min(timeoutMs, 16)))
        return false;
    PumpOneEvent(ev);
    return true;
}

SDL_Window* Window()
{
    return g_window;
}

void* MetalView()
{
    return g_metalView;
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
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_AUDIO))
    {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
    g_window = SDL_CreateWindow("TVP Engine", 1280, 720,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!g_window)
    {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }
    g_metalView = SDL_Metal_CreateView(g_window);
    if (!g_metalView)
    {
        std::fprintf(stderr, "SDL_Metal_CreateView failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(g_window);
        g_window = nullptr;
        SDL_Quit();
        return false;
    }
    int w = 0, h = 0;
    WindowPixelSize(w, h);
    mac::SetOutputView(g_metalView, w, h);
    SDL_StartTextInput(g_window);
    InitAutomation();
    return true;
}

void ShutdownHost()
{
    mac::ClearOutputView();
    if (g_metalView)
    {
        SDL_Metal_DestroyView(g_metalView);
        g_metalView = nullptr;
    }
    if (g_window)
    {
        SDL_DestroyWindow(g_window);
        g_window = nullptr;
    }
    SDL_Quit();
}
} // namespace krkrsdl3::mac

namespace krkrsdl3::software
{
bool PresentFrame(const uint8_t*, int, int, int) { return false; }
bool LastPresentOK() { return false; }
} // namespace krkrsdl3::software

namespace krkrsdl3
{
namespace platform
{
void InitializePump()
{
    g_wakeSequence.fetch_add(1, std::memory_order_acq_rel);
}

void ShutdownPump()
{
    g_wakeSequence.fetch_add(1, std::memory_order_acq_rel);
}

int PollEvent(EngineEvent&) { return 0; }

int WaitEvent(EngineEvent&, int timeoutMs, uint64_t seenSequence)
{
    if (timeoutMs <= 0 || g_wakeSequence.load(std::memory_order_acquire) != seenSequence)
        return 0;
    SDL_Delay(static_cast<Uint32>(std::min(timeoutMs, 16)));
    return 0;
}

uint64_t WakeSequence()
{
    return g_wakeSequence.load(std::memory_order_acquire);
}

void Wake()
{
    // The macOS main loop still uses bounded SDL_WaitEventTimeout; Wake records
    // the notification in the sequence without pushing a new SDL event type.
    g_wakeSequence.fetch_add(1, std::memory_order_acq_rel);
}
bool QuitPending() { return false; }
uint64_t NowNs()
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}
} // namespace platform
} // namespace krkrsdl3

// --- PlatformView.h ---
void TVPSetWindowTitle(const char* title)
{
    if (title)
    {
        g_title = title;
        if (g_window)
            SDL_SetWindowTitle(g_window, title);
    }
}

std::string TVPGetWindowTitle()
{
    return g_title;
}

void TVPSetWindowFullscreen(bool isFullscreen)
{
    g_fullscreen = isFullscreen;
    if (g_window)
        SDL_SetWindowFullscreen(g_window, isFullscreen);
}

void TVPGetWindowSize(int* w, int* h)
{
    int width = 0, height = 0;
    WindowPixelSize(width, height);
    if (w)
        *w = width;
    if (h)
        *h = height;
}

void TVPSetWindowSize(int w, int h)
{
    if (g_window && w > 0 && h > 0)
        SDL_SetWindowSize(g_window, w, h);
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
    if (g_window)
        SDL_StartTextInput(g_window);
}

void TVPHideIME()
{
    if (g_window)
        SDL_StopTextInput(g_window);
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
class MacUiBackend final : public krkrsdl3::hostui::Backend
{
public:
    bool ShowInput(uint64_t request,
                   const std::string& title,
                   const std::string& prompt,
                   const std::string& text,
                   const std::vector<std::string>&) override
    {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION,
                                 title.empty() ? "Input" : title.c_str(),
                                 prompt.empty() ? "Input box unavailable on macOS host" : prompt.c_str(),
                                 g_window);
        krkrsdl3::hostui::CompleteRequest(0, request, -1, "");
        return true;
    }
    bool ShowMessage(uint64_t request,
                     const std::string& title,
                     const std::string& text,
                     const std::vector<std::string>&) override
    {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION,
                                 title.empty() ? "TVP" : title.c_str(), text.c_str(), g_window);
        krkrsdl3::hostui::CompleteRequest(1, request, 0, "");
        return true;
    }
    bool ShowMenu(uint64_t request,
                  int,
                  int,
                  const std::vector<std::string>&,
                  const std::vector<int>&,
                  const std::vector<bool>&) override
    {
        krkrsdl3::hostui::CompleteRequest(2, request, -1, "");
        return true;
    }
    bool ShowFile(uint64_t request, int, const std::string&, const std::string&) override
    {
        krkrsdl3::hostui::CompleteRequest(3, request, -1, "");
        return true;
    }
    void CancelAll() override {}
    void Dismiss(uint64_t) override {}
};
MacUiBackend g_uiBackend;
} // namespace

// --- SDL3 audio backend (macOS host) ---
namespace
{
class tTVPSoundBufferSDL : public iTVPSoundBuffer
{
public:
    std::mutex _mtx;
    bool _playing = false;
    float _volume = 1.0f;
    float _pan = 0.0f;
    uint32_t _bufCount = 0;
    SDL_AudioStream* _stream = nullptr;
    SDL_AudioSpec _spec{};
    tTVPWaveFormat _format{};
    uint32_t _streamFrameBytes = 0;
    bool _convertToS16 = false;
    std::vector<int16_t> _convertScratch;
    uint64_t _submittedBytes = 0;
    uint64_t _consumedBytes = 0;
    uint64_t _processedBlocks = 0;
    std::deque<uint32_t> _blocks;

    static SDL_AudioFormat ToSDLFormat(const tTVPWaveFormat& fmt)
    {
        const uint32_t bytes = fmt.BytesPerSample ? fmt.BytesPerSample : fmt.BitsPerSample / 8;
        if (fmt.IsFloat)
            return fmt.BitsPerSample == 32 && bytes == 4 ? SDL_AUDIO_F32LE : SDL_AUDIO_UNKNOWN;
        if (fmt.BitsPerSample == 8 && bytes == 1)
            return SDL_AUDIO_S8;
        if (fmt.BitsPerSample == 16 && bytes == 2)
            return SDL_AUDIO_S16LE;
        if (fmt.BitsPerSample == 32 && bytes == 4)
            return SDL_AUDIO_S32LE;
        return SDL_AUDIO_UNKNOWN;
    }

    tTVPSoundBufferSDL(const tTVPWaveFormat& fmt, int bufcount)
      : _bufCount(bufcount > 0 ? static_cast<uint32_t>(bufcount) : 0), _format(fmt)
    {
    }
    ~tTVPSoundBufferSDL() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        _playing = false;
        if (_stream)
        {
            SDL_PauseAudioStreamDevice(_stream);
            SDL_DestroyAudioStream(_stream);
            _stream = nullptr;
        }
    }
    bool Init() override
    {
        if (_bufCount == 0 || _bufCount > 256 || _format.SamplesPerSec == 0 ||
            _format.Channels == 0 || _format.Channels > 2)
            return false;
        _spec.format = ToSDLFormat(_format);
        _convertToS16 = _spec.format == SDL_AUDIO_UNKNOWN;
        if (_convertToS16)
        {
            _spec.format = SDL_AUDIO_S16LE;
            _spec.channels = static_cast<int>(_format.Channels);
        }
        else
        {
            _spec.channels = static_cast<int>(_format.Channels);
        }
        _spec.freq = static_cast<int>(_format.SamplesPerSec);
        _streamFrameBytes = SDL_AUDIO_FRAMESIZE(_spec);
        if (_streamFrameBytes == 0)
            return false;
        _stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &_spec, nullptr,
                                            nullptr);
        if (!_stream)
        {
            TVPConsoleLog("[KRSDL3] audio open failed rate=%u channels=%u bits=%u float=%d: %s",
                          static_cast<unsigned>(_format.SamplesPerSec),
                          static_cast<unsigned>(_format.Channels),
                          static_cast<unsigned>(_format.BitsPerSample), _format.IsFloat ? 1 : 0,
                          SDL_GetError());
            return false;
        }
        SDL_SetAudioStreamGain(_stream, _volume);
        return true;
    }
    void Release() override { delete this; }

    void UpdateProgressLocked()
    {
        if (!_stream)
            return;
        const int queued = SDL_GetAudioStreamQueued(_stream);
        const uint64_t queuedBytes = queued > 0 ? static_cast<uint64_t>(queued) : 0;
        const uint64_t totalConsumed = _submittedBytes > queuedBytes
                                           ? _submittedBytes - queuedBytes
                                           : 0;
        if (totalConsumed <= _consumedBytes)
            return;
        uint64_t delta = totalConsumed - _consumedBytes;
        _consumedBytes = totalConsumed;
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
    void ClearLocked()
    {
        if (_stream)
            SDL_ClearAudioStream(_stream);
        _submittedBytes = 0;
        _consumedBytes = 0;
        _processedBlocks = 0;
        _blocks.clear();
    }

    void Play() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        if (_playing || !_stream)
            return;
        SDL_ResumeAudioStreamDevice(_stream);
        _playing = true;
    }
    void Pause() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        if (!_playing || !_stream)
            return;
        SDL_PauseAudioStreamDevice(_stream);
        _playing = false;
    }
    void Stop() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        _playing = false;
        if (_stream)
            SDL_PauseAudioStreamDevice(_stream);
        ClearLocked();
    }
    void Reset() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        ClearLocked();
    }
    bool IsPlaying() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        return _playing;
    }
    void SetVolume(float v) override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        _volume = v;
        if (_stream)
            SDL_SetAudioStreamGain(_stream, v);
    }
    float GetVolume() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        if (_stream)
        {
            const float gain = SDL_GetAudioStreamGain(_stream);
            if (gain >= 0.0f)
                _volume = gain;
        }
        return _volume;
    }
    void SetPan(float v) override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        _pan = v;
    }
    float GetPan() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        return _pan;
    }
    void AppendBuffer(const void* inbuf, unsigned int inlen) override
    {
        if (!inbuf || inlen == 0)
            return;
        std::lock_guard<std::mutex> lock(_mtx);
        if (!_stream || _blocks.size() >= _bufCount)
            return;
        const uint8_t* data = static_cast<const uint8_t*>(inbuf);
        uint32_t length = inlen;
        if (_convertToS16)
        {
            const uint32_t srcFrameBytes =
                static_cast<uint32_t>(_format.Channels) *
                (_format.BytesPerSample ? _format.BytesPerSample : _format.BitsPerSample / 8);
            if (srcFrameBytes == 0)
                return;
            const uint32_t frames = inlen / srcFrameBytes;
            if (frames == 0)
                return;
            _convertScratch.resize(static_cast<size_t>(frames) * _format.Channels);
            TVPConvertPCMTo16bits(_convertScratch.data(), inbuf,
                                  static_cast<tjs_int>(_format.Channels),
                                  static_cast<tjs_int>(_format.BytesPerSample),
                                  static_cast<tjs_int>(_format.BitsPerSample),
                                  _format.IsFloat, static_cast<tjs_int>(frames), false);
            data = reinterpret_cast<const uint8_t*>(_convertScratch.data());
            length = static_cast<uint32_t>(_convertScratch.size() * sizeof(int16_t));
        }
        if (!SDL_PutAudioStreamData(_stream, data, static_cast<int>(length)))
            return;
        _submittedBytes += length;
        _blocks.push_back(length);
    }
    bool IsBufferValid() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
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
        std::lock_guard<std::mutex> lock(_mtx);
        UpdateProgressLocked();
        return static_cast<tjs_uint>(_consumedBytes / std::max<uint32_t>(1, _streamFrameBytes));
    }
    tjs_uint GetLatencySamples() override { return 0; }
    float GetLatencySeconds() override { return 0.0f; }
    int GetRemainBuffers() override
    {
        std::lock_guard<std::mutex> lock(_mtx);
        UpdateProgressLocked();
        return static_cast<int>(_blocks.size());
    }
    void SetPosition(float, float, float) override {}
};
} // namespace

static bool g_soundInitialized = false;
void TVPInitDirectSound(int)
{
    if (!g_soundInitialized)
    {
        g_soundInitialized = true;
        if (!SDL_WasInit(SDL_INIT_AUDIO))
            SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
}

void TVPUninitDirectSound() {}

iTVPSoundBuffer* TVPCreateSoundBuffer(tTVPWaveFormat& fmt, int bufcount)
{
    auto* s = new tTVPSoundBufferSDL(fmt, bufcount);
    if (s->Init())
        return s;
    delete s;
    return nullptr;
}

// Register the host UI backend before the engine starts. Implemented as a
// constructor-priority-free hook called from macos_entry StartEngine.
namespace krkrsdl3::mac
{
void RegisterUiBackend()
{
    hostui::SetBackend(&g_uiBackend);
}
} // namespace krkrsdl3::mac
