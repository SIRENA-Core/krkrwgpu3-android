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
static_assert(static_cast<int>(krkrsdl3::EngineResult::Continue) ==
                  static_cast<int>(SDL_APP_CONTINUE) &&
              static_cast<int>(krkrsdl3::EngineResult::Success) ==
                  static_cast<int>(SDL_APP_SUCCESS) &&
              static_cast<int>(krkrsdl3::EngineResult::Failure) ==
                  static_cast<int>(SDL_APP_FAILURE));
#endif

namespace
{
#if !defined(KR_RUST_LOOP)
SDL_AppResult ToSdl(krkrsdl3::EngineResult result)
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
    std::deque<krkrsdl3::EngineEvent> pending;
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
                krkrsdl3::DestroyEngine();
                return krkrsdl3::EngineResult::Success;
            });
        }
    }

    template <typename Callback>
    static krkrsdl3::EngineResult Guard(Callback callback) noexcept
    {
        auto result = krkrsdl3::EngineResult::Failure;
        try
        {
            result = callback();
        }
        catch (const EAbort&)
        {
            result = krkrsdl3::EngineResult::Success;
        }
        catch (const TJS::eTJSSilent&)
        {
            result = krkrsdl3::EngineResult::Success;
        }
        catch (...)
        {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unhandled exception in engine callback");
        }
        return result;
    }

    template <typename Callback>
    krkrsdl3::EngineResult Dispatch(uint32_t phase, Callback callback)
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
        return static_cast<krkrsdl3::EngineResult>(kr_rust_dispatch(
            KR_RUST_ABI_VERSION, phase, &call, pump ? drain : nullptr,
            [](void* ctx) noexcept -> int32_t {
                return static_cast<int32_t>(Guard(*static_cast<Call*>(ctx)->callback));
            }));
#else
        if (pump)
        {
            auto result = Guard([&] { return Drain(); });
            if (result != krkrsdl3::EngineResult::Continue)
                return result;
        }
        return Guard(callback);
#endif
    }

    template <typename Callback>
    krkrsdl3::EngineResult Invoke(uint32_t phase, Callback callback)
    {
        if (stopping.load())
            return failed ? krkrsdl3::EngineResult::Failure : krkrsdl3::EngineResult::Success;
        ++depth;
        const auto result = Dispatch(phase, callback);
        --depth;
        failed |= result == krkrsdl3::EngineResult::Failure;
        if (result != krkrsdl3::EngineResult::Continue)
            krkrsdl3::RequestSessionStop();
        Finish();
        if (failed)
            return krkrsdl3::EngineResult::Failure;
        return stopping.load() ? krkrsdl3::EngineResult::Success : result;
    }

    krkrsdl3::EngineResult Drain()
    {
        for (;;)
        {
            krkrsdl3::EngineEvent next;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (pending.empty())
                    return krkrsdl3::EngineResult::Continue;
                next = std::move(pending.front());
                pending.pop_front();
            }
            if (next.type == krkrsdl3::EventType::Close)
                --queuedQuits;
            const auto result = krkrsdl3::HandleEngineEvent(next);
            if (result != krkrsdl3::EngineResult::Continue || stopping.load())
                return result == krkrsdl3::EngineResult::Failure ? result
                                                               : krkrsdl3::EngineResult::Success;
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
    krkrsdl3::platform::Wake();
}
#endif

template <typename Callback>
krkrsdl3::EngineResult Guard(Callback callback) noexcept
{
    auto result = krkrsdl3::EngineResult::Failure;
    try
    {
        result = callback();
    }
    catch (const EAbort&)
    {
        result = krkrsdl3::EngineResult::Success;
    }
    catch (const TJS::eTJSSilent&)
    {
        result = krkrsdl3::EngineResult::Success;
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
        Guard([&] { return krkrsdl3::StartEngine(argc, const_cast<char**>(argv)); }));
}

extern "C" int32_t SessionHandleEvent(void*, const KrEngineEvent* raw) noexcept
{
    return static_cast<int32_t>(Guard([&] {
        if (!raw || (raw->text_len && !raw->text))
            return krkrsdl3::EngineResult::Failure;
        krkrsdl3::EngineEvent event;
        event.type = static_cast<krkrsdl3::EventType>(raw->type);
        event.timestampNs = raw->timestamp_ns;
        event.deviceId = raw->device_id;
        event.pointerId = raw->pointer_id;
        event.phase = static_cast<krkrsdl3::InputPhase>(raw->phase);
        event.space = static_cast<krkrsdl3::CoordinateSpace>(raw->space);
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
        return krkrsdl3::HandleEngineEvent(event);
    }));
}

