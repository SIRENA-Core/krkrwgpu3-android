#define SDL_MAIN_NOIMPL
#define SDL_MAIN_USE_CALLBACKS
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <atomic>

#include "common/EngineEvent.h"
#include "common/EngineInput.h"
#include "common/EngineSession.h"
#include "common/OutputSnapshot.h"
#include "common/PlatformPump.h"
#include "sdl3_platform.h"
#include "SceneTrace.h"
#ifdef KR_ENABLE_WGPU
#include "wgpu/Output.h"
#endif
#include "TVPApplication.h"
#include "RenderManager.h"
#include "WindowIntf.h"
#include "Platform.h"
#include "PlatformSoftware.h"
#include "MainWindowLayer.h"
#include "eventCallbackFun.h"
#include "TVPSettings.h"
#include "TVPCompositor.h"
#include "TVPDebug.h"
#ifdef KR_ENABLE_VULKAN
#include "vulkan/Presenter.h"
static std::atomic<bool> deviceLost{false};
static std::atomic<uint64_t> resumeGeneration{0};
#endif

#ifdef KR_ENABLE_RUST
#include "RustBridge.h"
extern "C" {
static uint32_t RustProbeIncrement(uint32_t value) noexcept
{
    return value + 1;
}
}
#endif

#if defined(KR_ENABLE_RUST) && defined(KR_RUST_SCHEDULER)
#define KR_SCHEDULED 1
#endif

#if defined(KR_RUST_LOOP) && !defined(KR_SCHEDULED)
#error "KR_RUST_LOOP requires KR_ENABLE_RUST and KR_RUST_SCHEDULER"
#endif

static_assert(static_cast<int>(krkrwgpu3::EngineResult::Continue) ==
              static_cast<int>(SDL_APP_CONTINUE) &&
              static_cast<int>(krkrwgpu3::EngineResult::Success) ==
              static_cast<int>(SDL_APP_SUCCESS) &&
              static_cast<int>(krkrwgpu3::EngineResult::Failure) ==
              static_cast<int>(SDL_APP_FAILURE));

static std::atomic<uint64_t> outputGeneration{1};
static krkrwgpu3::OutputSnapshot displayed;

static bool MapFinger(float x, float y, int& px, int& py)
{
#ifdef KR_ENABLE_WGPU
    if (TVPSettings.renderer == "wgpu" && !krkrwgpu3::wg::HasDisplayedSurface())
        return false;
#endif
    if (TVPSettings.renderer == "software" && !krkrwgpu3::software::HasDisplayedSurface())
        return false;
    auto sprite = krkrwgpu3::KRKR_Get_Current_Sprite();
    krkrwgpu3::OutputSize current;
    return sprite && krkrwgpu3::platform::QuerySize(current) && current == displayed.size &&
           sprite->width == displayed.gameW && sprite->height == displayed.gameH &&
           sprite->scale == displayed.scale && sprite->xPos == displayed.left &&
           sprite->yPos == displayed.top && displayed.Map(outputGeneration.load(), x, y, px, py);
}

static std::atomic<bool> inBackground{false};
// Only the SDL render thread touches this state, including nested modal loops.
#if !defined(KR_SCHEDULED)
static constexpr unsigned int MAX_PRESENT_FAILURES = 9;
static unsigned int failedPresents = 0;
static Uint64 retryPresentAt = 0;
#endif
static bool outputFailed = false;

static krkrwgpu3::EngineResult FailOutput(const char* stage)
{
    if (!outputFailed)
    {
        outputFailed = true;
#if defined(KR_SCHEDULED)
        if (const uint64_t session = krkrwgpu3::HostSessionId())
            kr_sched_report_fatal(session, krkrwgpu3::platform::NowNs());
#endif
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Render output unavailable: %s", stage);
        TVPShowSimpleMessageBox(TJS_N("Display output failed. Close the game and try again."),
                                TVPGetPackageVersionString());
    }
    return krkrwgpu3::EngineResult::Failure;
}

// Retry the same scene twice promptly, then allow time for Surface replacement.
// Count failed submissions, not time spent paused or waiting for a drawable.
static krkrwgpu3::EngineResult RetryPresent(const char* operation)
{
#if defined(KR_SCHEDULED)
    const uint64_t session = krkrwgpu3::HostSessionId();
    KrSchedRetryOut out{};
    out.size = static_cast<uint32_t>(sizeof(out));
    if (!session ||
        kr_sched_report_retry(session, krkrwgpu3::platform::NowNs(), &out) != KR_SCHED_OK)
        return FailOutput(operation);
    if (out.first_warning)
        SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Render present failed: %s", operation);
    if (out.fail)
        return FailOutput(operation);
    krkrwgpu3::TVPRequestPresent();
    return krkrwgpu3::EngineResult::Continue;
#else
    if (++failedPresents == 1)
        SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Render present failed: %s", operation);
    if (failedPresents >= MAX_PRESENT_FAILURES)
        return FailOutput(operation);
    retryPresentAt = SDL_GetTicks() + (failedPresents < 3 ? 16 : 500);
    krkrwgpu3::TVPRequestPresent();
    return krkrwgpu3::EngineResult::Continue;
#endif
}

