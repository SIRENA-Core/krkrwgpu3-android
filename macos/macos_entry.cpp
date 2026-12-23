#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformThread.h"
#include "PlatformView.h"
#include "common/EngineEvent.h"
#include "common/EngineInput.h"
#include "common/EngineSession.h"
#include "common/OutputSnapshot.h"
#include "common/PlatformPump.h"
#include "RustBridge.h"
#include "SceneTrace.h"
#if defined(KR_ENABLE_WGPU)
#include "wgpu/Output.h"
#endif
#include "TVPApplication.h"
#include "RenderManager.h"
#include "WindowIntf.h"
#include "MainWindowLayer.h"
#include "eventCallbackFun.h"
#include "TVPSettings.h"
#include "TVPCompositor.h"
#include "TVPDebug.h"
#include "macos_internal.h"

#include "common/PlatformServices.h"

#include <atomic>
#include <cstring>
#include <string>
#include <vector>

#include "tvpinputdefs.h"

#if !defined(KR_ENABLE_RUST) || !defined(KR_RUST_SCHEDULER)
#error "The native host requires KR_ENABLE_RUST and KR_RUST_SCHEDULER"
#endif

extern "C" {
static uint32_t RustProbeIncrement(uint32_t value) noexcept
{
    return value + 1;
}
}

namespace
{
std::atomic<bool> inBackground{false};
bool outputFailed = false;
bool applicationEntered = false;
bool videoReady = false;
bool presenting = false;
std::atomic<uint64_t> outputGeneration{1};
krkrwgpu3::OutputSnapshot displayed;
std::string windowTitle = "TVP Engine";
bool windowFullscreen = true;
int storedWidth = 1280;
int storedHeight = 720;
} // namespace

namespace krkrwgpu3
{
namespace platform
{
bool QuerySize(OutputSize& size)
{
    int w = 0, h = 0;
    TVPGetWindowSize(&w, &h);
    size.logicalW = w;
    size.logicalH = h;
    size.pixelsW = w;
    size.pixelsH = h;
    return w > 0 && h > 0;
}
} // namespace platform
} // namespace krkrwgpu3

