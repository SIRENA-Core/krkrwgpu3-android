#define SDL_MAIN_USE_CALLBACKS
#include "EngineSession.h"
#include "RustBridge.h"
#include "SessionWait.h"
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_log.h>

#include "tjsCommHead.h"
#include "tjsError.h"
#include "Exception.h"
#include "TVPCompositor.h"

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace
{
struct PendingEvent
{
    SDL_Event event;
    std::string text;
};

struct Session
{
    // A single session per process, including failed initialization. SDL may
    // deliver an event while another callback is returning or quitting.
    std::atomic<bool> claimed{false};
    std::atomic<bool> stopping{false};
    std::thread::id owner;
    std::mutex mutex;
    std::deque<PendingEvent> pending;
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
                return SDL_APP_SUCCESS;
            });
        }
    }

    template <typename Callback>
    static SDL_AppResult Guard(Callback callback) noexcept
    {
        auto result = SDL_APP_FAILURE;
        try
        {
            result = callback();
        }
        catch (const EAbort&)
        {
            result = SDL_APP_SUCCESS;
        }
        catch (const TJS::eTJSSilent&)
        {
            result = SDL_APP_SUCCESS;
        }
        catch (...)
        {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unhandled exception in engine callback");
        }
        return result;
    }

    template <typename Callback>
    SDL_AppResult Dispatch(uint32_t phase, Callback callback)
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
            return Guard([&] { return owner->Drain(); });
        };
        return static_cast<SDL_AppResult>(kr_rust_dispatch(
            KR_RUST_ABI_VERSION, phase, &call, pump ? drain : nullptr,
            [](void* ctx) noexcept -> int32_t { return Guard(*static_cast<Call*>(ctx)->callback); }));
#else
        if (pump)
        {
            auto result = Guard([&] { return Drain(); });
            if (result != SDL_APP_CONTINUE)
                return result;
        }
        return Guard(callback);
#endif
    }

    template <typename Callback>
    SDL_AppResult Invoke(uint32_t phase, Callback callback)
    {
        if (stopping.load())
            return failed ? SDL_APP_FAILURE : SDL_APP_SUCCESS;
        ++depth;
        const auto result = Dispatch(phase, callback);
        --depth;
        failed |= result == SDL_APP_FAILURE;
        if (result != SDL_APP_CONTINUE)
            krkrsdl3::RequestSessionStop();
        Finish();
        if (failed)
            return SDL_APP_FAILURE;
        return stopping.load() ? SDL_APP_SUCCESS : result;
    }

    SDL_AppResult Drain()
    {
        for (;;)
        {
            PendingEvent next;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (pending.empty())
                    return SDL_APP_CONTINUE;
                next = std::move(pending.front());
                pending.pop_front();
            }
            if (next.event.type == SDL_EVENT_QUIT)
                --queuedQuits;
            if (next.event.type == SDL_EVENT_TEXT_INPUT)
                next.event.text.text = next.text.c_str();
            const auto result = krkrsdl3::HandleEngineEvent(&next.event);
            if (result != SDL_APP_CONTINUE || stopping.load())
                return result == SDL_APP_FAILURE ? result : SDL_APP_SUCCESS;
        }
    }
};
Session session;
} // namespace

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
    SDL_PumpEvents();
    return SessionStopping() || session.queuedQuits.load() || SDL_HasEvent(SDL_EVENT_QUIT);
}

SDL_AppResult SDL_AppInit(void** state, int argc, char** argv)
{
    if (!state || session.claimed.exchange(true))
        return SDL_APP_FAILURE;
    session.owner = std::this_thread::get_id();
    *state = &session;
    return session.Invoke(KR_START, [&] { return krkrsdl3::StartEngine(argc, argv); });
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
                return krkrsdl3::HandleEngineEvent(event);
            case SDL_EVENT_QUIT:
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
            case SDL_EVENT_TEXT_INPUT:
            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_MOTION:
                try
                {
                    std::lock_guard<std::mutex> lock(session.mutex);
                    if (session.stopping.load())
                        return SDL_APP_SUCCESS;
                    const char* text = event->type == SDL_EVENT_TEXT_INPUT ? event->text.text : "";
                    session.pending.push_back({*event, text ? text : ""});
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
    return session.Invoke(KR_EVENT, [&] { return krkrsdl3::HandleEngineEvent(event); });
}

SDL_AppResult SDL_AppIterate(void*)
{
    return session.Invoke(KR_TICK, krkrsdl3::TickEngine);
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