static bool applicationEntered = false;
static bool videoReady = false;
static bool presenting = false;

namespace
{
bool HostMapPointer(void*, float x, float y, int& px, int& py)
{
    return MapFinger(x, y, px, py);
}

bool HostWindowLogicalSize(void*, int& width, int& height)
{
    return SDL_GetWindowSize(krkrwgpu3::platform::Window(), &width, &height);
}

void HostOpenWindowMenu(void*)
{
    int x = 0, y = 0;
    SDL_GetWindowPosition(krkrwgpu3::platform::Window(), &x, &y);
    TVPInvokeMenu(x, y);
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
#ifdef KR_ENABLE_VULKAN
    resumeGeneration.store(outputGeneration.load());
#endif
    inBackground.store(false);
}

#ifdef KR_ENABLE_VULKAN
void HostOnDeviceLost(void*)
{
    deviceLost.store(true);
}

void HostOnDeviceReset(void*)
{
    deviceLost.store(true);
}
#else
void HostOnDeviceLost(void*) {}
void HostOnDeviceReset(void*) {}
#endif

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

#if defined(KR_SCHEDULED)
namespace krkrwgpu3
{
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

// Callback mode sleeps inside TickEngine like the original loop; the active
// Rust loop waits in its platform pump between ticks instead.
void SchedWait(uint32_t waitMs)
{
#if defined(KR_RUST_LOOP)
    (void)waitMs;
#else
    SDL_Delay(waitMs);
#endif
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
        SDL_Log("KRSched rounds=%llu presents=%llu retries=%llu advance_us=%llu "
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

krkrwgpu3::EngineResult TickEngineScheduled()
{
    SchedSummaryScope summary;
    const uint64_t session = SchedId();
    if (!session)
        return krkrwgpu3::EngineResult::Failure;

    const bool gl = TVPSettings.renderer == "opengl";
    uint32_t flags = 0;
    if (::Application->IsTarminate())
        flags |= KR_SCHED_ENTER_TERMINATE;
    if (outputFailed)
        flags |= KR_SCHED_ENTER_OUTPUT_FAILED;
    if (presenting)
        flags |= KR_SCHED_ENTER_PRESENTING;
    if (inBackground.load())
        flags |= KR_SCHED_ENTER_BACKGROUND;
    if (gl && SDL_GL_GetCurrentContext() != krkrwgpu3::platform::GLContext())
        flags |= KR_SCHED_ENTER_GL_LOST;

    krkrwgpu3::OutputSize size;
    bool haveSize = false;
    if (!(flags & (KR_SCHED_ENTER_OUTPUT_FAILED | KR_SCHED_ENTER_TERMINATE |
                   KR_SCHED_ENTER_PRESENTING | KR_SCHED_ENTER_BACKGROUND |
                   KR_SCHED_ENTER_GL_LOST)))
    {
        haveSize = krkrwgpu3::platform::QuerySize(size);
        if (haveSize && !size.Valid())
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
    {
        if (plan.reason == KR_SCHED_REASON_GL_CONTEXT_LOST)
            return FailOutput("GLES context changed");
        return krkrwgpu3::EngineResult::Failure;
    }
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
    if (!haveSize)
        return RetryPresent("SDL window size");

    const auto generation = outputGeneration.load();
    const bool drawable =
        gl || TVPSettings.renderer == "vulkan" || TVPSettings.renderer == "wgpu";
    const int RW = drawable ? size.pixelsW : size.logicalW;
    const int RH = drawable ? size.pixelsH : size.logicalH;

#ifdef KR_SCENE_TRACE
    const auto initial = kr_scene::stats;
#endif
#ifdef KR_ENABLE_VULKAN
    // Reuse the existing scene before an expensive script or mesh update.
    const bool resumed = generation != displayed.generation && displayed.generation != 0 &&
                         TVPSettings.renderer == "vulkan" &&
                         resumeGeneration.load() > displayed.generation;
    const bool restore = resumed && displayed.size == size && displayed.scale > 0;
    if (restore && (SessionStopping() || inBackground.load()))
        return EngineResult::Continue;
#else
    constexpr bool restore = false;
#endif
    if (plan.advance && !restore)
    {
        const uint64_t advanceBegin = SchedNow();
        KR_SCENE_TIME(run, ::Application->Run());
        SchedNoteAdvance(SchedNow() - advanceBegin);
        // Run may enter a nested modal event loop and lose the surface.
        if (outputFailed)
            return EngineResult::Failure;
        if (SessionStopping() || inBackground.load() || SchedFailedPresents() != 0)
            return EngineResult::Continue;
        if (gl && SDL_GL_GetCurrentContext() != krkrwgpu3::platform::GLContext())
            return FailOutput("GLES context changed");
    }
    OutputSize current;
    if (!krkrwgpu3::platform::QuerySize(current) || !(current == size) ||
        generation != outputGeneration.load())
    {
        TVPRequestPresent();
        return EngineResult::Continue;
    }
    if (!(size == displayed.size) || generation != displayed.generation)
        TVPRequestPresent();
    struct PresentScope
    {
        PresentScope() { presenting = true; }
        ~PresentScope() { presenting = false; }
    } scope;
    iTVPTexture2D::RecycleProcess();

    uint32_t recoveredAttempts = 0;
#ifdef KR_ENABLE_WGPU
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
            return EngineResult::Continue;
        }
        TVPRenderOnce(RW, RH);
        const int result = wg::Present(id);
        if (result == -2)
        {
            SchedReportNoWindow();
            return EngineResult::Continue; // No game window yet.
        }
        if (result == -3)
        {
            SchedReportOccluded(id);
            return EngineResult::Continue;
        }
        if (result == -4)
        {
            SDL_Delay(16);
            krkrwgpu3::TVPRequestPresent();
            return EngineResult::Continue;
        }
        if (result < 0)
            return FailOutput("wgpu submit");
        if (!result)
            return RetryPresent("wgpu acquire");
        recoveredAttempts = SchedReportPresented(id);
        if (!wgpuPresented || previous != id)
            SDL_Log("KR wgpu submitted generation %llu", (unsigned long long)id);
        wgpuPresented = true;
    }
    else
#endif
#ifdef KR_ENABLE_VULKAN
    if (TVPSettings.renderer == "vulkan")
    {
        if (deviceLost.load())
            return FailOutput("Vulkan device lost");
        KrSchedPresentIn presentIn{};
        presentIn.size = static_cast<uint32_t>(sizeof(presentIn));
        presentIn.requested = krkrwgpu3::TVPConsumePresentRequest() ? 1u : 0u;
        presentIn.surface_ready = 1u;
        presentIn.now_ns = SchedNow();
        KrSchedPresentOut presentOut{};
        if (!SchedPresent(presentIn, presentOut))
            return FailOutput("Vulkan scheduler");
        if (!presentOut.present)
        {
            SchedWait(presentOut.wait_ms);
            return EngineResult::Continue;
        }
        if (!KR_SCENE_TIME(begin, krkrwgpu3::vk::Begin(RW, RH)))
            return RetryPresent("Vulkan begin");
        KR_SCENE_TIME(draw, krkrwgpu3::TVPRenderOnce(RW, RH));
        if (!KR_SCENE_TIME(present, krkrwgpu3::vk::Present()))
            return RetryPresent("Vulkan present");
        recoveredAttempts = SchedReportPresented(0);
        // SDL can accept the old swapchain submission and recreate it only on
        // the next acquire. Do not wait for the static 500 ms keepalive.
        static uint64_t primedGeneration = 0;
        if (resumed && primedGeneration != generation)
        {
            primedGeneration = generation;
            TVPRequestPresent();
            // Keep touch mapping invalid until the second acquire. Run the
            // next pass through all normal lifecycle and size checks.
            if (restore)
                return EngineResult::Continue;
        }
    }
    else
#endif
    if (gl)
    {
        static Uint64 perfPeriodStart = 0;
        static Uint64 presentMs = 0;
        static Uint32 presents = 0;
        static Uint32 skippedPresents = 0;
        const Uint64 now = SDL_GetTicks();
        if (!perfPeriodStart)
            perfPeriodStart = now;

        KrSchedPresentIn presentIn{};
        presentIn.size = static_cast<uint32_t>(sizeof(presentIn));
        presentIn.requested = krkrwgpu3::TVPConsumePresentRequest() ? 1u : 0u;
        presentIn.surface_ready = 1u;
        presentIn.now_ns = SchedNow();
        KrSchedPresentOut presentOut{};
        if (!SchedPresent(presentIn, presentOut))
            return FailOutput("GLES scheduler");
        if (!presentOut.present)
        {
            ++skippedPresents;
            if (now - perfPeriodStart >= 1000)
            {
                TVPAddImportantLog(TJS_N("GLRender present: count=") + ttstr((tjs_int)presents) +
                                   TJS_N(" skip=") + ttstr((tjs_int)skippedPresents) +
                                   TJS_N(" time=") + ttstr((tjs_int)presentMs) + TJS_N("ms"));
                perfPeriodStart = now;
                presentMs = 0;
                presents = 0;
                skippedPresents = 0;
            }
            SchedWait(presentOut.wait_ms);
            return EngineResult::Continue;
        }

        const Uint64 presentBegin = SDL_GetTicks();
        KR_SCENE_TIME(draw, krkrwgpu3::TVPRenderOnce(RW, RH));
        if (!KR_SCENE_TIME(present, SDL_GL_SwapWindow(krkrwgpu3::platform::Window())))
            return RetryPresent("SDL_GL_SwapWindow");
        recoveredAttempts = SchedReportPresented(0);
        const Uint64 presentedAt = SDL_GetTicks();
        presentMs += presentedAt - presentBegin;
        ++presents;
        if (SDL_GetTicks() - perfPeriodStart >= 1000)
        {
            TVPAddImportantLog(TJS_N("GLRender present: count=") + ttstr((tjs_int)presents) +
                               TJS_N(" skip=") + ttstr((tjs_int)skippedPresents) +
                               TJS_N(" time=") + ttstr((tjs_int)presentMs) + TJS_N("ms"));
            perfPeriodStart = SDL_GetTicks();
            presentMs = 0;
            presents = 0;
            skippedPresents = 0;
        }
    }
    else
    {
        static Uint64 perfPeriodStart = 0;
        static Uint64 presentMs = 0;
        static Uint32 presents = 0;
        static Uint32 skippedPresents = 0;
        const Uint64 now = SDL_GetTicks();
        if (!perfPeriodStart)
            perfPeriodStart = now;
        KrSchedPresentIn presentIn{};
        presentIn.size = static_cast<uint32_t>(sizeof(presentIn));
        presentIn.requested = krkrwgpu3::TVPConsumePresentRequest() ? 1u : 0u;
        presentIn.surface_ready = 1u;
        presentIn.now_ns = SchedNow();
        KrSchedPresentOut presentOut{};
        if (!SchedPresent(presentIn, presentOut))
            return FailOutput("software scheduler");
        if (!presentOut.present)
        {
            ++skippedPresents;
            if (now - perfPeriodStart >= 1000)
            {
                TVPAddImportantLog(TJS_N("SWRender present: count=") + ttstr((tjs_int)presents) +
                                   TJS_N(" skip=") + ttstr((tjs_int)skippedPresents) +
                                   TJS_N(" time=") + ttstr((tjs_int)presentMs) + TJS_N("ms"));
                perfPeriodStart = now;
                presentMs = 0;
                presents = 0;
                skippedPresents = 0;
            }
            SchedWait(presentOut.wait_ms);
            return EngineResult::Continue;
        }
        const Uint64 presentBegin = SDL_GetTicks();
        KR_SCENE_TIME(draw, krkrwgpu3::TVPRenderOnce(RW, RH));
        if (!krkrwgpu3::software::LastPresentOK())
            return RetryPresent("native software present");
        recoveredAttempts = SchedReportPresented(0);
        const Uint64 presentedAt = SDL_GetTicks();
        presentMs += presentedAt - presentBegin;
        ++presents;
        if (SDL_GetTicks() - perfPeriodStart >= 1000)
        {
            TVPAddImportantLog(TJS_N("SWRender present: count=") + ttstr((tjs_int)presents) +
                               TJS_N(" skip=") + ttstr((tjs_int)skippedPresents) +
                               TJS_N(" time=") + ttstr((tjs_int)presentMs) + TJS_N("ms"));
            perfPeriodStart = SDL_GetTicks();
            presentMs = 0;
            presents = 0;
            skippedPresents = 0;
        }
    }
#ifdef KR_SCENE_TRACE
    if (generation != displayed.generation)
        kr_scene::FirstFrame(initial);
    kr_scene::Flush();
#endif
    displayed = {generation, size, drawable};
    if (auto sprite = KRKR_Get_Current_Sprite())
    {
        displayed.gameW = sprite->width;
        displayed.gameH = sprite->height;
        displayed.left = sprite->xPos;
        displayed.top = sprite->yPos;
        displayed.scale = sprite->scale;
    }
    if (recoveredAttempts)
        SDL_Log("Render present recovered after %u failed attempts", recoveredAttempts);
    return EngineResult::Continue;
}
} // namespace
} // namespace krkrwgpu3
#endif

krkrwgpu3::EngineResult krkrwgpu3::StartEngine(int argc, char* argv[])
{
    inBackground.store(false);
    outputFailed = false;
#if !defined(KR_SCHEDULED)
    failedPresents = 0;
    retryPresentAt = 0;
#endif
#ifdef KR_ENABLE_RUST
    if (kr_rust_version() != KR_RUST_ABI_VERSION ||
        kr_rust_probe(KR_RUST_ABI_VERSION, 41, RustProbeIncrement) != 0)
    {
        SDL_Log("Rust scheduler ABI probe failed");
        return EngineResult::Failure;
    }
#if defined(KR_SCHEDULED)
    if (kr_sched_abi_version() != KR_SCHED_ABI_VERSION)
    {
        SDL_Log("Rust scheduler ABI v%u mismatch", KR_SCHED_ABI_VERSION);
        return EngineResult::Failure;
    }
#endif
    SDL_Log("Rust scheduler ABI v%u probe passed", KR_RUST_ABI_VERSION);
#endif

    // exeName gameNamey args
    if (argc < 2)
    {
        SDL_Log("At least two parameters are required.");
        return EngineResult::Failure;
    }

    // 参数解析
    if (!TVPParseArguments(argc, argv))
        return EngineResult::Failure;

    // Audio output is provided by the SDL-free AAudio backend
    // (cpp/environ/android/audio_aaudio.cpp); SDL only needs video/events.
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        SDL_Log("Fail to initialize SDL.");
        return EngineResult::Failure;
    }
    krkrwgpu3::platform::InitializePump();

