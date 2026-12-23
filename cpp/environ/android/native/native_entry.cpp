#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformThread.h"
#include "PlatformSoftware.h"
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
#include "TVPEvent.h"
#include "RenderManager.h"
#include "WindowIntf.h"
#include "MainWindowLayer.h"
#include "eventCallbackFun.h"
#include "TVPSettings.h"
#include "TVPCompositor.h"
#include "TVPDebug.h"
#include "native_internal.h"
#include "native_jni.h"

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
std::atomic<int> surfaceWidth{0};
std::atomic<int> surfaceHeight{0};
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
    const int w = surfaceWidth.load();
    const int h = surfaceHeight.load();
    size.logicalW = w;
    size.logicalH = h;
    size.pixelsW = w;
    size.pixelsH = h;
    return w > 0 && h > 0;
}
} // namespace platform
} // namespace krkrwgpu3

namespace krhost
{
void UpdateSurface(int width, int height, bool destroyed)
{
    int w = destroyed ? 0 : width;
    int h = destroyed ? 0 : height;
    if (w <= 0 || h <= 0)
    {
        w = 0;
        h = 0;
    }
    const int oldW = surfaceWidth.exchange(w);
    const int oldH = surfaceHeight.exchange(h);
    if (oldW == w && oldH == h)
        return;
    krkrwgpu3::EngineEvent event;
    event.type = krkrwgpu3::EventType::Resize;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    event.logicalW = w;
    event.logicalH = h;
    event.pixelsW = w;
    event.pixelsH = h;
    PostEngineEvent(event);
    krkrwgpu3::platform::Wake();
}
} // namespace krhost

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

uint32_t SchedReportPresented(uint64_t generation)
{
    const uint64_t session = SchedId();
    if (!session)
        return 0;
    const int32_t recovered = kr_sched_report_presented(session, SchedNow(), generation);
    return recovered > 0 ? static_cast<uint32_t>(recovered) : 0;
}

void SchedReportOccluded(uint64_t generation)
{
    if (const uint64_t session = SchedId())
        kr_sched_report_occluded(session, SchedNow(), generation);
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
#if defined(KR_ENABLE_WGPU)
    if (TVPSettings.renderer == "wgpu")
        return krkrwgpu3::wg::HasDisplayedSurface();
#endif
    if (TVPSettings.renderer == "software")
        return krkrwgpu3::software::HasDisplayedSurface();
    return false;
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
    if (applicationEntered)
        TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_DEACTIVATE);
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

    krkrwgpu3::platform::InitializePump();
    videoReady = true;
    TVPSelectRenderer();

    bool wgpuReady = false;
#if defined(KR_ENABLE_WGPU)
    if (TVPSettings.renderer == "wgpu")
    {
        // The Surface may be offered before or after engine start. Prepare(true)
        // waits up to two seconds and WakeStartupWait() interrupts it on stop.
        uint64_t seen = krkrwgpu3::platform::WakeSequence();
        for (;;)
        {
            if (wg::Prepare(true))
            {
                wgpuReady = true;
                break;
            }
            if (SessionStopping())
                return EngineResult::Success;
            const char* reason = wg::LastError();
            if (reason && std::strcmp(reason, "no output surface") != 0)
            {
                krkrwgpu3::native::LogInfo(
                    "wgpu unavailable before startup, falling back to software: %s", reason);
                wg::Close();
                TVPSettings.renderer = "software";
                break;
            }
            krkrwgpu3::EngineEvent ignored;
            krkrwgpu3::platform::WaitEvent(ignored, 16, seen);
            seen = krkrwgpu3::platform::WakeSequence();
        }
        if (SessionStopping())
            return EngineResult::Success;
        if (wgpuReady)
        {
            krkrwgpu3::native::LogInfo("KR wgpu ready: Vulkan");
            TVPActivateWgpuRenderManager();
        }
    }
#else
    (void)wgpuReady;
