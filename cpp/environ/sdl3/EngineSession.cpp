#if !defined(KR_RUST_LOOP)
#define SDL_MAIN_USE_CALLBACKS
#endif
#include "common/EngineEvent.h"
#include "common/EngineSession.h"
#include "common/PlatformPump.h"
#include "common/SessionWait.h"
#include "RustBridge.h"
#include "sdl3_pump.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_main.h>

#include "tjsCommHead.h"
#include "tjsError.h"
#include "Exception.h"
#include "TVPCompositor.h"

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#if defined(KR_RUST_LOOP) && (!defined(KR_ENABLE_RUST) || !defined(KR_RUST_SCHEDULER))
#error "KR_RUST_LOOP requires KR_ENABLE_RUST and KR_RUST_SCHEDULER"
#endif

#if !defined(KR_RUST_LOOP)
static_assert(static_cast<int>(krkrwgpu3::EngineResult::Continue) ==
                  static_cast<int>(SDL_APP_CONTINUE) &&
              static_cast<int>(krkrwgpu3::EngineResult::Success) ==
                  static_cast<int>(SDL_APP_SUCCESS) &&
              static_cast<int>(krkrwgpu3::EngineResult::Failure) ==
                  static_cast<int>(SDL_APP_FAILURE));
#endif

namespace
{
#if !defined(KR_RUST_LOOP)
SDL_AppResult ToSdl(krkrwgpu3::EngineResult result)
{
    return static_cast<SDL_AppResult>(result);
}
#endif

#ifndef KR_ENABLE_RUST
struct Session
{
    // A single session per process, including failed initialization. SDL may
    // deliver an event while another callback is returning or quitting.
    std::atomic<bool> claimed{false};
    std::atomic<bool> stopping{false};
    std::thread::id owner;
    std::mutex mutex;
    std::deque<krkrwgpu3::EngineEvent> pending;
    std::atomic<unsigned> queuedQuits{0};
    unsigned depth = 0;
    bool failed = false;
    bool destroyRequested = false;
    bool destroyed = false;

    void Finish()
    {
        if (destroyRequested && !depth && !destroyed)
        {
            destroyed = true;
            Dispatch(KR_DESTROY, [] {
                krkrwgpu3::DestroyEngine();
                return krkrwgpu3::EngineResult::Success;
            });
        }
    }

    template <typename Callback>
    static krkrwgpu3::EngineResult Guard(Callback callback) noexcept
    {
        auto result = krkrwgpu3::EngineResult::Failure;
        try
        {
            result = callback();
        }
        catch (const EAbort&)
        {
            result = krkrwgpu3::EngineResult::Success;
        }
        catch (const TJS::eTJSSilent&)
        {
            result = krkrwgpu3::EngineResult::Success;
        }
        catch (...)
        {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unhandled exception in engine callback");
        }
        return result;
    }

    template <typename Callback>
    krkrwgpu3::EngineResult Dispatch(uint32_t phase, Callback callback)
    {
        const bool pump = phase == KR_EVENT || phase == KR_TICK;
#ifdef KR_ENABLE_RUST
        static_assert(SDL_APP_CONTINUE == 0 && SDL_APP_SUCCESS == 1 && SDL_APP_FAILURE == 2);
        struct Call
        {
            Session* session;
            Callback* callback;
        } call{this, &callback};
        KrStep drain = [](void* ctx) noexcept -> int32_t {
            auto owner = static_cast<Call*>(ctx)->session;
            return static_cast<int32_t>(Guard([&] { return owner->Drain(); }));
        };
        return static_cast<krkrwgpu3::EngineResult>(kr_rust_dispatch(
            KR_RUST_ABI_VERSION, phase, &call, pump ? drain : nullptr,
            [](void* ctx) noexcept -> int32_t {
                return static_cast<int32_t>(Guard(*static_cast<Call*>(ctx)->callback));
            }));
#else
        if (pump)
        {
            auto result = Guard([&] { return Drain(); });
            if (result != krkrwgpu3::EngineResult::Continue)
                return result;
        }
        return Guard(callback);
#endif
    }