namespace
{
const char* SchedReasonName(uint32_t reason)
{
    switch (reason)
    {
        case KR_SCHED_REASON_NONE:
            return "None";
        case KR_SCHED_REASON_OUTPUT_FAILED:
            return "OutputFailed";
        case KR_SCHED_REASON_TERMINATE:
            return "Terminate";
        case KR_SCHED_REASON_PRESENTING:
            return "Presenting";
        case KR_SCHED_REASON_BACKGROUND:
            return "Background";
        case KR_SCHED_REASON_RETRY_WAIT:
            return "RetryWait";
        case KR_SCHED_REASON_GL_CONTEXT_LOST:
            return "GlContextLost";
        case KR_SCHED_REASON_SIZE_INVALID:
            return "SizeInvalid";
        case KR_SCHED_REASON_ADVANCE:
            return "Advance";
        case KR_SCHED_REASON_KEEP_ALIVE_SKIP:
            return "KeepAliveSkip";
        case KR_SCHED_REASON_REQUESTED_PRESENT:
            return "RequestedPresent";
        case KR_SCHED_REASON_KEEP_ALIVE_PRESENT:
            return "KeepAlivePresent";
        case KR_SCHED_REASON_FIRST_PRESENT:
            return "FirstPresent";
        case KR_SCHED_REASON_NO_WINDOW:
            return "NoWindow";
        case KR_SCHED_REASON_FATAL:
            return "Fatal";
        case KR_SCHED_REASON_OCCLUDED:
            return "Occluded";
        default:
            return "Unknown";
    }
}

uint64_t SchedId()
{
    return krkrwgpu3::HostSessionId();
}

uint64_t SchedNow()
{
    return krkrwgpu3::platform::NowNs();
}

// The native engine loop waits between ticks with platform::WaitEvent() using
// kr_sched_next_wait_ms(); delays recorded by the scheduler are not slept here.
void SchedWait(uint32_t)
{
}

bool SchedPresent(const KrSchedPresentIn& input, KrSchedPresentOut& output)
{
    const uint64_t session = SchedId();
    if (!session)
        return false;
    output = {};
    output.size = static_cast<uint32_t>(sizeof(output));
    return kr_sched_present(session, &input, &output) == KR_SCHED_OK;
}

bool SchedEnter(const KrSchedEnter& input, KrSchedPlan& plan)
{
    const uint64_t session = SchedId();
    if (!session)
        return false;
    plan = {};
    plan.size = static_cast<uint32_t>(sizeof(plan));
    return kr_sched_enter(session, &input, &plan) == KR_SCHED_OK;
}

void SchedReportOccluded(uint64_t generation)
{
    const uint64_t session = SchedId();
    if (session)
        kr_sched_report_occluded(session, SchedNow(), generation);
}

uint32_t SchedReportPresented(uint64_t generation)
{
    const uint64_t session = SchedId();
    if (!session)
        return 0;
    const int32_t recovered = kr_sched_report_presented(session, SchedNow(), generation);
    return recovered > 0 ? static_cast<uint32_t>(recovered) : 0;
}

uint64_t SchedFailedPresents()
{
    const uint64_t session = SchedId();
    if (!session)
        return 0;
    KrSchedStats stats{};
    stats.size = static_cast<uint32_t>(sizeof(stats));
    if (kr_sched_get_stats(session, &stats) != KR_SCHED_OK)
        return 0;
    return stats.failed_presents;
}

void SchedNoteAdvance(uint64_t durationNs)
{
    if (const uint64_t session = SchedId())
        kr_sched_note_advance(session, durationNs);
}

void SchedNoteGeneration(uint64_t generation)
{
    if (const uint64_t session = SchedId())
        kr_sched_note_generation(session, generation, SchedNow());
}

void SchedReportNoWindow()
{
    if (const uint64_t session = SchedId())
        kr_sched_report_no_window(session, SchedNow());
}

struct SchedSummaryScope
{
    ~SchedSummaryScope()
    {
        const uint64_t session = SchedId();
        if (!session)
            return;
        const uint64_t now = SchedNow();
        static uint64_t windowStart = 0;
        if (!windowStart)
            windowStart = now;
        if (now < windowStart || now - windowStart < 1000000000ull)
            return;
        windowStart = now;
        KrSchedStats stats{};
        stats.size = static_cast<uint32_t>(sizeof(stats));
        if (kr_sched_get_stats(session, &stats) != KR_SCHED_OK)
            return;
        krkrwgpu3::native::LogInfo("KRSched rounds=%llu presents=%llu retries=%llu advance_us=%llu "
                "queue_us=%llu reason=%s wait_ms=%u next_deadline_ms=%llu",
                static_cast<unsigned long long>(stats.rounds),
                static_cast<unsigned long long>(stats.presents),
                static_cast<unsigned long long>(stats.retry_attempts),
                static_cast<unsigned long long>(stats.advance_max_ns / 1000ull),
                static_cast<unsigned long long>(stats.queue_delay_max_ns / 1000ull),
                SchedReasonName(stats.last_reason), stats.pending_wait_ms,
                static_cast<unsigned long long>(stats.next_deadline_ns / 1000000ull));
    }
};

krkrwgpu3::EngineResult FailOutput(const char* stage)
{
    if (!outputFailed)
    {
        outputFailed = true;
        if (const uint64_t session = SchedId())
            kr_sched_report_fatal(session, SchedNow());
        krkrwgpu3::native::LogError("Render output unavailable: %s", stage);
        TVPShowSimpleMessageBox(TJS_N("Display output failed. Close the game and try again."),
                                TVPGetPackageVersionString());
    }
    return krkrwgpu3::EngineResult::Failure;
}

// Retry the same scene twice promptly, then allow time for Surface replacement.
// Count failed submissions, not time spent paused or waiting for a drawable.
krkrwgpu3::EngineResult RetryPresent(const char* operation)
{
    const uint64_t session = SchedId();
    KrSchedRetryOut out{};
    out.size = static_cast<uint32_t>(sizeof(out));
    if (!session || kr_sched_report_retry(session, SchedNow(), &out) != KR_SCHED_OK)
        return FailOutput(operation);
    if (out.first_warning)
        krkrwgpu3::native::LogWarn("Render present failed: %s", operation);
    if (out.fail)
        return FailOutput(operation);
    krkrwgpu3::TVPRequestPresent();
    return krkrwgpu3::EngineResult::Continue;
}

bool ActiveOutputDisplayedSurface()
{
    return krkrwgpu3::wg::HasDisplayedSurface();
}

bool MapFinger(float x, float y, int& px, int& py)
{
    if (!ActiveOutputDisplayedSurface())
        return false;
    auto sprite = krkrwgpu3::KRKR_Get_Current_Sprite();
    krkrwgpu3::OutputSize current;
    return sprite && krkrwgpu3::platform::QuerySize(current) && current == displayed.size &&
           sprite->width == displayed.gameW && sprite->height == displayed.gameH &&
           sprite->scale == displayed.scale && sprite->xPos == displayed.left &&
           sprite->yPos == displayed.top && displayed.Map(outputGeneration.load(), x, y, px, py);
}

bool HostMapPointer(void*, float x, float y, int& px, int& py)
{
    return MapFinger(x, y, px, py);
}

bool HostWindowLogicalSize(void*, int& width, int& height)
{
    TVPGetWindowSize(&width, &height);
    return true;
}

void HostOpenWindowMenu(void*)
{
    TVPInvokeMenu(0, 0);
}

void HostOnResize(void*)
{
    ++outputGeneration;
}

void HostOnEnterBackground(void*)
{
    inBackground.store(true);
    ++outputGeneration;
}

void HostOnEnterForeground(void*)
{
    inBackground.store(false);
}

void HostOnDeviceLost(void*) {}

void HostOnDeviceReset(void*) {}

const krkrwgpu3::EngineEventHost& EventHost()
{
    static const krkrwgpu3::EngineEventHost host = [] {
        krkrwgpu3::EngineEventHost value;
        value.context = nullptr;
        value.mapPointer = HostMapPointer;
        value.windowLogicalSize = HostWindowLogicalSize;
        value.openWindowMenu = HostOpenWindowMenu;
        value.onResize = HostOnResize;
        value.onEnterBackground = HostOnEnterBackground;
        value.onEnterForeground = HostOnEnterForeground;
        value.onDeviceLost = HostOnDeviceLost;
        value.onDeviceReset = HostOnDeviceReset;
        return value;
    }();
    return host;
}
} // namespace