extern "C" int32_t SessionTick(void*) noexcept
{
    return static_cast<int32_t>(Guard([] { return krkrsdl3::TickEngine(); }));
}

extern "C" void SessionDestroy(void*) noexcept
{
    Guard([] {
        krkrsdl3::DestroyEngine();
        return krkrsdl3::EngineResult::Success;
    });
}

KrEngineEvent ToRawEvent(const krkrsdl3::EngineEvent& event)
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
krkrsdl3::EngineResult HandleLoopEvent(const krkrsdl3::EngineEvent& event)
{
    if (krkrsdl3::SessionStopping())
        return krkrsdl3::EngineResult::Success;
    try
    {
        return krkrsdl3::HostEvent(event);
    }
    catch (...)
    {
        krkrsdl3::RequestSessionStop();
        return krkrsdl3::EngineResult::Failure;
    }
}
#endif
#endif
} // namespace

#ifndef KR_ENABLE_RUST
void krkrsdl3::RequestSessionStop()
{
    session.stopping.store(true);
    StopMenuWait();
    StopFileWait();
}

bool krkrsdl3::SessionStopping()
{
    return session.stopping.load();
}

bool krkrsdl3::CancelDialogWait()
{
    if (SessionStopping() || session.queuedQuits.load())
        return true;
    return SessionStopping() || session.queuedQuits.load() ||
           krkrsdl3::platform::QuitPending();
}

SDL_AppResult SDL_AppInit(void** state, int argc, char** argv)
{
    if (!state || session.claimed.exchange(true))
        return SDL_APP_FAILURE;
    session.owner = std::this_thread::get_id();
    *state = &session;
    return ToSdl(
        session.Invoke(KR_START, [&] { return krkrsdl3::StartEngine(argc, argv); }));
}

SDL_AppResult SDL_AppEvent(void*, SDL_Event* event)
{
    if (session.stopping.load())
        return SDL_APP_SUCCESS;
    if (event->type == SDL_EVENT_TERMINATING)
    {
        krkrsdl3::RequestSessionStop();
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
                return ToSdl(krkrsdl3::HandleEngineEvent(krkrsdl3::TranslateEvent(*event)));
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
                    krkrsdl3::EngineEvent next = krkrsdl3::TranslateEvent(*event);
                    std::lock_guard<std::mutex> lock(session.mutex);
                    if (session.stopping.load())
                        return SDL_APP_SUCCESS;
                    session.pending.push_back(std::move(next));
                    if (event->type == SDL_EVENT_QUIT)
                        ++session.queuedQuits;
                }
                catch (...)
                {
                    krkrsdl3::RequestSessionStop();
                    return SDL_APP_FAILURE;
                }
                break;
        }
        krkrsdl3::TVPRequestPresent();
        return SDL_APP_CONTINUE;
    }
    try
    {
        krkrsdl3::EngineEvent next = krkrsdl3::TranslateEvent(*event);
        return ToSdl(krkrsdl3::HostEvent(next));
    }
    catch (...)
    {
        krkrsdl3::RequestSessionStop();
        return SDL_APP_FAILURE;
    }
}

SDL_AppResult SDL_AppIterate(void*)
{
    return ToSdl(krkrsdl3::HostTick());
}

void SDL_AppQuit(void* state, SDL_AppResult)
{
    if (state != &session)
        return;
    krkrsdl3::RequestSessionStop();
    {
        std::lock_guard<std::mutex> lock(session.mutex);
        session.pending.clear();
    }
    session.destroyRequested = true;
    session.Finish();
}
#else
void krkrsdl3::RequestSessionStop()
{
    if (g_session)
        kr_session_request_stop(g_session);
#if defined(KR_RUST_LOOP)
    krkrsdl3::platform::Wake();
#endif
    StopMenuWait();
    StopFileWait();
}

bool krkrsdl3::SessionStopping()
{
    return g_session != 0 && kr_session_stopping(g_session) != 0;
}