    template <typename Callback>
    krkrwgpu3::EngineResult Invoke(uint32_t phase, Callback callback)
    {
        if (stopping.load())
            return failed ? krkrwgpu3::EngineResult::Failure : krkrwgpu3::EngineResult::Success;
        ++depth;
        const auto result = Dispatch(phase, callback);
        --depth;
        failed |= result == krkrwgpu3::EngineResult::Failure;
        if (result != krkrwgpu3::EngineResult::Continue)
            krkrwgpu3::RequestSessionStop();
        Finish();
        if (failed)
            return krkrwgpu3::EngineResult::Failure;
        return stopping.load() ? krkrwgpu3::EngineResult::Success : result;
    }

    krkrwgpu3::EngineResult Drain()
    {
        for (;;)
        {
            krkrwgpu3::EngineEvent next;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (pending.empty())
                    return krkrwgpu3::EngineResult::Continue;
                next = std::move(pending.front());
                pending.pop_front();
            }
            if (next.type == krkrwgpu3::EventType::Close)
                --queuedQuits;
            const auto result = krkrwgpu3::HandleEngineEvent(next);
            if (result != krkrwgpu3::EngineResult::Continue || stopping.load())
                return result == krkrwgpu3::EngineResult::Failure ? result
                                                               : krkrwgpu3::EngineResult::Success;
        }
    }
};
Session session;
#else
uint64_t g_session = 0;
int g_stateTag = 0;

#if defined(KR_RUST_LOOP)
extern "C" void SessionWake(void*) noexcept
{
    krkrwgpu3::platform::Wake();
}
#endif

template <typename Callback>
krkrwgpu3::EngineResult Guard(Callback callback) noexcept
{
    auto result = krkrwgpu3::EngineResult::Failure;
    try
    {
        result = callback();
    }
    catch (const EAbort&)
    {
        result = krkrwgpu3::EngineResult::Success;
    }
    catch (const TJS::eTJSSilent&)
    {
        result = krkrwgpu3::EngineResult::Success;
    }
    catch (...)
    {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unhandled exception in engine callback");
    }
    return result;
}

extern "C" int32_t SessionStartEngine(void*, int argc, char* const* argv) noexcept
{
    return static_cast<int32_t>(
        Guard([&] { return krkrwgpu3::StartEngine(argc, const_cast<char**>(argv)); }));
}

extern "C" int32_t SessionHandleEvent(void*, const KrEngineEvent* raw) noexcept
{
    return static_cast<int32_t>(Guard([&] {
        if (!raw || (raw->text_len && !raw->text))
            return krkrwgpu3::EngineResult::Failure;
        krkrwgpu3::EngineEvent event;
        event.type = static_cast<krkrwgpu3::EventType>(raw->type);
        event.timestampNs = raw->timestamp_ns;
        event.deviceId = raw->device_id;
        event.pointerId = raw->pointer_id;
        event.phase = static_cast<krkrwgpu3::InputPhase>(raw->phase);
        event.space = static_cast<krkrwgpu3::CoordinateSpace>(raw->space);
        event.x = raw->x;
        event.y = raw->y;
        event.logicalW = raw->logical_w;
        event.logicalH = raw->logical_h;
        event.pixelsW = raw->pixels_w;
        event.pixelsH = raw->pixels_h;
        event.keycode = raw->keycode;
        event.scancode = raw->scancode;
        event.mod = raw->mod;
        if (raw->text && raw->text_len)
            event.text.assign(raw->text, raw->text_len);
        return krkrwgpu3::HandleEngineEvent(event);
    }));
}

extern "C" int32_t SessionTick(void*) noexcept
{
    return static_cast<int32_t>(Guard([] { return krkrwgpu3::TickEngine(); }));
}

extern "C" void SessionDestroy(void*) noexcept
{
    Guard([] {
        krkrwgpu3::DestroyEngine();
        return krkrwgpu3::EngineResult::Success;
    });
}

