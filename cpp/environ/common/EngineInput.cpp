#include "EngineInput.h"

#include "tjsCommHead.h"

#include "MainWindowLayer.h"
#include "Platform.h"
#include "TVPCompositor.h"
#include "TVPDebug.h"
#include "WindowIntf.h"
#include "eventCallbackFun.h"

#include <map>

namespace
{
// Touch event handling.
enum TouchState
{
    STATE_IDLE,
    STATE_SINGLE_FINGER, // 单指状态（处理左键和移动）
    STATE_MULTI_FINGER,  // 多指状态（处理右键）
    STATE_MENU
};

struct Finger
{
    uint32_t id;
    float x, y;           // 归一化坐标
    float startX, startY; // 按下时的位置
    uint64_t downTime;
    bool active;
    bool moved;

    Finger() : id(0), x(0), y(0), startX(0), startY(0), downTime(0), active(false), moved(false) {}
};

TouchState state = STATE_IDLE;
std::map<uint32_t, Finger> fingers;
bool leftPressed = false;
bool multiMoved = false;
float lastX = 0.0f, lastY = 0.0f;

bool SendMouseEvent(const krkrwgpu3::EngineEventHost& host, tTVPMouseButton button, bool down,
                    float pX, float pY)
{
    int pixelX = 0, pixelY = 0;
    if (!host.mapPointer || !host.mapPointer(host.context, pX, pY, pixelX, pixelY))
        return false;

    tTVPMouseButton tmp = mbX1;
    switch (button)
    {
        case mbRight:
            tmp = mbRight;
            break;
        case mbMiddle:
            tmp = mbMiddle;
            break;
        case mbLeft:
            tmp = mbLeft;
            break;
        default:
            break;
    }

    if (tmp != mbX1)
    {
        if (down)
        {
            krkrwgpu3::KRKR_Trig_MouseDown(tmp, pixelX, pixelY);
        }
        else
        {
            krkrwgpu3::KRKR_Trig_MouseUp(tmp, pixelX, pixelY);
        }
    }
    return tmp != mbX1;
}

void SendMouseMotion(const krkrwgpu3::EngineEventHost& host, float pX, float pY)
{
    int pixelX = 0, pixelY = 0;
    if (!host.mapPointer || !host.mapPointer(host.context, pX, pY, pixelX, pixelY))
        return;
    krkrwgpu3::KRKR_Trig_MouseMove(pixelX, pixelY);
}

void ReleaseLeftButton(const krkrwgpu3::EngineEventHost& host, float x, float y)
{
    if (!leftPressed)
        return;
    SendMouseEvent(host, mbLeft, false, x, y);
    leftPressed = false;
}

void ResetTouchState(const krkrwgpu3::EngineEventHost& host)
{
    ReleaseLeftButton(host, lastX, lastY);
    fingers.clear();
    state = STATE_IDLE;
    multiMoved = false;
}

void HandleFingerDown(const krkrwgpu3::EngineEvent& e, const krkrwgpu3::EngineEventHost& host)
{
    Finger f;
    f.id = e.pointerId;
    f.x = f.startX = e.x;
    f.y = f.startY = e.y;
    f.downTime = e.timestampNs;
    f.active = true;
    f.moved = false;
    lastX = e.x;
    lastY = e.y;

    fingers[e.pointerId] = f;

    if (fingers.size() == 1)
    {
        // Delay the left button press until movement or release. This keeps
        // single-finger dragging working (down+motion are sent together on
        // the first move) without emitting a spurious left click when a
        // second finger arrives for a two-finger right click.
        state = STATE_SINGLE_FINGER;
        leftPressed = false;
        multiMoved = false;
    }
    else if (fingers.size() == 2)
    {
        // Two-finger gesture: release an in-progress drag, but do not click.
        ReleaseLeftButton(host, lastX, lastY);
        state = STATE_MULTI_FINGER;
        multiMoved = false;
    }
    else
    {
        // Three fingers: open the system menu.
        ReleaseLeftButton(host, lastX, lastY);
        state = STATE_MENU;
        int windowWidth = 0, windowHeight = 0;
        if (host.windowLogicalSize)
            host.windowLogicalSize(host.context, windowWidth, windowHeight);
        int pixelX = static_cast<int>(f.x * windowWidth);
        int pixelY = static_cast<int>(f.y * windowHeight);
        TVPInvokeMenu(pixelX, pixelY);
        fingers.clear();
        state = STATE_IDLE;
        multiMoved = false;
    }
}

void HandleFingerUp(const krkrwgpu3::EngineEvent& e, const krkrwgpu3::EngineEventHost& host)
{
    auto it = fingers.find(e.pointerId);
    if (it == fingers.end())
        return;

    const Finger f = it->second;
    fingers.erase(it);
    lastX = f.x;
    lastY = f.y;

    if (fingers.empty())
    {
        if (state == STATE_SINGLE_FINGER)
        {
            if (!f.moved)
            {
                // A plain tap is a left click, sent on release so a second
                // finger arriving first can still become a two-finger tap.
                if (SendMouseEvent(host, mbLeft, true, f.x, f.y))
                    leftPressed = true;
            }
            else if (!leftPressed)
            {
                // The first move happened while the pointer was not mappable;
                // establish the press before releasing it.
                if (SendMouseEvent(host, mbLeft, true, f.startX, f.startY))
                    leftPressed = true;
            }
            ReleaseLeftButton(host, f.x, f.y);
        }
        else if (state == STATE_MULTI_FINGER)
        {
            if (!multiMoved && !f.moved)
            {
                SendMouseEvent(host, mbRight, true, f.x, f.y);
                SendMouseEvent(host, mbRight, false, f.x, f.y);
            }
        }
        state = STATE_IDLE;
        multiMoved = false;
    }
}

void HandleFingerMotion(const krkrwgpu3::EngineEvent& e, const krkrwgpu3::EngineEventHost& host)
{
    auto it = fingers.find(e.pointerId);
    if (it == fingers.end())
        return;

    Finger& f = it->second;

    // 检查是否移动
    float dx = e.x - f.startX;
    float dy = e.y - f.startY;
    float moveDist = dx * dx + dy * dy;

    if (moveDist > 0.000001f)
    { // 移动阈值（足够小以支持进度条拖动）
        f.moved = true;
        f.x = e.x;
        f.y = e.y;
        lastX = e.x;
        lastY = e.y;

        if (state == STATE_SINGLE_FINGER)
        {
            if (!leftPressed &&
                SendMouseEvent(host, mbLeft, true, f.startX, f.startY))
                leftPressed = true;
            if (leftPressed)
                SendMouseMotion(host, f.x, f.y);
        }
        else if (state == STATE_MULTI_FINGER)
        {
            multiMoved = true;
        }
    }
}

void HandleFingerCancel(const krkrwgpu3::EngineEvent& e,
                        const krkrwgpu3::EngineEventHost& host)
{
    auto it = fingers.find(e.pointerId);
    if (it == fingers.end())
        return;

    const Finger f = it->second;
    fingers.erase(it);
    lastX = f.x;
    lastY = f.y;
    ReleaseLeftButton(host, f.x, f.y);
    if (fingers.empty())
    {
        state = STATE_IDLE;
        multiMoved = false;
    }
    else if (state == STATE_MULTI_FINGER && fingers.size() == 1)
    {
        state = STATE_SINGLE_FINGER;
        multiMoved = false;
    }
}
} // namespace