krkrwgpu3::EngineResult krkrwgpu3::StartEngine(int argc, char* argv[])
{
    inBackground.store(false);
    outputFailed = false;
    if (kr_rust_version() != KR_RUST_ABI_VERSION ||
        kr_rust_probe(KR_RUST_ABI_VERSION, 41, RustProbeIncrement) != 0)
    {
        krkrwgpu3::native::LogInfo("Rust scheduler ABI probe failed");
        return EngineResult::Failure;
    }
    if (kr_sched_abi_version() != KR_SCHED_ABI_VERSION)
    {
        krkrwgpu3::native::LogInfo("Rust scheduler ABI v%u mismatch", KR_SCHED_ABI_VERSION);
        return EngineResult::Failure;
    }
    krkrwgpu3::native::LogInfo("Rust scheduler ABI v%u probe passed", KR_RUST_ABI_VERSION);

    // exeName gameName args
    if (argc < 2)
    {
        krkrwgpu3::native::LogInfo("At least two parameters are required.");
        return EngineResult::Failure;
    }
    if (!TVPParseArguments(argc, argv))
        return EngineResult::Failure;

    krkrwgpu3::mac::RegisterUiBackend();
    krkrwgpu3::platform::InitializePump();
    videoReady = true;
    TVPSelectRenderer();
    if (TVPSettings.renderer != "wgpu")
    {
        krkrwgpu3::native::LogInfo("macOS host requires wgpu Metal (selected renderer: %s)",
                                  TVPSettings.renderer.c_str());
        return EngineResult::Failure;
    }
    if (!wg::Prepare(true))
    {
        const char* reason = wg::LastError();
        krkrwgpu3::native::LogError("KR Metal output unavailable: %s",
                                   reason ? reason : "unknown");
        return EngineResult::Failure;
    }
    krkrwgpu3::native::LogInfo("KR wgpu ready: Metal");
    TVPActivateWgpuRenderManager();

    applicationEntered = true;
    if (!::Application->StartApplication())
    {
        krkrwgpu3::native::LogInfo("Game Start Failed.");
        return EngineResult::Failure;
    }
    if (SessionStopping() || ::Application->StartupAborted())
        return EngineResult::Success;

    krkrwgpu3::mac::RestartAutomation();
    // 初始帧数
    return HostTick();
}

krkrwgpu3::EngineResult krkrwgpu3::HandleEngineEvent(const krkrwgpu3::EngineEvent& event)
{
    return DispatchEngineEvent(event, EventHost());
}