bool krkrsdl3::CancelDialogWait()
{
    if (SessionStopping() || kr_session_pending_quit(g_session))
        return true;
    return SessionStopping() || kr_session_pending_quit(g_session) ||
           krkrsdl3::platform::QuitPending();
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
    return ToSdl(static_cast<krkrsdl3::EngineResult>(
        kr_session_start(g_session, argc, static_cast<char* const*>(argv))));
}

SDL_AppResult SDL_AppEvent(void*, SDL_Event* event)
{
    if (krkrsdl3::SessionStopping())
        return SDL_APP_SUCCESS;
    if (event->type == SDL_EVENT_TERMINATING)
    {
        krkrsdl3::RequestSessionStop();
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
                return ToSdl(krkrsdl3::HandleEngineEvent(krkrsdl3::TranslateEvent(*event)));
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
                    krkrsdl3::EngineEvent next = krkrsdl3::TranslateEvent(*event);
                    KrEngineEvent raw = ToRawEvent(next);
                    const int32_t posted = kr_session_post(g_session, &raw);
                    if (posted == KR_SESSION_ERR_STOPPING)
                        return SDL_APP_SUCCESS;
                    if (posted != KR_SESSION_OK)
                    {
                        krkrsdl3::RequestSessionStop();
                        return SDL_APP_FAILURE;
                    }
                }
                catch (...)
                {
                    krkrsdl3::RequestSessionStop();
                    return SDL_APP_FAILURE;
                }
                break;
        }
        krkrsdl3::TVPRequestPresent();
        return SDL_APP_CONTINUE;
    }
    try
    {
        krkrsdl3::EngineEvent next = krkrsdl3::TranslateEvent(*event);
        return ToSdl(krkrsdl3::HostEvent(next));
    }
    catch (...)
    {
        krkrsdl3::RequestSessionStop();
        return SDL_APP_FAILURE;
    }
}

SDL_AppResult SDL_AppIterate(void*)
{
    return ToSdl(krkrsdl3::HostTick());
}

void SDL_AppQuit(void* state, SDL_AppResult)
{
    if (state != &g_stateTag)
        return;
    krkrsdl3::RequestSessionStop();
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
    krkrsdl3::EngineResult result = static_cast<krkrsdl3::EngineResult>(
        kr_session_start(g_session, argc, static_cast<char* const*>(argv)));
    uint64_t seen = krkrsdl3::platform::WakeSequence();
    while (result == krkrsdl3::EngineResult::Continue)
    {
        krkrsdl3::EngineEvent event;
        const int polled = krkrsdl3::platform::PollEvent(event);
        if (polled > 0)
        {
            result = HandleLoopEvent(event);
            if (result != krkrsdl3::EngineResult::Continue)
                break;
        }
        else if (polled < 0)
        {
            result = krkrsdl3::EngineResult::Failure;
            break;
        }
        result = krkrsdl3::HostTick();
        if (result != krkrsdl3::EngineResult::Continue)
            break;
        int waitMs = kr_sched_next_wait_ms(g_session);
        if (waitMs < 0)
            waitMs = 0;
        if (waitMs > 16)
            waitMs = 16;
        if (krkrsdl3::SessionStopping())
            waitMs = 0;
        const int waited = krkrsdl3::platform::WaitEvent(event, waitMs, seen);
        seen = krkrsdl3::platform::WakeSequence();
        if (waited > 0)
        {
            result = HandleLoopEvent(event);
            if (result != krkrsdl3::EngineResult::Continue)
                break;
        }
        else if (waited < 0)
        {
            result = krkrsdl3::EngineResult::Failure;
            break;
        }
    }
    const int exitCode = result == krkrsdl3::EngineResult::Failure ? 1 : 0;
    krkrsdl3::RequestSessionStop();
    // Owner-thread teardown; a non-owner quit only requests stop.
    kr_session_quit(id);
    g_session = 0;
    return exitCode;
}
#endif
#endif

krkrsdl3::EngineResult krkrsdl3::HostTick()
{
#ifdef KR_ENABLE_RUST
    if (!g_session)
        return EngineResult::Failure;
    return static_cast<EngineResult>(kr_session_tick(g_session));
#else
    return session.Invoke(KR_TICK, TickEngine);
#endif
}

krkrsdl3::EngineResult krkrsdl3::HostEvent(const EngineEvent& event)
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

uint64_t krkrsdl3::HostSessionId()
{
#ifdef KR_ENABLE_RUST
    return g_session;
#else
    return 0;
#endif
}
