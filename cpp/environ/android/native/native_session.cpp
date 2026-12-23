#include "common/EngineEvent.h"
#include "common/EngineSession.h"
#include "common/PlatformPump.h"
#include "common/SessionWait.h"
#include "RustBridge.h"
#include "PlatformSoftware.h"
#include "native_internal.h"
#include "native_jni.h"
#if defined(KR_ENABLE_WGPU)
#include "wgpu/Output.h"
#endif

#include "common/PlatformServices.h"
#include <atomic>
#include <string>
#include <vector>

#include "tjsCommHead.h"
#include "tjsError.h"
#include "Exception.h"
#include "TVPCompositor.h"

#if !defined(KR_ENABLE_RUST) || !defined(KR_RUST_SCHEDULER)
#error "The native host requires KR_ENABLE_RUST and KR_RUST_SCHEDULER"
#endif

namespace
{
std::atomic<uint64_t> g_session{0};
int g_stateTag = 0;

extern "C" void SessionWake(void*) noexcept
{
    krkrwgpu3::platform::Wake();
}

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
        krkrwgpu3::native::LogError("Unhandled exception in engine callback");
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
} // namespace

namespace krhost
{
void RunNativeEngine(uint64_t generation, std::vector<std::string> args)
{
    ScopedEnv threadEnv;
    if (!IsGenerationActive(generation))
        return;
    if (args.empty())
        args.emplace_back("krkrwgpu3");
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& arg : args)
        argv.push_back(arg.data());
    const int argc = static_cast<int>(argv.size());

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
    {
        krkrwgpu3::native::LogInfo("Native host failed to create Rust session");
        return;
    }
    g_session.store(id);
    if (kr_session_set_waker(id, SessionWake, nullptr) != KR_SESSION_OK)
        krkrwgpu3::native::LogInfo("Native host failed to bind session waker");
    if (!IsGenerationActive(generation))
        kr_session_request_stop(id);
    krkrwgpu3::EngineResult result =
        static_cast<krkrwgpu3::EngineResult>(kr_session_start(id, argc, argv.data()));
    uint64_t seen = krkrwgpu3::platform::WakeSequence();
    while (result == krkrwgpu3::EngineResult::Continue)
    {
        result = krkrwgpu3::HostTick();
        if (result != krkrwgpu3::EngineResult::Continue)
            break;
        int waitMs = kr_sched_next_wait_ms(id);
        if (waitMs < 0)
            waitMs = 0;
        if (waitMs > 16)
            waitMs = 16;
        if (krkrwgpu3::SessionStopping())
            waitMs = 0;
        krkrwgpu3::EngineEvent ignored;
        krkrwgpu3::platform::WaitEvent(ignored, waitMs, seen);
        seen = krkrwgpu3::platform::WakeSequence();
    }
    krkrwgpu3::RequestSessionStop();
    // Owner-thread teardown; a non-owner quit only requests stop.
    kr_session_quit(id);
    g_session.store(0);
}

void PostEngineEvent(const krkrwgpu3::EngineEvent& event)
{
    const uint64_t id = g_session.load();
    if (!id)
        return;
    try
    {
        const KrEngineEvent raw = ToRawEvent(event);
        const int32_t posted = kr_session_post(id, &raw);
        if (posted == KR_SESSION_OK)
        {
            krkrwgpu3::platform::Wake();
            return;
        }
        if (posted == KR_SESSION_ERR_STOPPING || posted == KR_SESSION_ERR_STALE)
            return;
        krkrwgpu3::RequestSessionStop();
    }
    catch (...)
    {
        krkrwgpu3::RequestSessionStop();
    }
}
} // namespace krhost

void krkrwgpu3::RequestSessionStop()
{
    const uint64_t id = g_session.load();
    if (id)
        kr_session_request_stop(id);
    krkrwgpu3::platform::Wake();
#if defined(KR_ENABLE_WGPU)
    krkrwgpu3::wg::WakeStartupWait();
#endif
    krkrwgpu3::software::WakeStartupWait();
    krhost::CancelHostUiRequests();
}

bool krkrwgpu3::SessionStopping()
{
    const uint64_t id = g_session.load();
    return id != 0 && kr_session_stopping(id) != 0;
}

bool krkrwgpu3::CancelDialogWait()
{
    const uint64_t id = g_session.load();
    if (SessionStopping() || (id != 0 && kr_session_pending_quit(id)))
        return true;
    return SessionStopping() || (id != 0 && kr_session_pending_quit(id)) ||
           krkrwgpu3::platform::QuitPending();
}

krkrwgpu3::EngineResult krkrwgpu3::HostTick()
{
    const uint64_t id = g_session.load();
    if (!id)
        return EngineResult::Failure;
    return static_cast<EngineResult>(kr_session_tick(id));
}

krkrwgpu3::EngineResult krkrwgpu3::HostEvent(const EngineEvent& event)
{
    const uint64_t id = g_session.load();
    if (!id)
        return EngineResult::Failure;
    try
    {
        const KrEngineEvent raw = ToRawEvent(event);
        return static_cast<EngineResult>(kr_session_owner_event(id, &raw));
    }
    catch (...)
    {
        RequestSessionStop();
        return EngineResult::Failure;
    }
}

uint64_t krkrwgpu3::HostSessionId()
{
    return g_session.load();
}