krkrwgpu3::EngineResult krkrwgpu3::TickEngine()
{
    SchedSummaryScope summary;
    const uint64_t session = SchedId();
    if (!session)
        return krkrwgpu3::EngineResult::Failure;

    uint32_t flags = 0;
    if (::Application->IsTarminate())
        flags |= KR_SCHED_ENTER_TERMINATE;
    if (outputFailed)
        flags |= KR_SCHED_ENTER_OUTPUT_FAILED;
    if (presenting)
        flags |= KR_SCHED_ENTER_PRESENTING;
    if (inBackground.load())
        flags |= KR_SCHED_ENTER_BACKGROUND;

    krkrwgpu3::OutputSize size;
    bool haveSize = false;
    if (!(flags & (KR_SCHED_ENTER_OUTPUT_FAILED | KR_SCHED_ENTER_TERMINATE |
                   KR_SCHED_ENTER_PRESENTING | KR_SCHED_ENTER_BACKGROUND)))
    {
        haveSize = krkrwgpu3::platform::QuerySize(size);
        if (!haveSize || !size.Valid())
            flags |= KR_SCHED_ENTER_SIZE_INVALID;
    }

    KrSchedEnter enter{};
    enter.size = static_cast<uint32_t>(sizeof(enter));
    enter.flags = flags;
    enter.now_ns = SchedNow();
    KrSchedPlan plan{};
    if (!SchedEnter(enter, plan))
        return krkrwgpu3::EngineResult::Failure;

    if (plan.action == KR_SCHED_ACTION_FAIL)
        return krkrwgpu3::EngineResult::Failure;
    if (plan.action == KR_SCHED_ACTION_TERMINATE)
    {
        const uint64_t advanceBegin = SchedNow();
        KR_SCENE_TIME(run, ::Application->Run());
        SchedNoteAdvance(SchedNow() - advanceBegin);
        return krkrwgpu3::EngineResult::Success;
    }
    if (plan.action == KR_SCHED_ACTION_WAIT)
    {
        if (plan.request_present)
            krkrwgpu3::TVPRequestPresent();
        if (plan.wait_ms != 0)
            SchedWait(plan.wait_ms);
        return krkrwgpu3::EngineResult::Continue;
    }
    if (!haveSize || !size.Valid())
    {
        // SIZE_INVALID normally produces a wait plan; never advance without a
        // valid drawable size.
        krkrwgpu3::TVPRequestPresent();
        SchedWait(16);
        return krkrwgpu3::EngineResult::Continue;
    }

    const auto generation = outputGeneration.load();
    const int rw = size.pixelsW;
    const int rh = size.pixelsH;

#ifdef KR_SCENE_TRACE
    const auto initial = kr_scene::stats;
#endif
    if (plan.advance)
    {
        const uint64_t advanceBegin = SchedNow();
        KR_SCENE_TIME(run, ::Application->Run());
        SchedNoteAdvance(SchedNow() - advanceBegin);
        // Run may enter a nested modal event loop and lose the surface.
        if (outputFailed)
            return krkrwgpu3::EngineResult::Failure;
        if (SessionStopping() || inBackground.load() || SchedFailedPresents() != 0)
            return krkrwgpu3::EngineResult::Continue;
    }
    krkrwgpu3::OutputSize current;
    if (!krkrwgpu3::platform::QuerySize(current) || !(current == size) ||
        generation != outputGeneration.load())
    {
        krkrwgpu3::TVPRequestPresent();
        return krkrwgpu3::EngineResult::Continue;
    }
    if (!(size == displayed.size) || generation != displayed.generation)
        krkrwgpu3::TVPRequestPresent();
    struct PresentScope
    {
        PresentScope() { presenting = true; }
        ~PresentScope() { presenting = false; }
    } scope;
    iTVPTexture2D::RecycleProcess();

    uint32_t recoveredAttempts = 0;
#if defined(KR_ENABLE_WGPU)
    if (TVPSettings.renderer == "wgpu")
    {
        static bool wgpuPresented = false;
        const auto previous = wg::HasDisplayedSurface() ? wg::Generation() : 0;
        const auto id = wg::Prepare(false);
        if (!id)
            return RetryPresent("wgpu surface");
        SchedNoteGeneration(id);
        KrSchedPresentIn presentIn{};
        presentIn.size = static_cast<uint32_t>(sizeof(presentIn));
        presentIn.requested = krkrwgpu3::TVPConsumePresentRequest() ? 1u : 0u;
        presentIn.surface_ready = previous == id ? 1u : 0u;
        presentIn.now_ns = SchedNow();
        KrSchedPresentOut presentOut{};
        if (!SchedPresent(presentIn, presentOut))
            return FailOutput("wgpu scheduler");
        if (!presentOut.present)
        {
            SchedWait(presentOut.wait_ms);
            return krkrwgpu3::EngineResult::Continue;
        }
        krkrwgpu3::TVPRenderOnce(rw, rh);
        const int result = wg::Present(id);
        if (result == -2)
        {
            SchedReportNoWindow();
            return krkrwgpu3::EngineResult::Continue; // No game window yet.
        }
        if (result == -3)
        {
            // Window is temporarily occluded (fullscreen transition, covered or
            // hidden). Do not count it as presented or failed; the scheduler
            // throttles and probes visibility again.
            SchedReportOccluded(id);
            return krkrwgpu3::EngineResult::Continue;
        }
        if (result == -4)
        {
            // Surface was outdated and reconfigured; re-present on next tick
            // without counting a failed present.
            TVPSleepFor(16);
            krkrwgpu3::TVPRequestPresent();
            return krkrwgpu3::EngineResult::Continue;
        }
        if (result < 0)
            return FailOutput("wgpu submit");
        if (!result)
            return RetryPresent("wgpu acquire");
        recoveredAttempts = SchedReportPresented(id);
        if (!wgpuPresented || previous != id)
            krkrwgpu3::native::LogInfo("KR wgpu submitted generation %llu",
                                      static_cast<unsigned long long>(id));
        wgpuPresented = true;
    }
    else
    {
        return FailOutput("unsupported renderer");
    }
#endif

#ifdef KR_SCENE_TRACE
    if (generation != displayed.generation)
        kr_scene::FirstFrame(initial);
    kr_scene::Flush();
#endif
    displayed = {generation, size, true};
    if (auto sprite = KRKR_Get_Current_Sprite())
    {
        displayed.gameW = sprite->width;
        displayed.gameH = sprite->height;
        displayed.left = sprite->xPos;
        displayed.top = sprite->yPos;
        displayed.scale = sprite->scale;
    }
    if (recoveredAttempts)
        krkrwgpu3::native::LogInfo("Render present recovered after %u failed attempts",
                static_cast<unsigned>(recoveredAttempts));
    return krkrwgpu3::EngineResult::Continue;
}