    // SDL_GetNumRenderDrivers is only reliable after SDL_INIT_VIDEO.
    videoReady = true;
    TVPSelectRenderer();

    // 窗口
    krkrwgpu3::platform::WindowProperties properties;
    const auto props = properties.Get();
    if (!props)
        return EngineResult::Failure;
#ifdef KR_ENABLE_WGPU
    if (TVPSettings.renderer == "wgpu")
    {
        // wgpu presents through EngineOutput's Surface; the SDL window only
        // hosts input/lifecycle and does not need SDL's Vulkan window flag.
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                              SDL_WINDOW_RESIZABLE);
        krkrwgpu3::platform::CreateWindowWithProperties(props);
        SDL_Window* window = krkrwgpu3::platform::Window();
        if (!window || !wg::Prepare(true))
        {
            const char* reason = !window ? "window create failed" : wg::LastError();
            if (!reason)
                reason = "unknown";
            SDL_Log("wgpu unavailable before startup, falling back to software: %s", reason);
            wg::Close();
            if (window)
                krkrwgpu3::platform::DestroyWindow();
            TVPSettings.renderer = "software";
        }
        else
        {
            SDL_Log("KR wgpu ready: Vulkan");
            TVPActivateWgpuRenderManager();
        }
    }
#endif
#ifdef KR_ENABLE_VULKAN
    if (TVPSettings.renderer == "vulkan")
    {
        deviceLost.store(false);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
        krkrwgpu3::platform::CreateWindowWithProperties(props);
        tTJSVariant filter;
        bool cas = TVPGetCommandLine(TJS_N("-vkfilter"), &filter) && ttstr(filter) == TJS_N("cas");
        if (!krkrwgpu3::vk::Open(krkrwgpu3::platform::Window(), cas))
        {
            SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Vulkan initialization failed, trying GLES: %s",
                        SDL_GetError());
            krkrwgpu3::platform::DestroyWindow();
            TVPSettings.renderer = "opengl";
        }
    }