#endif
    if (TVPSettings.renderer == "software")
    {
        // Ask the Java host to deliver an independent software Surface after any
        // wgpu swapchain has been closed.
        if (!krhost::CallJavaRequestSoftwareOutput(krhost::CurrentGeneration()))
            krkrwgpu3::native::LogWarn("Failed to request software output surface");
        uint64_t seen = krkrwgpu3::platform::WakeSequence();
        for (;;)
        {
            if (krkrwgpu3::software::Prepare(true))
                break;
            if (SessionStopping())
                return EngineResult::Success;
            krkrwgpu3::EngineEvent ignored;
            krkrwgpu3::platform::WaitEvent(ignored, 16, seen);
            seen = krkrwgpu3::platform::WakeSequence();
        }
        if (SessionStopping())
            return EngineResult::Success;
        krkrwgpu3::native::LogInfo("KR software ready: native");
    }

    applicationEntered = true;
    if (!::Application->StartApplication())
    {
        krkrwgpu3::native::LogInfo("Game Start Failed.");
        return EngineResult::Failure;
    }
    if (SessionStopping() || ::Application->StartupAborted())
        return EngineResult::Success;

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
            // Surface is temporarily occluded (covered/transitioning). Do not
            // count it as presented or failed; the scheduler throttles and
            // probes visibility again.
            SchedReportOccluded(id);
            return krkrwgpu3::EngineResult::Continue;
        }
        if (result == -4)
        {
            // Surface was outdated/reconfigured or withdrawn during background
            // transition. Request a fresh present without counting a failure.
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
#endif
    if (TVPSettings.renderer == "software")
    {
        static bool softwarePresented = false;
        static uint64_t lastSoftwareGen = 0;
        const auto previous = krkrwgpu3::software::HasDisplayedSurface()
                                  ? krkrwgpu3::software::Generation()
                                  : 0;
        const auto id = krkrwgpu3::software::Prepare(false);
        if (!id)
            return RetryPresent("software surface");
        SchedNoteGeneration(id);
        KrSchedPresentIn presentIn{};
        presentIn.size = static_cast<uint32_t>(sizeof(presentIn));
        presentIn.requested = krkrwgpu3::TVPConsumePresentRequest() ? 1u : 0u;
        presentIn.surface_ready = previous == id ? 1u : 0u;
        presentIn.now_ns = SchedNow();
        KrSchedPresentOut presentOut{};
        if (!SchedPresent(presentIn, presentOut))
            return FailOutput("software scheduler");
        if (!presentOut.present)
        {
            SchedWait(presentOut.wait_ms);
            return krkrwgpu3::EngineResult::Continue;
        }
        krkrwgpu3::TVPRenderOnce(rw, rh);
        if (!krkrwgpu3::software::LastPresentOK())
            return RetryPresent("software present");
        recoveredAttempts = SchedReportPresented(id);
        if (!softwarePresented || previous != id || lastSoftwareGen != id)
            krkrwgpu3::native::LogInfo("KR software submitted generation %llu",
                                      static_cast<unsigned long long>(id));
        softwarePresented = true;
        lastSoftwareGen = id;
    }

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
    krkrwgpu3::software::Close();
    krkrwgpu3::native::LogInfo("KRKRWGPU3 quit successfully!");
    krkrwgpu3::platform::ShutdownPump();
    inBackground.store(false);
    outputFailed = false;
    presenting = false;
    displayed = {};
    outputGeneration.store(1);
    surfaceWidth.store(0);
    surfaceHeight.store(0);
}