void krkrwgpu3::DestroyEngine()
{
    if (!videoReady)
        return;
    videoReady = false;
    if (applicationEntered && ::Application)
    {
        try
        {
            ::Application->OnExit();
        }
        catch (...)
        {
            krkrwgpu3::native::LogError("Application cleanup failed");
        }
    }
    applicationEntered = false;
    TVPSetRenderManager(nullptr);
    krkrwgpu3::TVPShutdownRenderBackend();
#if defined(KR_ENABLE_WGPU)
    wg::Close();
#endif
    krkrwgpu3::native::LogInfo("KRKRWGPU3 quit successfully!");
    krkrwgpu3::platform::ShutdownPump();
    inBackground.store(false);
    outputFailed = false;
    presenting = false;
    displayed = {};
    outputGeneration.store(1);
}

int TVPDrawSceneOnce(int interval)
{
    static tjs_uint64 lastTick = TVPGetRoughTickCount();
    const tjs_uint64 curTick = TVPGetRoughTickCount();
    const int remain = interval - static_cast<int>(curTick - lastTick);
    if (remain <= 0)
    {
        krkrwgpu3::mac::PumpEvents();
        if (krkrwgpu3::HostTick() != krkrwgpu3::EngineResult::Continue)
        {
            ::Application->Terminate();
            return 0;
        }
        if (krkrwgpu3::SessionStopping())
            ::Application->Terminate();
        lastTick = curTick;
        return 0;
    }
    return remain;
}

// --- EngineSession helpers shared with macos_main ---
namespace
{
std::atomic<uint64_t> g_hostSession{0};
} // namespace

namespace krkrwgpu3::mac
{
void SetHostSession(uint64_t session)
{
    g_hostSession.store(session, std::memory_order_release);
}
} // namespace krkrwgpu3::mac

uint64_t krkrwgpu3::HostSessionId()
{
    return g_hostSession.load(std::memory_order_acquire);
}

void krkrwgpu3::RequestSessionStop()
{
    const uint64_t id = HostSessionId();
    if (id)
        kr_session_request_stop(id);
    krkrwgpu3::platform::Wake();
}

bool krkrwgpu3::SessionStopping()
{
    const uint64_t id = HostSessionId();
    return id != 0 && kr_session_stopping(id) != 0;
}

bool krkrwgpu3::CancelDialogWait()
{
    const uint64_t id = HostSessionId();
    if (SessionStopping() || (id != 0 && kr_session_pending_quit(id)))
        return true;
    return krkrwgpu3::platform::QuitPending();
}

krkrwgpu3::EngineResult krkrwgpu3::HostTick()
{
    const uint64_t id = HostSessionId();
    if (!id)
        return EngineResult::Failure;
    return static_cast<EngineResult>(kr_session_tick(id));
}

krkrwgpu3::EngineResult krkrwgpu3::HostEvent(const EngineEvent& event)
{
    const uint64_t id = HostSessionId();
    if (!id)
        return HandleEngineEvent(event);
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
    return static_cast<EngineResult>(kr_session_owner_event(id, &raw));
}
