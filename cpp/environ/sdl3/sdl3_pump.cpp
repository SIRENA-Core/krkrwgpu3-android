#include "sdl3_pump.h"

#include "common/EngineSession.h"
#include "common/PlatformPump.h"

#include <SDL3/SDL_init.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace krkrwgpu3
{
EngineEvent TranslateEvent(const SDL_Event& event)
{
    EngineEvent out;
    switch (event.type)
    {
        case SDL_EVENT_QUIT:
            out.type = EventType::Close;
            out.timestampNs = event.quit.timestamp;
            break;
        case SDL_EVENT_KEY_DOWN:
            out.type = EventType::KeyDown;
            out.timestampNs = event.key.timestamp;
            out.keycode = static_cast<int>(event.key.key);
            out.scancode = static_cast<int>(event.key.scancode);
            out.mod = static_cast<int>(event.key.mod);
            break;
        case SDL_EVENT_KEY_UP:
            out.type = EventType::KeyUp;
            out.timestampNs = event.key.timestamp;
            out.keycode = static_cast<int>(event.key.key);
            out.scancode = static_cast<int>(event.key.scancode);
            out.mod = static_cast<int>(event.key.mod);
            break;
        case SDL_EVENT_TEXT_INPUT:
            out.type = EventType::TextInput;
            out.timestampNs = event.text.timestamp;
            out.text = event.text.text ? event.text.text : "";
            break;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_CANCELED:
            if (event.type == SDL_EVENT_FINGER_DOWN)
            {
                out.type = EventType::PointerDown;
                out.phase = InputPhase::Down;
            }
            else if (event.type == SDL_EVENT_FINGER_UP)
            {
                out.type = EventType::PointerUp;
                out.phase = InputPhase::Up;
            }
            else if (event.type == SDL_EVENT_FINGER_MOTION)
            {
                out.type = EventType::PointerMove;
                out.phase = InputPhase::Move;
            }
            else
            {
                out.type = EventType::PointerCancel;
                out.phase = InputPhase::Cancel;
            }
            out.timestampNs = event.tfinger.timestamp;
            out.deviceId = static_cast<uint32_t>(event.tfinger.touchID);
            out.pointerId = static_cast<uint32_t>(event.tfinger.fingerID);
            out.space = CoordinateSpace::Normalized;
            out.x = event.tfinger.x;
            out.y = event.tfinger.y;
            break;
        case SDL_EVENT_WINDOW_RESIZED:
            out.type = EventType::Resize;
            out.timestampNs = event.window.timestamp;
            out.logicalW = event.window.data1;
            out.logicalH = event.window.data2;
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            out.type = EventType::Resize;
            out.timestampNs = event.window.timestamp;
            out.pixelsW = event.window.data1;
            out.pixelsH = event.window.data2;
            break;
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
            out.type = EventType::EnterBackground;
            out.timestampNs = event.window.timestamp;
            break;
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            out.type = EventType::EnterForeground;
            out.timestampNs = event.window.timestamp;
            break;
        case SDL_EVENT_RENDER_DEVICE_LOST:
            out.type = EventType::DeviceLost;
            out.timestampNs = event.render.timestamp;
            break;
        case SDL_EVENT_RENDER_DEVICE_RESET:
            out.type = EventType::DeviceReset;
            out.timestampNs = event.render.timestamp;
            break;
        default:
            out.type = EventType::Other;
            break;
    }
    return out;
}

namespace
{
std::atomic<bool> pumpReady{false};
std::mutex waitMutex;
std::condition_variable waitChanged;
uint64_t wakeGeneration = 0;

bool ConsumeInternalEvent(const SDL_Event& event)
{
    if (event.type == SDL_EVENT_TERMINATING)
    {
        krkrwgpu3::RequestSessionStop();
        return true;
    }
    return false;
}

int TranslateOrFail(const SDL_Event& event, EngineEvent& out)
{
    try
    {
        out = krkrwgpu3::TranslateEvent(event);
        return 1;
    }
    catch (...)
    {
        krkrwgpu3::RequestSessionStop();
        return -1;
    }
}

} // namespace

namespace platform
{
void InitializePump()
{
    {
        std::lock_guard<std::mutex> lock(waitMutex);
        ++wakeGeneration;
    }
    pumpReady.store(true, std::memory_order_release);
    waitChanged.notify_all();
}

void ShutdownPump()
{
    pumpReady.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(waitMutex);
        ++wakeGeneration;
    }
    waitChanged.notify_all();
}

int PollEvent(EngineEvent& event)
{
    SDL_Event raw;
    while (SDL_PollEvent(&raw))
    {
        if (ConsumeInternalEvent(raw))
            return 0;
        return TranslateOrFail(raw, event);
    }
    return 0;
}

int WaitEvent(EngineEvent& event, int timeoutMs, uint64_t seenSequence)
{
    const int polled = PollEvent(event);
    if (polled != 0)
        return polled;
    if (timeoutMs <= 0)
        return 0;
    // SDL3 Android's SDL_WaitEventTimeout(1 ms) busy-polls a full core; wait on
    // an internal wake condition with a bounded timeout instead. Platform
    // events are polled by the caller at least every clamped timeout (16 ms max,
    // 1 ms in static scenes), and Wake() interrupts the wait immediately. Check
    // the sequence first so a wake that arrived before this wait is not lost.
    const auto bounded = std::chrono::milliseconds(timeoutMs > 16 ? 16 : timeoutMs);
    std::unique_lock<std::mutex> lock(waitMutex);
    if (wakeGeneration != seenSequence)
        return 0;
    waitChanged.wait_for(lock, bounded,
                         [seenSequence] { return wakeGeneration != seenSequence; });
    return 0;
}

uint64_t WakeSequence()
{
    std::lock_guard<std::mutex> lock(waitMutex);
    return wakeGeneration;
}

void Wake()
{
    {
        std::lock_guard<std::mutex> lock(waitMutex);
        ++wakeGeneration;
    }
    waitChanged.notify_all();
}

bool QuitPending()
{
    SDL_PumpEvents();
    return SDL_HasEvent(SDL_EVENT_QUIT);
}

uint64_t NowNs()
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    return ns > 0 ? static_cast<uint64_t>(ns) : 0;
}
} // namespace platform
} // namespace krkrwgpu3
