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

void SendMouseEvent(const krkrwgpu3::EngineEventHost& host, tTVPMouseButton button, bool down,
                    float pX, float pY)
{
    int pixelX = 0, pixelY = 0;
    if (!host.mapPointer || !host.mapPointer(host.context, pX, pY, pixelX, pixelY))
        return;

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
}

void SendMouseMotion(const krkrwgpu3::EngineEventHost& host, float pX, float pY)
{
    int pixelX = 0, pixelY = 0;
    if (!host.mapPointer || !host.mapPointer(host.context, pX, pY, pixelX, pixelY))
        return;
    krkrwgpu3::KRKR_Trig_MouseMove(pixelX, pixelY);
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

    fingers[e.pointerId] = f;

    if (fingers.size() == 1)
    {
        // 单击->左键
        state = STATE_SINGLE_FINGER;
    }
    else if (fingers.size() == 2)
    {
        // 双击->右键
        state = STATE_MULTI_FINGER;
    }
    else
    {
        // 三击->菜单
        state = STATE_MENU;
        int windowWidth = 0, windowHeight = 0;
        if (host.windowLogicalSize)
            host.windowLogicalSize(host.context, windowWidth, windowHeight);
        int pixelX = static_cast<int>(f.x * windowWidth);
        int pixelY = static_cast<int>(f.y * windowHeight);
        TVPInvokeMenu(pixelX, pixelY);
        fingers.clear();
        state = STATE_IDLE;
    }
}

void HandleFingerUp(const krkrwgpu3::EngineEvent& e, const krkrwgpu3::EngineEventHost& host)
{
    auto it = fingers.find(e.pointerId);
    if (it == fingers.end())
        return;

    const Finger f = it->second;
    fingers.erase(it);

    if (fingers.empty())
    {
        if (state == STATE_SINGLE_FINGER)
        {
            if (!f.moved)
                SendMouseEvent(host, mbLeft, true, f.x, f.y);
            SendMouseEvent(host, mbLeft, false, f.x, f.y);
        }
        else if (state == STATE_MULTI_FINGER)
        {
            if (!f.moved)
                SendMouseEvent(host, mbRight, true, f.x, f.y);
            SendMouseEvent(host, mbRight, false, f.x, f.y);
        }
        state = STATE_IDLE;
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

    if (moveDist > 0.0001f)
    { // 移动阈值
        f.moved = true;
        f.x = e.x;
        f.y = e.y;

        if (state == STATE_SINGLE_FINGER)
        {
            // 单指移动，发送鼠标移动
            SendMouseMotion(host, f.x, f.y);
        }
    }
}

void HandleFingerCancel(const krkrwgpu3::EngineEvent& e)
{
    auto it = fingers.find(e.pointerId);
    if (it == fingers.end())
        return;

    fingers.erase(it);
    if (fingers.empty())
        state = STATE_IDLE;
}
} // namespace

krkrwgpu3::EngineResult krkrwgpu3::DispatchEngineEvent(const krkrwgpu3::EngineEvent& event,
                                                     const krkrwgpu3::EngineEventHost& host)
{
    switch (event.type)
    {
        case EventType::DeviceLost:
            if (host.onDeviceLost)
                host.onDeviceLost(host.context);
            break;
        case EventType::DeviceReset:
            if (host.onDeviceReset)
                host.onDeviceReset(host.context);
            break;
        case EventType::Resize:
            if (host.onResize)
                host.onResize(host.context);
            break;
        case EventType::EnterBackground:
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
            HandleFingerCancel(event);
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