KrEngineEvent ToRawEvent(const krkrwgpu3::EngineEvent& event)
{
    KrEngineEvent raw{};
    raw.size = static_cast<uint32_t>(sizeof(KrEngineEvent));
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
    raw.reserved = 0;
    return raw;
}

#if defined(KR_RUST_LOOP)
krkrwgpu3::EngineResult HandleLoopEvent(const krkrwgpu3::EngineEvent& event)
{
    if (krkrwgpu3::SessionStopping())
        return krkrwgpu3::EngineResult::Success;
    try
    {
        return krkrwgpu3::HostEvent(event);
    }
    catch (...)
    {
        krkrwgpu3::RequestSessionStop();
        return krkrwgpu3::EngineResult::Failure;
    }
}
#endif
#endif
} // namespace

#ifndef KR_ENABLE_RUST
void krkrwgpu3::RequestSessionStop()
{
    session.stopping.store(true);
    StopMenuWait();
    StopFileWait();
}

bool krkrwgpu3::SessionStopping()
{
    return session.stopping.load();
}

bool krkrwgpu3::CancelDialogWait()
{
    if (SessionStopping() || session.queuedQuits.load())
        return true;
    return SessionStopping() || session.queuedQuits.load() ||
           krkrwgpu3::platform::QuitPending();
}

SDL_AppResult SDL_AppInit(void** state, int argc, char** argv)
{
    if (!state || session.claimed.exchange(true))
        return SDL_APP_FAILURE;
    session.owner = std::this_thread::get_id();
    *state = &session;
    return ToSdl(
        session.Invoke(KR_START, [&] { return krkrwgpu3::StartEngine(argc, argv); }));
}

SDL_AppResult SDL_AppEvent(void*, SDL_Event* event)
{
    if (session.stopping.load())
        return SDL_APP_SUCCESS;
    if (event->type == SDL_EVENT_TERMINATING)
    {
        krkrwgpu3::RequestSessionStop();
        return SDL_APP_SUCCESS;
    }
    if (session.owner != std::this_thread::get_id())
    {
        switch (event->type)
        {
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WILL_ENTER_BACKGROUND:
            case SDL_EVENT_DID_ENTER_FOREGROUND:
            case SDL_EVENT_RENDER_DEVICE_LOST:
            case SDL_EVENT_RENDER_DEVICE_RESET:
                return ToSdl(krkrwgpu3::HandleEngineEvent(krkrwgpu3::TranslateEvent(*event)));
            case SDL_EVENT_QUIT:
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
            case SDL_EVENT_TEXT_INPUT:
            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_MOTION:
            case SDL_EVENT_FINGER_CANCELED:
                try
                {
                    krkrwgpu3::EngineEvent next = krkrwgpu3::TranslateEvent(*event);
                    std::lock_guard<std::mutex> lock(session.mutex);
                    if (session.stopping.load())
                        return SDL_APP_SUCCESS;
                    session.pending.push_back(std::move(next));
                    if (event->type == SDL_EVENT_QUIT)
                        ++session.queuedQuits;
                }
                catch (...)
                {
                    krkrwgpu3::RequestSessionStop();
                    return SDL_APP_FAILURE;
                }
                break;
        }
        krkrwgpu3::TVPRequestPresent();
        return SDL_APP_CONTINUE;
    }
    try
    {
        krkrwgpu3::EngineEvent next = krkrwgpu3::TranslateEvent(*event);
        return ToSdl(krkrwgpu3::HostEvent(next));
    }
    catch (...)
    {
        krkrwgpu3::RequestSessionStop();
        return SDL_APP_FAILURE;
    }
}

SDL_AppResult SDL_AppIterate(void*)
{
    return ToSdl(krkrwgpu3::HostTick());
}