int TVPDrawSceneOnce(int interval)
{
    static tjs_uint64 lastTick = TVPGetRoughTickCount();
    const tjs_uint64 curTick = TVPGetRoughTickCount();
    const int remain = interval - static_cast<int>(curTick - lastTick);
    if (remain <= 0)
    {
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

void TVPSetWindowTitle(const char* title)
{
    if (title)
        windowTitle = title;
}

std::string TVPGetWindowTitle()
{
    return windowTitle;
}

void TVPSetWindowFullscreen(bool isFullscreen)
{
    windowFullscreen = isFullscreen;
}

void TVPGetWindowSize(int* w, int* h)
{
    const int sw = surfaceWidth.load();
    const int sh = surfaceHeight.load();
    if (sw > 0 && sh > 0)
    {
        if (w)
            *w = sw;
        if (h)
            *h = sh;
        return;
    }
    if (w)
        *w = storedWidth;
    if (h)
        *h = storedHeight;
}

void TVPSetWindowSize(int w, int h)
{
    if (w > 0 && h > 0)
    {
        storedWidth = w;
        storedHeight = h;
    }
}

void TVPShowIME(int, int, int, int)
{
    const uint64_t gen = krhost::CurrentGeneration();
    if (gen)
        krhost::CallJavaShowIme(gen, true);
}

void TVPHideIME()
{
    const uint64_t gen = krhost::CurrentGeneration();
    if (gen)
        krhost::CallJavaShowIme(gen, false);
}

// Scancode numbering follows the USB/SDL scancode values that the Android host
// and Java layer already send to the engine (no SDL headers are used here).
int TVPConvertKeyCodeToVKCode(int keyCode)
{
    switch (keyCode)
    {
        // 0-9 (SDL scancode: 1=30..9=38, 0=39)
        case 39:
            return VK_0;
        case 30:
            return VK_1;
        case 31:
            return VK_2;
        case 32:
            return VK_3;
        case 33:
            return VK_4;
        case 34:
            return VK_5;
        case 35:
            return VK_6;
        case 36:
            return VK_7;
        case 37:
            return VK_8;
        case 38:
            return VK_9;

        // A-Z (4..29)
        case 4:
            return VK_A;
        case 5:
            return VK_B;
        case 6:
            return VK_C;
        case 7:
            return VK_D;
        case 8:
            return VK_E;
        case 9:
            return VK_F;
        case 10:
            return VK_G;
        case 11:
            return VK_H;
        case 12:
            return VK_I;
        case 13:
            return VK_J;
        case 14:
            return VK_K;
        case 15:
            return VK_L;
        case 16:
            return VK_M;
        case 17:
            return VK_N;
        case 18:
            return VK_O;
        case 19:
            return VK_P;
        case 20:
            return VK_Q;
        case 21:
            return VK_R;
        case 22:
            return VK_S;
        case 23:
            return VK_T;
        case 24:
            return VK_U;
        case 25:
            return VK_V;
        case 26:
            return VK_W;
        case 27:
            return VK_X;
        case 28:
            return VK_Y;
        case 29:
            return VK_Z;

        // F1-F12 (58..69)
        case 58:
            return VK_F1;
        case 59:
            return VK_F2;
        case 60:
            return VK_F3;
        case 61:
            return VK_F4;
        case 62:
            return VK_F5;
        case 63:
            return VK_F6;
        case 64:
            return VK_F7;
        case 65:
            return VK_F8;
        case 66:
            return VK_F9;
        case 67:
            return VK_F10;
        case 68:
            return VK_F11;
        case 69:
            return VK_F12;

        case 72:
            return VK_PAUSE;
        case 41:
            return VK_ESCAPE;
        case 155:
            return VK_CANCEL;
        case 73:
            return VK_INSERT;
        case 74:
            return VK_HOME;
        case 76:
            return VK_DELETE;
        case 77:
            return VK_END;
        case 44:
            return VK_SPACE;
        case 70:
            return VK_PRINT;
        case 43:
            return VK_TAB;
        case 40:
            return VK_RETURN;
        case 71:
            return VK_SCROLL;
        case 154:
            return VK_SNAPSHOT;
        case 42:
            return VK_BACK;
        case 57:
            return VK_CAPITAL;
        case 225:
            return VK_SHIFT; // LR the same
        case 229:
            return VK_SHIFT;
        case 224:
            return VK_CONTROL; // LR the same
        case 228:
            return VK_CONTROL;
        case 226:
            return VK_MENU;
        case 230:
            return VK_MENU;
        case 118:
            return VK_APPS;
        case 75:
            return VK_PRIOR;
        case 78:
            return VK_NEXT;
        case 80:
            return VK_LEFT;
        case 79:
            return VK_RIGHT;
        case 82:
            return VK_UP;
        case 81:
            return VK_DOWN;
        case 83:
            return VK_NUMLOCK;
        case 87:
            return VK_ADD;
        case 86:
            return VK_SUBTRACT;
        case 85:
            return VK_MULTIPLY;
        case 84:
            return VK_DIVIDE;
        case 88:
            return VK_RETURN;
        case 54:
            return VK_OEM_COMMA;
        case 45:
            return VK_OEM_MINUS;
        case 55:
            return VK_OEM_PERIOD;
        case 46:
            return VK_OEM_PLUS;
        case 56:
            return VK_OEM_2;
        case 51:
            return VK_OEM_1;
        case 49:
            return VK_OEM_5;
        case 47:
            return VK_OEM_4;
        case 48:
            return VK_OEM_6;
        case 262:
            return VK_PLAY;
        default:
            return 0;
    }
}

std::vector<std::string> TVPListAllRenderBackend()
{
    std::vector<std::string> backends;
#if defined(KR_ENABLE_WGPU)
    backends.emplace_back("wgpu");
    TVPAddImportantLog(ttstr(TJS_N("Available Render: wgpu")));
#else
    backends.emplace_back("software");
    TVPAddImportantLog(ttstr(TJS_N("Available Render: software")));
#endif
    return backends;
}
