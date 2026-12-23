// macOS host entry: native AppKit window/input/audio + Rust session/scheduler +
// wgpu Metal presenter (shared with Android).
#include "macos_internal.h"
#include "macos_output.h"

#include "common/EngineEvent.h"
#include "common/EngineSession.h"
#include "RustBridge.h"

#include "tjsCommHead.h"
#include "tjsError.h"
#include "Exception.h"

#include <cstdio>
#include <cstring>
#include <exception>

namespace
{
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
        std::fprintf(stderr, "Unhandled exception in engine callback\n");
    }
    return result;
}

int32_t SessionStartEngine(void*, int argc, char* const* argv) noexcept
{
    return static_cast<int32_t>(Guard([&] {
        return krkrwgpu3::StartEngine(argc, const_cast<char**>(argv));
    }));
}

int32_t SessionHandleEvent(void*, const KrEngineEvent* raw) noexcept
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

int32_t SessionTick(void*) noexcept
{
    return static_cast<int32_t>(Guard([] { return krkrwgpu3::TickEngine(); }));
}

void SessionDestroy(void*) noexcept
{
    Guard([] {
        krkrwgpu3::DestroyEngine();
        return krkrwgpu3::EngineResult::Success;
    });
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <game-dir-or-xp3> [options...]\n", argv[0]);
        return 2;
    }
    if (!krkrwgpu3::mac::InitHost())
        return 1;
    static int contextTag = 0;
    KrSessionCallbacks callbacks{};
    callbacks.size = static_cast<uint32_t>(sizeof(callbacks));
    callbacks.version = KR_SESSION_ABI_VERSION;
    callbacks.context = &contextTag;
    callbacks.start_engine = SessionStartEngine;
    callbacks.handle_event = SessionHandleEvent;
    callbacks.tick = SessionTick;
    callbacks.destroy = SessionDestroy;
    const uint64_t session = kr_session_create(KR_SESSION_ABI_VERSION, &callbacks);
    if (!session)
    {
        std::fprintf(stderr, "failed to create Rust session\n");
        krkrwgpu3::mac::ShutdownHost();
        return 1;
    }
    krkrwgpu3::mac::SetSession(session);
    krkrwgpu3::mac::SetHostSession(session);
    int32_t result = kr_session_start(session, argc, argv);
    while (result == 0)
    {
        krkrwgpu3::mac::PumpEvents();
        if (kr_session_stopping(session))
            break;
        result = kr_session_tick(session);
        if (result != 0)
            break;
        int waitMs = kr_sched_next_wait_ms(session);
        if (waitMs < 0)
            waitMs = 0;
        if (waitMs > 16)
            waitMs = 16;
        krkrwgpu3::mac::WaitEvent(waitMs);
    }
    kr_session_request_stop(session);
    // Owner-thread teardown; a non-owner quit only requests stop.
    kr_session_quit(session);
    krkrwgpu3::mac::SetSession(0);
    krkrwgpu3::mac::SetHostSession(0);
    krkrwgpu3::mac::ShutdownHost();
    return result == 2 ? 1 : 0;
}
