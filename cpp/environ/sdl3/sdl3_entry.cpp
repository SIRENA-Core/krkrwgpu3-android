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
#include "sdl3_platform.h"
#include "SceneTrace.h"
#ifdef KR_ENABLE_WGPU
#include "wgpu/Output.h"
#endif
#include "TVPApplication.h"
#include "RenderManager.h"
#include "WindowIntf.h"
#include "Platform.h"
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

static_assert(static_cast<int>(krkrsdl3::EngineResult::Continue) ==
              static_cast<int>(SDL_APP_CONTINUE) &&
              static_cast<int>(krkrsdl3::EngineResult::Success) ==
              static_cast<int>(SDL_APP_SUCCESS) &&
              static_cast<int>(krkrsdl3::EngineResult::Failure) ==
              static_cast<int>(SDL_APP_FAILURE));

static std::atomic<uint64_t> outputGeneration{1};
static krkrsdl3::OutputSnapshot displayed;

static bool MapFinger(float x, float y, int& px, int& py)
{
#ifdef KR_ENABLE_WGPU
    if (TVPSettings.renderer == "wgpu" && !krkrsdl3::wg::HasDisplayedSurface())
        return false;
#endif
    auto sprite = krkrsdl3::KRKR_Get_Current_Sprite();
    krkrsdl3::OutputSize current;
    return sprite && krkrsdl3::platform::QuerySize(current) && current == displayed.size &&
           sprite->width == displayed.gameW && sprite->height == displayed.gameH &&
           sprite->scale == displayed.scale && sprite->xPos == displayed.left &&
           sprite->yPos == displayed.top && displayed.Map(outputGeneration.load(), x, y, px, py);
}

static std::atomic<bool> inBackground{false};
// Only the SDL render thread touches this state, including nested modal loops.
static constexpr unsigned int MAX_PRESENT_FAILURES = 9;
static unsigned int failedPresents = 0;
static Uint64 retryPresentAt = 0;
static bool outputFailed = false;

static krkrsdl3::EngineResult FailOutput(const char* stage)
{
    if (!outputFailed)
    {
        outputFailed = true;
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Render output unavailable: %s", stage);
        TVPShowSimpleMessageBox(TJS_N("Display output failed. Close the game and try again."),
                                TVPGetPackageVersionString());
    }
    return krkrsdl3::EngineResult::Failure;
}

// Retry the same scene twice promptly, then allow time for Surface replacement.
// Count failed submissions, not time spent paused or waiting for a drawable.
static krkrsdl3::EngineResult RetryPresent(const char* operation)
{
    if (++failedPresents == 1)
        SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Render present failed: %s", operation);
    if (failedPresents >= MAX_PRESENT_FAILURES)
        return FailOutput(operation);
    retryPresentAt = SDL_GetTicks() + (failedPresents < 3 ? 16 : 500);
    krkrsdl3::TVPRequestPresent();
    return krkrsdl3::EngineResult::Continue;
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
    return SDL_GetWindowSize(krkrsdl3::platform::Window(), &width, &height);
}

void HostOpenWindowMenu(void*)
{
    int x = 0, y = 0;
    SDL_GetWindowPosition(krkrsdl3::platform::Window(), &x, &y);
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

const krkrsdl3::EngineEventHost& EventHost()
{
    static const krkrsdl3::EngineEventHost host = [] {
        krkrsdl3::EngineEventHost value;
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

krkrsdl3::EngineResult krkrsdl3::StartEngine(int argc, char* argv[])
{
    inBackground.store(false);
    outputFailed = false;
    failedPresents = 0;
    retryPresentAt = 0;
#ifdef KR_ENABLE_RUST
    if (kr_rust_version() != KR_RUST_ABI_VERSION ||
        kr_rust_probe(KR_RUST_ABI_VERSION, 41, RustProbeIncrement) != 0)
    {
        SDL_Log("Rust scheduler ABI probe failed");
        return EngineResult::Failure;
    }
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

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO))
    { // for format converter
        SDL_Log("Fail to initialize SDL.");
        return EngineResult::Failure;
    }

    // SDL_GetNumRenderDrivers is only reliable after SDL_INIT_VIDEO.
    videoReady = true;
    TVPSelectRenderer();

    // 窗口
    krkrsdl3::platform::WindowProperties properties;
    const auto props = properties.Get();
    if (!props)
        return EngineResult::Failure;
#ifdef KR_ENABLE_WGPU
    if (TVPSettings.renderer == "wgpu")
    {
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
        krkrsdl3::platform::CreateWindowWithProperties(props);
        SDL_Window* window = krkrsdl3::platform::Window();
        if (!window || !wg::Prepare(true))
        {
            const char* reason = !window ? "window create failed" : wg::LastError();
            if (!reason)
                reason = "unknown";
            SDL_Log("wgpu unavailable before startup, falling back to software: %s", reason);
            wg::Close();
            if (window)
                krkrsdl3::platform::DestroyWindow();
            TVPSettings.renderer = "software";
        }
        else
            SDL_Log("KR wgpu ready: Vulkan");
    }
#endif
#ifdef KR_ENABLE_VULKAN
    if (TVPSettings.renderer == "vulkan")
    {
        deviceLost.store(false);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
        krkrsdl3::platform::CreateWindowWithProperties(props);
        tTJSVariant filter;
        bool cas = TVPGetCommandLine(TJS_N("-vkfilter"), &filter) && ttstr(filter) == TJS_N("cas");
        if (!krkrsdl3::vk::Open(krkrsdl3::platform::Window(), cas))
        {
            SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Vulkan initialization failed, trying GLES: %s",
                        SDL_GetError());
            krkrsdl3::platform::DestroyWindow();
            TVPSettings.renderer = "opengl";
        }
    }
#endif
    if (TVPSettings.renderer == "opengl")
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    else if (!krkrsdl3::platform::Window())
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, SDL_WINDOW_RESIZABLE);
    if (!krkrsdl3::platform::Window())
        krkrsdl3::platform::CreateWindowWithProperties(props);

    if (TVPSettings.renderer == "opengl")
    {
        if (!krkrsdl3::platform::InitOpenGL())
        {
            if (!krkrsdl3::platform::FallbackToSoftware(props))
                return EngineResult::Failure;
        }
    }
    else if (TVPSettings.renderer == "software")
    {
        if (!krkrsdl3::platform::InitSoftwareRenderer())
            return EngineResult::Failure;
    }

    // 初始化时不显示
    krkrsdl3::platform::HideWindow();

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
    krkrsdl3::platform::ShowWindow();

    // 初始帧数
    return static_cast<EngineResult>(SDL_AppIterate(NULL));
}