void SDL_AppQuit(void* state, SDL_AppResult)
{
    if (state != &session)
        return;
    krkrwgpu3::RequestSessionStop();
    {
        std::lock_guard<std::mutex> lock(session.mutex);
        session.pending.clear();
    }
    session.destroyRequested = true;
    session.Finish();
}
#else
void krkrwgpu3::RequestSessionStop()
{
    if (g_session)
        kr_session_request_stop(g_session);
#if defined(KR_RUST_LOOP)
    krkrwgpu3::platform::Wake();
#endif
    StopMenuWait();
    StopFileWait();
}

bool krkrwgpu3::SessionStopping()
{
    return g_session != 0 && kr_session_stopping(g_session) != 0;
}

bool krkrwgpu3::CancelDialogWait()
{
    if (SessionStopping() || kr_session_pending_quit(g_session))
        return true;
    return SessionStopping() || kr_session_pending_quit(g_session) ||
           krkrwgpu3::platform::QuitPending();
}

#if !defined(KR_RUST_LOOP)
SDL_AppResult SDL_AppInit(void** state, int argc, char** argv)
{
    if (!state)
        return SDL_APP_FAILURE;
    KrSessionCallbacks callbacks{};
    callbacks.size = static_cast<uint32_t>(sizeof(KrSessionCallbacks));
    callbacks.version = KR_SESSION_ABI_VERSION;
    callbacks.context = &g_stateTag;
    callbacks.start_engine = SessionStartEngine;
    callbacks.handle_event = SessionHandleEvent;
    callbacks.tick = SessionTick;
    callbacks.destroy = SessionDestroy;
    const uint64_t id = kr_session_create(KR_SESSION_ABI_VERSION, &callbacks);
    if (!id)
        return SDL_APP_FAILURE;
    g_session = id;
    *state = &g_stateTag;
    return ToSdl(static_cast<krkrwgpu3::EngineResult>(
        kr_session_start(g_session, argc, static_cast<char* const*>(argv))));
}

SDL_AppResult SDL_AppEvent(void*, SDL_Event* event)
{
    if (krkrwgpu3::SessionStopping())
        return SDL_APP_SUCCESS;
    if (event->type == SDL_EVENT_TERMINATING)
    {
        krkrwgpu3::RequestSessionStop();
        return SDL_APP_SUCCESS;
    }
    if (!kr_session_is_owner(g_session))
    {
        switch (event->type)
        {
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WILL_ENTER_BACKGROUND:
            case SDL_EVENT_DID_ENTER_FOREGROUND:
            case SDL_EVENT_RENDER_DEVICE_LOST:
            case SDL_EVENT_RENDER_DEVICE_RESET:
                return ToSdl(krkrwgpu3::HandleEngineEvent(krkrwgpu3::TranslateEvent(*event)));
            case SDL_EVENT_QUIT:
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
            case SDL_EVENT_TEXT_INPUT:
            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_MOTION:
            case SDL_EVENT_FINGER_CANCELED:
                try
                {
                    krkrwgpu3::EngineEvent next = krkrwgpu3::TranslateEvent(*event);
                    KrEngineEvent raw = ToRawEvent(next);
                    const int32_t posted = kr_session_post(g_session, &raw);
                    if (posted == KR_SESSION_ERR_STOPPING)
                        return SDL_APP_SUCCESS;
                    if (posted != KR_SESSION_OK)
                    {
                        krkrwgpu3::RequestSessionStop();
                        return SDL_APP_FAILURE;
                    }
                }
                catch (...)
                {
                    krkrwgpu3::RequestSessionStop();
                    return SDL_APP_FAILURE;
                }
                break;
        }
        krkrwgpu3::TVPRequestPresent();
        return SDL_APP_CONTINUE;
    }
    try
    {
        krkrwgpu3::EngineEvent next = krkrwgpu3::TranslateEvent(*event);
        return ToSdl(krkrwgpu3::HostEvent(next));
    }
    catch (...)
    {
        krkrwgpu3::RequestSessionStop();
        return SDL_APP_FAILURE;
    }
}

SDL_AppResult SDL_AppIterate(void*)
{
    return ToSdl(krkrwgpu3::HostTick());
}