#endif
    if (TVPSettings.renderer == "opengl")
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    else if (!krkrwgpu3::platform::Window())
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, SDL_WINDOW_RESIZABLE);
    if (!krkrwgpu3::platform::Window())
        krkrwgpu3::platform::CreateWindowWithProperties(props);

    if (TVPSettings.renderer == "opengl")
    {
        if (!krkrwgpu3::platform::InitOpenGL())
        {
            if (!krkrwgpu3::platform::FallbackToSoftware(props))
                return EngineResult::Failure;
        }
    }
    else if (TVPSettings.renderer == "software")
    {
        if (!krkrwgpu3::platform::InitSoftwareRenderer())
            return EngineResult::Failure;
    }

    // 初始化时不显示
    krkrwgpu3::platform::HideWindow();

    // 启动游戏
    if (SessionStopping())
        return EngineResult::Success;
    applicationEntered = true;
    if (!::Application->StartApplication())
    {
        SDL_Log("Game Start Failed.");
        return EngineResult::Failure;
    }

    if (SessionStopping() || ::Application->StartupAborted())
        return EngineResult::Success;
    krkrwgpu3::platform::ShowWindow();

    // 初始帧数
    return HostTick();
}

krkrwgpu3::EngineResult krkrwgpu3::HandleEngineEvent(const krkrwgpu3::EngineEvent& event)
{
    return DispatchEngineEvent(event, EventHost());
}