krkrsdl3::EngineResult krkrsdl3::HandleEngineEvent(const krkrsdl3::EngineEvent& event)
{
    return DispatchEngineEvent(event, EventHost());
}

krkrsdl3::EngineResult krkrsdl3::TickEngine()
{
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
    if (gl && SDL_GL_GetCurrentContext() != krkrsdl3::platform::GLContext())
        return FailOutput("GLES context changed");

    // Android may expose a portrait logical window with a landscape drawable.
    const auto generation = outputGeneration.load();
    const bool drawable = gl || TVPSettings.renderer == "vulkan" || TVPSettings.renderer == "wgpu";
    OutputSize size;
    if (!krkrsdl3::platform::QuerySize(size))
        return RetryPresent("SDL window size");
    const int RW = drawable ? size.pixelsW : size.logicalW;
    const int RH = drawable ? size.pixelsH : size.logicalH;
    if (!size.Valid())
    {
        krkrsdl3::TVPRequestPresent();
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
        if (gl && SDL_GL_GetCurrentContext() != krkrsdl3::platform::GLContext())
            return FailOutput("GLES context changed");
    }
    OutputSize current;
    if (!krkrsdl3::platform::QuerySize(current) || !(current == size) ||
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
        if (!krkrsdl3::TVPConsumePresentRequest() && lastPresent &&
            SDL_GetTicks()-lastPresent < 500)
        {
            SDL_Delay(1);
            return EngineResult::Continue;
        }
        if (!KR_SCENE_TIME(begin, krkrsdl3::vk::Begin(RW, RH)))
            return RetryPresent("Vulkan begin");
        KR_SCENE_TIME(draw, krkrsdl3::TVPRenderOnce(RW, RH));
        if (!KR_SCENE_TIME(present, krkrsdl3::vk::Present()))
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

        const bool requested = krkrsdl3::TVPConsumePresentRequest();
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
        KR_SCENE_TIME(draw, krkrsdl3::TVPRenderOnce(RW, RH));
        if (!KR_SCENE_TIME(present, SDL_GL_SwapWindow(krkrsdl3::platform::Window())))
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
        const bool requested = krkrsdl3::TVPConsumePresentRequest();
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
        SDL_Renderer* renderer = krkrsdl3::platform::Renderer();
        // 写入缓冲区
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
        SDL_RenderClear(renderer);
        // 合成器完成渲染
        KR_SCENE_TIME(draw, krkrsdl3::TVPRenderOnce(RW, RH));
        // 渲染
        if (!KR_SCENE_TIME(present, SDL_RenderPresent(renderer)))
            return RetryPresent("SDL_RenderPresent");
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
}

SDL_AppResult SDL_Fail()
{
    SDL_LogError(SDL_LOG_CATEGORY_CUSTOM, "Error %s", SDL_GetError());
    return SDL_APP_FAILURE;
}

void krkrsdl3::DestroyEngine()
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
    krkrsdl3::TVPShutdownRenderBackend();
#ifdef KR_ENABLE_VULKAN
    krkrsdl3::vk::Close();
#elif defined(KR_ENABLE_WGPU)
    wg::Close();
#endif
    if (TVPSettings.renderer == "opengl")
        krkrsdl3::platform::DestroyGLContext();
    else
        krkrsdl3::platform::DestroyRenderer();
    krkrsdl3::platform::DestroyWindow();
    SDL_Log("KRKRSDL3 quit successfully!");
    SDL_Quit();
}

int TVPDrawSceneOnce(int interval)
{
    static tjs_uint64 lastTick = TVPGetRoughTickCount();
    tjs_uint64 curTick = TVPGetRoughTickCount();
    int remain = interval - (curTick - lastTick);
    if (remain <= 0)
    {
        if (SDL_AppIterate(NULL) != SDL_APP_CONTINUE)
        {
            ::Application->Terminate();
            return 0;
        }
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            if (SDL_AppEvent(NULL, &event) != SDL_APP_CONTINUE)
            {
                ::Application->Terminate();
                break;
            }
        }
        lastTick = curTick;
        return 0;
    }
    else
    {
        return remain;
    }
}