void SDL_AppQuit(void* state, SDL_AppResult)
{
    if (state != &g_stateTag)
        return;
    krkrwgpu3::RequestSessionStop();
    // Owner-thread teardown; a non-owner quit only requests stop.
    kr_session_quit(g_session);
}
#else
// Active Rust-driven loop. Mutually exclusive with the SDL_App* callback
// variant: no callback symbols are defined in this translation unit.
int main(int argc, char** argv)
{
    SDL_SetMainReady();
    KrSessionCallbacks callbacks{};
    callbacks.size = static_cast<uint32_t>(sizeof(KrSessionCallbacks));
    callbacks.version = KR_SESSION_ABI_VERSION;
    callbacks.context = &g_stateTag;
    callbacks.start_engine = SessionStartEngine;
    callbacks.handle_event = SessionHandleEvent;
    callbacks.tick = SessionTick;
    callbacks.destroy = SessionDestroy;
    const uint64_t id = kr_session_create(KR_SESSION_ABI_VERSION, &callbacks);
    if (!id)
        return 1;
    g_session = id;
    if (kr_session_set_waker(id, SessionWake, nullptr) != KR_SESSION_OK)
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Failed to bind session waker");
    krkrwgpu3::EngineResult result = static_cast<krkrwgpu3::EngineResult>(
        kr_session_start(g_session, argc, static_cast<char* const*>(argv)));
    uint64_t seen = krkrwgpu3::platform::WakeSequence();
    while (result == krkrwgpu3::EngineResult::Continue)
    {
        krkrwgpu3::EngineEvent event;
        const int polled = krkrwgpu3::platform::PollEvent(event);
        if (polled > 0)
        {
            result = HandleLoopEvent(event);
            if (result != krkrwgpu3::EngineResult::Continue)
                break;
        }
        else if (polled < 0)
        {
            result = krkrwgpu3::EngineResult::Failure;
            break;
        }
        result = krkrwgpu3::HostTick();
        if (result != krkrwgpu3::EngineResult::Continue)
            break;
        int waitMs = kr_sched_next_wait_ms(g_session);
        if (waitMs < 0)
            waitMs = 0;
        if (waitMs > 16)
            waitMs = 16;
        if (krkrwgpu3::SessionStopping())
            waitMs = 0;
        const int waited = krkrwgpu3::platform::WaitEvent(event, waitMs, seen);
        seen = krkrwgpu3::platform::WakeSequence();
        if (waited > 0)
        {
            result = HandleLoopEvent(event);
            if (result != krkrwgpu3::EngineResult::Continue)
                break;
        }
        else if (waited < 0)
        {
            result = krkrwgpu3::EngineResult::Failure;
            break;
        }
    }
    const int exitCode = result == krkrwgpu3::EngineResult::Failure ? 1 : 0;
    krkrwgpu3::RequestSessionStop();
    // Owner-thread teardown; a non-owner quit only requests stop.
    kr_session_quit(id);
    g_session = 0;
    return exitCode;
}
#endif
#endif

krkrwgpu3::EngineResult krkrwgpu3::HostTick()
{
#ifdef KR_ENABLE_RUST
    if (!g_session)
        return EngineResult::Failure;
    return static_cast<EngineResult>(kr_session_tick(g_session));
#else
    return session.Invoke(KR_TICK, TickEngine);
#endif
}

krkrwgpu3::EngineResult krkrwgpu3::HostEvent(const EngineEvent& event)
{
#ifdef KR_ENABLE_RUST
    if (!g_session)
        return EngineResult::Failure;
    try
    {
        KrEngineEvent raw = ToRawEvent(event);
        return static_cast<EngineResult>(kr_session_owner_event(g_session, &raw));
    }
    catch (...)
    {
        RequestSessionStop();
        return EngineResult::Failure;
    }
#else
    return session.Invoke(KR_EVENT, [&] { return HandleEngineEvent(event); });
#endif
}

uint64_t krkrwgpu3::HostSessionId()
{
#ifdef KR_ENABLE_RUST
    return g_session;
#else
    return 0;
#endif
}