krkrwgpu3::EngineResult krkrwgpu3::TickEngine()
{
#if defined(KR_SCHEDULED)
    return TickEngineScheduled();
#else
    if (outputFailed)
        return EngineResult::Failure;
    // Let the normal termination path run even while presentation is suspended.
    if (::Application->IsTarminate())
    {
        KR_SCENE_TIME(run, ::Application->Run());
        return EngineResult::Success;
    }
    if (presenting)
        return EngineResult::Continue;
    if (inBackground.load() || (retryPresentAt && SDL_GetTicks() < retryPresentAt))
    {
        SDL_Delay(8);
        return EngineResult::Continue;
    }

    const bool gl = TVPSettings.renderer == "opengl";
    // SDL on Android can replace a lost context on resume. Old texture names
    // cannot be reused in that context, even if the next swap would succeed.
    if (gl && SDL_GL_GetCurrentContext() != krkrwgpu3::platform::GLContext())
        return FailOutput("GLES context changed");

    // Android may expose a portrait logical window with a landscape drawable.
    const auto generation = outputGeneration.load();
    const bool drawable = gl || TVPSettings.renderer == "vulkan" || TVPSettings.renderer == "wgpu";
    OutputSize size;
    if (!krkrwgpu3::platform::QuerySize(size))
        return RetryPresent("SDL window size");
    const int RW = drawable ? size.pixelsW : size.logicalW;
    const int RH = drawable ? size.pixelsH : size.logicalH;
    if (!size.Valid())
    {
        krkrwgpu3::TVPRequestPresent();
        SDL_Delay(16);
        return EngineResult::Continue;
    }

#ifdef KR_SCENE_TRACE
    const auto initial = kr_scene::stats;
#endif
#ifdef KR_ENABLE_VULKAN
    // Reuse the existing scene before an expensive script or mesh update.
    const bool resumed = generation != displayed.generation && displayed.generation != 0 &&
                         TVPSettings.renderer == "vulkan" &&
                         resumeGeneration.load() > displayed.generation;
    const bool restore = resumed && displayed.size == size && displayed.scale > 0;
    if (restore && (SessionStopping() || inBackground.load()))
        return EngineResult::Continue;
#else
    constexpr bool restore = false;
#endif
    if (!failedPresents && !restore)
    {
        KR_SCENE_TIME(run, ::Application->Run());
        // Run may enter a nested modal event loop and lose the surface.
        if (outputFailed)
            return EngineResult::Failure;
        if (SessionStopping() || inBackground.load() || failedPresents)
            return EngineResult::Continue;
        if (gl && SDL_GL_GetCurrentContext() != krkrwgpu3::platform::GLContext())
            return FailOutput("GLES context changed");
    }
    OutputSize current;
    if (!krkrwgpu3::platform::QuerySize(current) || !(current == size) ||
        generation != outputGeneration.load())
    {
        TVPRequestPresent();
        return EngineResult::Continue;
    }
    if (!(size == displayed.size) || generation != displayed.generation)
        TVPRequestPresent();
    struct PresentScope
    {
        PresentScope() { presenting = true; }
        ~PresentScope() { presenting = false; }
    } scope;
    iTVPTexture2D::RecycleProcess();

#ifdef KR_ENABLE_WGPU
    if (TVPSettings.renderer == "wgpu")
    {
        static Uint64 lastPresent = 0;
        static uint64_t lastGeneration = 0;
        const auto previous = wg::HasDisplayedSurface() ? wg::Generation() : 0;
        const auto id = wg::Prepare(false);
        if (!id)
            return RetryPresent("wgpu surface");
        // Failures before a surface existed belong to the previous transition, not
        // this output generation.
        if (id != lastGeneration)
        {
            lastGeneration = id;
            failedPresents = 0;
            retryPresentAt = 0;
        }
        if (!TVPConsumePresentRequest() && previous == id && lastPresent &&
            SDL_GetTicks() - lastPresent < 500)
        {
            SDL_Delay(1);
            return EngineResult::Continue;
        }
        TVPRenderOnce(RW, RH);
        const int result = wg::Present(id);
        if (result == -2)
            return EngineResult::Continue; // No game window yet. Continue script initialization.
        if (result == -3)
        {
            SDL_Delay(16);
            return EngineResult::Continue;
        }
        if (result == -4)
        {
            SDL_Delay(16);
            krkrwgpu3::TVPRequestPresent();
            return EngineResult::Continue;
        }
        if (result < 0)
            return FailOutput("wgpu submit");
        if (!result)
            return RetryPresent("wgpu acquire");
        if (!lastPresent || previous != id)
            SDL_Log("KR wgpu submitted generation %llu", (unsigned long long)id);
        lastPresent = SDL_GetTicks();
    }
    else
#endif
#ifdef KR_ENABLE_VULKAN
    if (TVPSettings.renderer == "vulkan")
    {
        static Uint64 lastPresent = 0;
        if (deviceLost.load())
            return FailOutput("Vulkan device lost");
        if (!krkrwgpu3::TVPConsumePresentRequest() && lastPresent &&
            SDL_GetTicks()-lastPresent < 500)
        {
            SDL_Delay(1);
            return EngineResult::Continue;
        }
        if (!KR_SCENE_TIME(begin, krkrwgpu3::vk::Begin(RW, RH)))
            return RetryPresent("Vulkan begin");
        KR_SCENE_TIME(draw, krkrwgpu3::TVPRenderOnce(RW, RH));
        if (!KR_SCENE_TIME(present, krkrwgpu3::vk::Present()))
            return RetryPresent("Vulkan present");
        // SDL can accept the old swapchain submission and recreate it only on
        // the next acquire. Do not wait for the static 500 ms keepalive.
        lastPresent = SDL_GetTicks();
        static uint64_t primedGeneration = 0;
        if (resumed && primedGeneration != generation)
        {
            primedGeneration = generation;
            TVPRequestPresent();
            // Keep touch mapping invalid until the second acquire. Run the
            // next pass through all normal lifecycle and size checks.
            if (restore)
                return EngineResult::Continue;
        }
    }
    else
#endif
    if (gl)
    {
        static Uint64 perfPeriodStart = 0;
        static Uint64 lastGLPresent = 0;
        static Uint64 presentMs = 0;
        static Uint32 presents = 0;
        static Uint32 skippedPresents = 0;
        const Uint64 now = SDL_GetTicks();
        if (!perfPeriodStart)
            perfPeriodStart = now;

        const bool requested = krkrwgpu3::TVPConsumePresentRequest();
        const bool keepAliveDue = !lastGLPresent || now - lastGLPresent >= 500;
        if (!requested && !keepAliveDue)
        {
            ++skippedPresents;
            if (now - perfPeriodStart >= 1000)
            {
                TVPAddImportantLog(TJS_N("GLRender present: count=") + ttstr((tjs_int)presents) +
                                   TJS_N(" skip=") + ttstr((tjs_int)skippedPresents) +
                                   TJS_N(" time=") + ttstr((tjs_int)presentMs) + TJS_N("ms"));
                perfPeriodStart = now;
                presentMs = 0;
                presents = 0;
                skippedPresents = 0;
            }
            SDL_Delay(1);
            return EngineResult::Continue;
        }

        const Uint64 presentBegin = SDL_GetTicks();
        KR_SCENE_TIME(draw, krkrwgpu3::TVPRenderOnce(RW, RH));
        if (!KR_SCENE_TIME(present, SDL_GL_SwapWindow(krkrwgpu3::platform::Window())))
            return RetryPresent("SDL_GL_SwapWindow");
        lastGLPresent = SDL_GetTicks();
        presentMs += lastGLPresent - presentBegin;
        ++presents;
        if (SDL_GetTicks() - perfPeriodStart >= 1000)
        {
            TVPAddImportantLog(TJS_N("GLRender present: count=") + ttstr((tjs_int)presents) +
                               TJS_N(" skip=") + ttstr((tjs_int)skippedPresents) +
                               TJS_N(" time=") + ttstr((tjs_int)presentMs) + TJS_N("ms"));
            perfPeriodStart = SDL_GetTicks();
            presentMs = 0;
            presents = 0;
            skippedPresents = 0;
        }
    }
    else
    {
        static Uint64 perfPeriodStart = 0;
        static Uint64 lastSoftwarePresent = 0;
        static Uint64 presentMs = 0;
        static Uint32 presents = 0;
        static Uint32 skippedPresents = 0;
        const Uint64 now = SDL_GetTicks();
        if (!perfPeriodStart)
            perfPeriodStart = now;
        // Application::Run and event processing must continue at their normal
        // cadence, but an unchanged software frame has nothing to upload or
        // present.  Texture/layer/window changes explicitly request a frame.
        // Some legacy script/video paths change the final visible state without
        // touching a Layer texture or emitting an SDL event.  A sparse
        // keep-alive present recovers that state (and a lost SDL backbuffer)
        // without returning to the old every-iteration busy renderer.
        const bool requested = krkrwgpu3::TVPConsumePresentRequest();
        const bool keepAliveDue = !lastSoftwarePresent || now - lastSoftwarePresent >= 500;
        if (!requested && !keepAliveDue)
        {
            ++skippedPresents;
            if (now - perfPeriodStart >= 1000)
            {
                TVPAddImportantLog(TJS_N("SWRender present: count=") + ttstr((tjs_int)presents) +
                                   TJS_N(" skip=") + ttstr((tjs_int)skippedPresents) +
                                   TJS_N(" time=") + ttstr((tjs_int)presentMs) + TJS_N("ms"));
                perfPeriodStart = now;
                presentMs = 0;
                presents = 0;
                skippedPresents = 0;
            }
            // SDL's callback loop otherwise immediately re-enters AppIterate
            // and burns a full core while a visual-novel scene is static.
            // One millisecond keeps input/timer latency intact while yielding
            // the processor to audio and the operating system.
            SDL_Delay(1);
            return EngineResult::Continue;
        }
        const Uint64 presentBegin = SDL_GetTicks();
        // 合成器完成渲染并提交到原生软件输出
        KR_SCENE_TIME(draw, krkrwgpu3::TVPRenderOnce(RW, RH));
        if (!krkrwgpu3::software::LastPresentOK())
            return RetryPresent("native software present");
        lastSoftwarePresent = SDL_GetTicks();
        presentMs += SDL_GetTicks() - presentBegin;
        ++presents;
        if (SDL_GetTicks() - perfPeriodStart >= 1000)
        {
            TVPAddImportantLog(TJS_N("SWRender present: count=") + ttstr((tjs_int)presents) +
                               TJS_N(" skip=") + ttstr((tjs_int)skippedPresents) +
                               TJS_N(" time=") + ttstr((tjs_int)presentMs) + TJS_N("ms"));
            perfPeriodStart = SDL_GetTicks();
            presentMs = 0;
            presents = 0;
            skippedPresents = 0;
        }
    }
#ifdef KR_SCENE_TRACE
    if (generation != displayed.generation)
        kr_scene::FirstFrame(initial);
    kr_scene::Flush();
#endif
    displayed = {generation, size, drawable};
    if (auto sprite = KRKR_Get_Current_Sprite())
    {
        displayed.gameW = sprite->width;
        displayed.gameH = sprite->height;
        displayed.left = sprite->xPos;
        displayed.top = sprite->yPos;
        displayed.scale = sprite->scale;
    }
    if (failedPresents)
    {
        SDL_Log("Render present recovered after %u failed attempts", failedPresents);
        failedPresents = 0;
        retryPresentAt = 0;
    }
    return EngineResult::Continue;
#endif
}