krkrwgpu3::EngineResult krkrwgpu3::DispatchEngineEvent(const krkrwgpu3::EngineEvent& event,
                                                     const krkrwgpu3::EngineEventHost& host)
{
    switch (event.type)
    {
        case EventType::DeviceLost:
            ResetTouchState(host);
            if (host.onDeviceLost)
                host.onDeviceLost(host.context);
            break;
        case EventType::DeviceReset:
            ResetTouchState(host);
            if (host.onDeviceReset)
                host.onDeviceReset(host.context);
            break;
        case EventType::Resize:
            if (host.onResize)
                host.onResize(host.context);
            break;
        case EventType::EnterBackground:
            ResetTouchState(host);
            if (host.onEnterBackground)
                host.onEnterBackground(host.context);
            break;
        case EventType::EnterForeground:
            if (host.onEnterForeground)
                host.onEnterForeground(host.context);
            break;
        // 退出
        case EventType::Close:
        {
            tTJSNI_Window* tmpwind = TVPGetActiveWindow();
            if (!tmpwind)
                return EngineResult::Success;
            tmpwind->Close();
            break;
        }
        // 键盘事件
        case EventType::KeyDown:
        {
#ifdef __ANDROID__
            TVPAddLog(ttstr(TJS_N("[diag] SDL key down key=")) + ttstr((tjs_int)event.keycode) +
                      ttstr(TJS_N(" scancode=")) + ttstr((tjs_int)event.scancode) +
                      ttstr(TJS_N(" mod=")) + ttstr((tjs_int)event.mod));
#endif
            if (event.scancode == kEngineKeyF1)
            {
                if (host.openWindowMenu)
                    host.openWindowMenu(host.context);
                break;
            }

            KRKR_Trig_KeyDown(event.scancode);
            break;
        }
        case EventType::KeyUp:
        {
#ifdef __ANDROID__
            TVPAddLog(ttstr(TJS_N("[diag] SDL key up key=")) + ttstr((tjs_int)event.keycode) +
                      ttstr(TJS_N(" scancode=")) + ttstr((tjs_int)event.scancode) +
                      ttstr(TJS_N(" mod=")) + ttstr((tjs_int)event.mod));
#endif
            KRKR_Trig_KeyUp(event.scancode);
            break;
        }
        // 文字输入
        case EventType::TextInput:
        {
            KRKR_Trig_TextInput(event.text);
            break;
        }
        // 触屏事件
        case EventType::PointerDown:
            HandleFingerDown(event, host);
            break;
        case EventType::PointerUp:
            HandleFingerUp(event, host);
            break;
        case EventType::PointerMove:
            HandleFingerMotion(event, host);
            break;
        case EventType::PointerCancel:
            HandleFingerCancel(event, host);
            break;
        default:
            break;
    }
    // A paused SDL renderer can lose its backbuffer when the Android surface
    // is exposed or focus/input changes.  Input must also be able to reveal a
    // script-side visual update that does not touch a Layer texture in the
    // same event turn.  Submit one frame for each SDL event; static idle still
    // remains throttled because no events means no request.
    if (event.type != EventType::Close)
        TVPRequestPresent();
    return EngineResult::Continue;
}