SDL_AppResult SDL_Fail()
{
    SDL_LogError(SDL_LOG_CATEGORY_CUSTOM, "Error %s", SDL_GetError());
    return SDL_APP_FAILURE;
}

void krkrwgpu3::DestroyEngine()
{
    if (!videoReady)
        return;
    if (applicationEntered && ::Application)
    {
        try
        {
            ::Application->OnExit();
        }
        catch (...)
        {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Application cleanup failed");
        }
    }
    TVPSetRenderManager(nullptr);
    krkrwgpu3::TVPShutdownRenderBackend();
#ifdef KR_ENABLE_VULKAN
    if (TVPSettings.renderer == "vulkan")
        krkrwgpu3::vk::Close();
#endif
#ifdef KR_ENABLE_WGPU
    if (TVPSettings.renderer == "wgpu")
        wg::Close();
#endif
    if (TVPSettings.renderer == "opengl")
        krkrwgpu3::platform::DestroyGLContext();
    else
        krkrwgpu3::platform::DestroyRenderer();
    krkrwgpu3::platform::DestroyWindow();
    SDL_Log("KRKRWGPU3 quit successfully!");
    krkrwgpu3::platform::ShutdownPump();
    SDL_Quit();
}

int TVPDrawSceneOnce(int interval)
{
    static tjs_uint64 lastTick = TVPGetRoughTickCount();
    tjs_uint64 curTick = TVPGetRoughTickCount();
    int remain = interval - (curTick - lastTick);
    if (remain <= 0)
    {
        if (krkrwgpu3::HostTick() != krkrwgpu3::EngineResult::Continue)
        {
            ::Application->Terminate();
            return 0;
        }
        krkrwgpu3::EngineEvent event;
        for (;;)
        {
            const int polled = krkrwgpu3::platform::PollEvent(event);
            if (polled == 0)
                break;
            if (polled < 0 ||
                krkrwgpu3::HostEvent(event) != krkrwgpu3::EngineResult::Continue)
            {
                ::Application->Terminate();
                break;
            }
        }
        if (krkrwgpu3::SessionStopping())
            ::Application->Terminate();
        lastTick = curTick;
        return 0;
    }
    else
    {
        return remain;
    }
}
