#define SDL_MAIN_NOIMPL
#define SDL_MAIN_USE_CALLBACKS
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
#ifdef _KRKRSDL3_GL
#include "glad/glad.h"
#else
#include "glad/glad_egl.h"
#endif

#include <atomic>
#include <map>
#include <vector>

#include "EngineSession.h"
#include "SceneTrace.h"
#ifdef KR_ENABLE_WGPU
#include "wgpu/Output.h"
#endif
#include "OutputSnapshot.h"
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

static SDL_Window* tvp_window;
static SDL_Renderer* tvp_renderer = NULL;
static SDL_GLContext tvp_glContext = NULL;
static int winWidth = 1280, winHeight = 720;
static std::atomic<uint64_t> outputGeneration{1};
static krkrsdl3::OutputSnapshot displayed;

static bool QuerySize(krkrsdl3::OutputSize& size)
{
    return SDL_GetWindowSize(tvp_window, &size.logicalW, &size.logicalH) &&
           SDL_GetWindowSizeInPixels(tvp_window, &size.pixelsW, &size.pixelsH);
}

static bool MapFinger(float x, float y, int& px, int& py)
{
#ifdef KR_ENABLE_WGPU
    if (TVPSettings.renderer == "wgpu" && !krkrsdl3::wg::HasDisplayedSurface())
        return false;
#endif
    auto sprite = krkrsdl3::KRKR_Get_Current_Sprite();
    krkrsdl3::OutputSize current;
    return sprite && QuerySize(current) && current == displayed.size &&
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

static SDL_AppResult FailOutput(const char* stage)
{
    if (!outputFailed)
    {
        outputFailed = true;
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Render output unavailable: %s", stage);
        TVPShowSimpleMessageBox(TJS_N("Display output failed. Close the game and try again."),
                                TVPGetPackageVersionString());
    }
    return SDL_APP_FAILURE;
}

// Retry the same scene twice promptly, then allow time for Surface replacement.
// Count failed submissions, not time spent paused or waiting for a drawable.
static SDL_AppResult RetryPresent(const char* operation)
{
    if (++failedPresents == 1)
        SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Render present failed: %s", operation);
    if (failedPresents >= MAX_PRESENT_FAILURES)
        return FailOutput(operation);
    retryPresentAt = SDL_GetTicks() + (failedPresents < 3 ? 16 : 500);
    krkrsdl3::TVPRequestPresent();
    return SDL_APP_CONTINUE;
}

static bool applicationEntered = false;
static bool videoReady = false;
static bool presenting = false;

SDL_AppResult krkrsdl3::StartEngine(int argc, char* argv[])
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
        return SDL_APP_FAILURE;
    }
    SDL_Log("Rust scheduler ABI v%u probe passed", KR_RUST_ABI_VERSION);
#endif

    // exeName gameNamey args
    if (argc < 2)
    {
        SDL_Log("At least two parameters are required.");
        return SDL_APP_FAILURE;
    }

    // 参数解析
    if (!TVPParseArguments(argc, argv))
        return SDL_APP_FAILURE;

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO))
    { // for format converter
        SDL_Log("Fail to initialize SDL.");
        return SDL_APP_FAILURE;
    }

    // SDL_GetNumRenderDrivers is only reliable after SDL_INIT_VIDEO.
    videoReady = true;
    TVPSelectRenderer();

    // 窗口
    struct WindowProperties
    {
        SDL_PropertiesID id = SDL_CreateProperties();
        ~WindowProperties() { SDL_DestroyProperties(id); }
    } properties;
    const auto props = properties.id;
    if (!props)
        return SDL_APP_FAILURE;
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "TVP Engine");
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, SDL_WINDOWPOS_CENTERED);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, SDL_WINDOWPOS_CENTERED);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, winWidth);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, winHeight);
#ifdef KR_ENABLE_WGPU
    if (TVPSettings.renderer == "wgpu")
    {
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
        tvp_window = SDL_CreateWindowWithProperties(props);
        if (!tvp_window || !wg::Prepare(true))
        {
            const char* reason = !tvp_window ? "window create failed" : wg::LastError();
            if (!reason)
                reason = "unknown";
            SDL_Log("wgpu unavailable before startup, falling back to software: %s", reason);
            wg::Close();
            if (tvp_window)
                SDL_DestroyWindow(tvp_window);
            tvp_window = nullptr;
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
        tvp_window = SDL_CreateWindowWithProperties(props);
        tTJSVariant filter;
        bool cas = TVPGetCommandLine(TJS_N("-vkfilter"), &filter) && ttstr(filter) == TJS_N("cas");
        if (!krkrsdl3::vk::Open(tvp_window, cas))
        {
            SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Vulkan initialization failed, trying GLES: %s",
                        SDL_GetError());
            if (tvp_window)
                SDL_DestroyWindow(tvp_window);
            tvp_window = nullptr;
            TVPSettings.renderer = "opengl";
        }
    }
#endif
    if (TVPSettings.renderer == "opengl")
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    else if (!tvp_window)
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, SDL_WINDOW_RESIZABLE);
    if (!tvp_window)
        tvp_window = SDL_CreateWindowWithProperties(props);

    auto initSoftwareRenderer = [&]() -> bool {
        if (!tvp_window)
            return false;
        // SDL may still use a hardware presenter here, but Layer composition remains CPU based.
        tvp_renderer = SDL_CreateRenderer(tvp_window, NULL);
        if (!tvp_renderer)
        {
            SDL_Log("Failed to create software renderer: %s", SDL_GetError());
            return false;
        }
        SDL_SetRenderVSync(tvp_renderer, 1);
        SDL_Log("SWRender Backend: %s", SDL_GetRendererName(tvp_renderer));
        return true;
    };
    auto fallbackToSoftware = [&]() -> bool {
        SDL_Log("OpenGL unavailable; recreating the window with the software renderer");
        if (tvp_glContext)
        {
            SDL_GL_DestroyContext(tvp_glContext);
            tvp_glContext = NULL;
        }
        if (tvp_window)
        {
            SDL_DestroyWindow(tvp_window);
            tvp_window = NULL;
        }
        TVPSettings.renderer = "software";
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, SDL_WINDOW_RESIZABLE);
        tvp_window = SDL_CreateWindowWithProperties(props);
        return initSoftwareRenderer();
    };

    if (TVPSettings.renderer == "opengl")
    {
#ifdef _KRKRSDL3_GL
        // 使用opengl3.3
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#endif
        tvp_glContext = tvp_window ? SDL_GL_CreateContext(tvp_window) : NULL;
        bool glReady = tvp_glContext && SDL_GL_MakeCurrent(tvp_window, tvp_glContext);
        // 使用SDL3上下文
#ifdef _KRKRSDL3_GL
        if (glReady)
            glReady = gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress);
#else
        if (glReady)
            glReady = gladLoadEGLLoader((GLADloadproc)SDL_GL_GetProcAddress);
#endif
        if (glReady && !krkrsdl3::CheckWindowProgram())
        {
            SDL_SetError("GLES window shader unavailable");
            glReady = false;
        }
        if (!glReady)
        {
            SDL_Log("Failed to create or initialize the OpenGL context: %s", SDL_GetError());
            if (!fallbackToSoftware())
                return SDL_APP_FAILURE;
        }
        else
        {
            if (!SDL_GL_SetSwapInterval(1))
                SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "GLES swap interval unavailable");
            // GL相关信息初始化
            krkrsdl3::fetchGLInfo();
        }
    }
    else if (TVPSettings.renderer == "software")
    {
        if (!initSoftwareRenderer())
            return SDL_APP_FAILURE;
    }

    // 初始化时不显示
    SDL_HideWindow(tvp_window);


    // 启动游戏
    if (SessionStopping())
        return SDL_APP_SUCCESS;
    applicationEntered = true;
    if (!::Application->StartApplication())
    {
        SDL_Log("Game Start Failed.");
        return SDL_APP_FAILURE;
    }

    if (SessionStopping() || ::Application->StartupAborted())
        return SDL_APP_SUCCESS;
    SDL_ShowWindow(tvp_window);

    // 初始帧数
    return SDL_AppIterate(NULL);
}

// Android touch event handling.
enum TouchState
{
    STATE_IDLE,
    STATE_SINGLE_FINGER, // 单指状态（处理左键和移动）
    STATE_MULTI_FINGER,  // 多指状态（处理右键）
    STATE_MENU
};
struct Finger
{
    SDL_FingerID id;
    float x, y;           // 归一化坐标
    float startX, startY; // 按下时的位置
    Uint64 downTime;
    bool active;
    bool moved;

    Finger() : id(0), x(0), y(0), startX(0), startY(0), downTime(0), active(false), moved(false) {}
};
static TouchState _state;
static std::map<SDL_FingerID, Finger> fingers;
static float rightClickX, rightClickY;
static Uint64 rightClickStartTime;
static const Uint32 RIGHT_CLICK_CONFIRM_DELAY = 150;
void sendMouseEvent(int button, int eventType, float pX, float pY);
void sendMouseMotion(float pX, float pY);
void handleFingerDown(const SDL_TouchFingerEvent& e)
{
    Finger f;
    f.id = e.fingerID;
    f.x = f.startX = e.x;
    f.y = f.startY = e.y;
    f.downTime = SDL_GetTicks();
    f.active = true;
    f.moved = false;

    fingers[e.fingerID] = f;

    if (fingers.size() == 1)
    {
        // 单击->左键
        _state = STATE_SINGLE_FINGER;
    }
    else if (fingers.size() == 2)
    {
        // 双击->右键
        _state = STATE_MULTI_FINGER;
    }
    else
    {
        // 三击->菜单
        _state = STATE_MENU;
        int windowWidth, windowHeight;
        SDL_GetWindowSize(tvp_window, &windowWidth, &windowHeight);
        int pixelX = static_cast<int>(f.x * windowWidth);
        int pixelY = static_cast<int>(f.y * windowHeight);
        TVPInvokeMenu(pixelX, pixelY);
        fingers.clear();
        _state = STATE_IDLE;
    }
}
void handleFingerUp(const SDL_TouchFingerEvent& e)
{
    auto it = fingers.find(e.fingerID);
    if (it == fingers.end())
        return;

    const Finger f = it->second;
    fingers.erase(it);

    if (fingers.empty())
    {
        if (_state == STATE_SINGLE_FINGER)
        {
            if (!f.moved)
                sendMouseEvent(SDL_BUTTON_LEFT, SDL_EVENT_MOUSE_BUTTON_DOWN, f.x, f.y);
            sendMouseEvent(SDL_BUTTON_LEFT, SDL_EVENT_MOUSE_BUTTON_UP, f.x, f.y);
        }
        else if (_state == STATE_MULTI_FINGER)
        {
            if (!f.moved)
                sendMouseEvent(SDL_BUTTON_RIGHT, SDL_EVENT_MOUSE_BUTTON_DOWN, f.x, f.y);
            sendMouseEvent(SDL_BUTTON_RIGHT, SDL_EVENT_MOUSE_BUTTON_UP, f.x, f.y);
        }
        _state = STATE_IDLE;
    }
}
void handleFingerMotion(const SDL_TouchFingerEvent& e)
{
    auto it = fingers.find(e.fingerID);
    if (it == fingers.end())
        return;

    Finger& f = it->second;

    // 检查是否移动
    float dx = e.x - f.startX;
    float dy = e.y - f.startY;
    float moveDist = dx * dx + dy * dy;

    if (moveDist > 0.0001f)
    { // 移动阈值
        f.moved = true;
        f.x = e.x;
        f.y = e.y;

        if (_state == STATE_SINGLE_FINGER)
        {
            // 单指移动，发送鼠标移动
            sendMouseMotion(f.x, f.y);
        }
    }
}

void sendMouseEvent(int button, int eventType, float pX, float pY)
{
    int pixelX, pixelY;
    if (!MapFinger(pX, pY, pixelX, pixelY))
        return;

    tTVPMouseButton tmp = mbX1;
    switch (button)
    {
        case SDL_BUTTON_RIGHT:
            tmp = mbRight;
            break;
        case SDL_BUTTON_MIDDLE:
            tmp = mbMiddle;
            break;
        case SDL_BUTTON_LEFT:
            tmp = mbLeft;
            break;
        default:
            break;
    }

    if (tmp != mbX1)
    {
        if (eventType == SDL_EVENT_MOUSE_BUTTON_DOWN)
        {
            krkrsdl3::KRKR_Trig_MouseDown(tmp, pixelX, pixelY);
        }
        else if (eventType == SDL_EVENT_MOUSE_BUTTON_UP)
        {
            krkrsdl3::KRKR_Trig_MouseUp(tmp, pixelX,pixelY);
        }
    }
}
void sendMouseMotion(float pX, float pY)
{
    int pixelX, pixelY;
    if (!MapFinger(pX, pY, pixelX, pixelY))
        return;
    krkrsdl3::KRKR_Trig_MouseMove(pixelX,pixelY);
}

SDL_AppResult krkrsdl3::HandleEngineEvent(SDL_Event* event)
{
    switch (event->type)
    {
        // SDL restores the EGL binding before DID_ENTER_FOREGROUND. Lifecycle
        // callbacks may run off-thread, so leave all graphics work to AppIterate.
#ifdef KR_ENABLE_VULKAN
        case SDL_EVENT_RENDER_DEVICE_LOST:
        case SDL_EVENT_RENDER_DEVICE_RESET:
            deviceLost.store(true);
            break;
#endif
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            ++outputGeneration;
            break;
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
            inBackground.store(true);
            ++outputGeneration;
            break;
        case SDL_EVENT_DID_ENTER_FOREGROUND:
#ifdef KR_ENABLE_VULKAN
            resumeGeneration.store(outputGeneration.load());
#endif
            inBackground.store(false);
            break;
        // 退出
        case SDL_EVENT_QUIT:
        {
            tTJSNI_Window* tmpwind = TVPGetActiveWindow();
            if (!tmpwind)
                return SDL_APP_SUCCESS;
            tmpwind->Close();
            break;
        }
        // 键盘事件
        case SDL_EVENT_KEY_DOWN:
        {
#ifdef __ANDROID__
            TVPAddLog(ttstr(TJS_N("[diag] SDL key down key=")) +
                      ttstr((tjs_int)event->key.key) +
                      ttstr(TJS_N(" scancode=")) + ttstr((tjs_int)event->key.scancode) +
                      ttstr(TJS_N(" mod=")) + ttstr((tjs_int)event->key.mod));
#endif
            if (event->key.scancode == SDL_SCANCODE_F1)
            {
                int x = 0, y = 0;
                SDL_GetWindowPosition(tvp_window, &x, &y);
                TVPInvokeMenu(x, y);
                break;
            }

            krkrsdl3::KRKR_Trig_KeyDown(event->key.scancode);
            break;
        }
        case SDL_EVENT_KEY_UP:
        {
#ifdef __ANDROID__
            TVPAddLog(ttstr(TJS_N("[diag] SDL key up key=")) +
                      ttstr((tjs_int)event->key.key) +
                      ttstr(TJS_N(" scancode=")) + ttstr((tjs_int)event->key.scancode) +
                      ttstr(TJS_N(" mod=")) + ttstr((tjs_int)event->key.mod));
#endif
            krkrsdl3::KRKR_Trig_KeyUp(event->key.scancode);
            break;
        }
        // 文字输入
        case SDL_EVENT_TEXT_INPUT:
        {
            std::string data(event->text.text);
            krkrsdl3::KRKR_Trig_TextInput(data);
            break;
        }
        // 触屏事件
        case SDL_EVENT_FINGER_DOWN:
            handleFingerDown(event->tfinger);
            break;
        case SDL_EVENT_FINGER_UP:
            handleFingerUp(event->tfinger);
            break;
        case SDL_EVENT_FINGER_MOTION:
            handleFingerMotion(event->tfinger);
            break;
        default:
            break;
    }
    // A paused SDL renderer can lose its backbuffer when the Android surface
    // is exposed or focus/input changes.  Input must also be able to reveal a
    // script-side visual update that does not touch a Layer texture in the
    // same event turn.  Submit one frame for each SDL event; static idle still
    // remains throttled because no events means no request.
    if (event->type != SDL_EVENT_QUIT)
        krkrsdl3::TVPRequestPresent();
    return SDL_APP_CONTINUE;
}

SDL_AppResult krkrsdl3::TickEngine()
{
    if (outputFailed)
        return SDL_APP_FAILURE;
    // Let the normal termination path run even while presentation is suspended.
    if (::Application->IsTarminate())
    {
        KR_SCENE_TIME(run, ::Application->Run());
        return SDL_APP_SUCCESS;
    }
    if (presenting)
        return SDL_APP_CONTINUE;
    if (inBackground.load() || (retryPresentAt && SDL_GetTicks() < retryPresentAt))
    {
        SDL_Delay(8);
        return SDL_APP_CONTINUE;
    }

    const bool gl = TVPSettings.renderer == "opengl";
    // SDL on Android can replace a lost context on resume. Old texture names
    // cannot be reused in that context, even if the next swap would succeed.
    if (gl && SDL_GL_GetCurrentContext() != tvp_glContext)
        return FailOutput("GLES context changed");

    // Android may expose a portrait logical window with a landscape drawable.
    const auto generation = outputGeneration.load();
    const bool drawable = gl || TVPSettings.renderer == "vulkan" || TVPSettings.renderer == "wgpu";
    OutputSize size;
    if (!QuerySize(size))
        return RetryPresent("SDL window size");
    const int RW = drawable ? size.pixelsW : size.logicalW;
    const int RH = drawable ? size.pixelsH : size.logicalH;
    if (!size.Valid())
    {
        krkrsdl3::TVPRequestPresent();
        SDL_Delay(16);
        return SDL_APP_CONTINUE;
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
        return SDL_APP_CONTINUE;
#else
    constexpr bool restore = false;
#endif
    if (!failedPresents && !restore)
    {
        KR_SCENE_TIME(run, ::Application->Run());
        // Run may enter a nested modal event loop and lose the surface.
        if (outputFailed)
            return SDL_APP_FAILURE;
        if (SessionStopping() || inBackground.load() || failedPresents)
            return SDL_APP_CONTINUE;
        if (gl && SDL_GL_GetCurrentContext() != tvp_glContext)
            return FailOutput("GLES context changed");
    }
    OutputSize current;
    if (!QuerySize(current) || !(current == size) || generation != outputGeneration.load())
    {
        TVPRequestPresent();
        return SDL_APP_CONTINUE;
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
            return SDL_APP_CONTINUE;
        }
        TVPRenderOnce(RW, RH);
        const int result = wg::Present(id);
        if (result == -2)
            return SDL_APP_CONTINUE; // No game window yet. Continue script initialization.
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
        if (!krkrsdl3::TVPConsumePresentRequest() && lastPresent && SDL_GetTicks()-lastPresent < 500)
        {
            SDL_Delay(1);
            return SDL_APP_CONTINUE;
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
                return SDL_APP_CONTINUE;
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
            return SDL_APP_CONTINUE;
        }

        const Uint64 presentBegin = SDL_GetTicks();
        KR_SCENE_TIME(draw, krkrsdl3::TVPRenderOnce(RW, RH));
        if (!KR_SCENE_TIME(present, SDL_GL_SwapWindow(tvp_window)))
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
            return SDL_APP_CONTINUE;
        }
        const Uint64 presentBegin = SDL_GetTicks();
        // 写入缓冲区
        SDL_SetRenderDrawColor(tvp_renderer, 0, 0, 0, 0);
        SDL_RenderClear(tvp_renderer);
        // 合成器完成渲染
        KR_SCENE_TIME(draw, krkrsdl3::TVPRenderOnce(RW, RH));
        // 渲染
        if (!KR_SCENE_TIME(present, SDL_RenderPresent(tvp_renderer)))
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
    return SDL_APP_CONTINUE;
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
    {
        if (tvp_glContext)
        {
            SDL_GL_DestroyContext(tvp_glContext);
            tvp_glContext = NULL;
        }
    }
    else if (tvp_renderer)
    {
        SDL_DestroyRenderer(tvp_renderer);
        tvp_renderer = NULL;
    }
    if (tvp_window)
    {
        SDL_DestroyWindow(tvp_window);
        tvp_window = NULL;
    }
    SDL_Log("KRKRSDL3 quit successfully!");
    SDL_Quit();
}

void TVPSetWindowTitle(const char* title)
{
    SDL_SetWindowTitle(tvp_window, title);
}

std::string TVPGetWindowTitle()
{
    return SDL_GetWindowTitle(tvp_window);
}

void TVPSetWindowFullscreen(bool isFullscreen)
{
    SDL_SetWindowFullscreen(tvp_window, isFullscreen);
}

void TVPGetWindowSize(int* w, int* h)
{
    SDL_GetWindowSize(tvp_window, w, h);
}

void TVPSetWindowSize(int w, int h)
{
    SDL_SetWindowSize(tvp_window, w, h);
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

void TVPShowIME(int x, int y, int w, int h)
{
    SDL_StartTextInput(tvp_window);
}

void TVPHideIME()
{
    SDL_StopTextInput(tvp_window);
}

int TVPConvertKeyCodeToVKCode(int keyCode)
{
#define CASE(x) \
    case SDL_SCANCODE_##x: \
        return VK_##x

    SDL_Scancode tmp = (SDL_Scancode)keyCode;
    switch (tmp)
    {
        CASE(0);
        CASE(1);
        CASE(2);
        CASE(3);
        CASE(4);
        CASE(5);
        CASE(6);
        CASE(7);
        CASE(8);
        CASE(9);
        CASE(A);
        CASE(B);
        CASE(C);
        CASE(D);
        CASE(E);
        CASE(F);
        CASE(G);
        CASE(H);
        CASE(I);
        CASE(J);
        CASE(K);
        CASE(L);
        CASE(M);
        CASE(N);
        CASE(O);
        CASE(P);
        CASE(Q);
        CASE(R);
        CASE(S);
        CASE(T);
        CASE(U);
        CASE(V);
        CASE(W);
        CASE(X);
        CASE(Y);
        CASE(Z);
        CASE(F1);
        CASE(F2);
        CASE(F3);
        CASE(F4);
        CASE(F5);
        CASE(F6);
        CASE(F7);
        CASE(F8);
        CASE(F9);
        CASE(F10);
        CASE(F11);
        CASE(F12);
        CASE(PAUSE);
        CASE(ESCAPE);
        CASE(CANCEL);
        CASE(INSERT);
        CASE(HOME);
        CASE(DELETE);
        CASE(END);
        CASE(SPACE);
        case SDL_SCANCODE_PRINTSCREEN:
            return VK_PRINT;
            CASE(TAB);
            CASE(RETURN);
        case SDL_SCANCODE_SCROLLLOCK:
            return VK_SCROLL;
        case SDL_SCANCODE_SYSREQ:
            return VK_SNAPSHOT;
        case SDL_SCANCODE_BACKSPACE:
            return VK_BACK;
        case SDL_SCANCODE_CAPSLOCK:
            return VK_CAPITAL;
        case SDL_SCANCODE_LSHIFT:
            return VK_SHIFT; // LR the same
        case SDL_SCANCODE_RSHIFT:
            return VK_SHIFT;
        case SDL_SCANCODE_LCTRL:
            return VK_CONTROL; // LR the same
        case SDL_SCANCODE_RCTRL:
            return VK_CONTROL;
        case SDL_SCANCODE_LALT:
            return VK_MENU;
        case SDL_SCANCODE_RALT:
            return VK_MENU;
        case SDL_SCANCODE_MENU:
            return VK_APPS;
        case SDL_SCANCODE_PAGEUP:
            return VK_PRIOR;
        case SDL_SCANCODE_PAGEDOWN:
            return VK_NEXT;
        case SDL_SCANCODE_LEFT:
            return VK_LEFT;
        case SDL_SCANCODE_RIGHT:
            return VK_RIGHT;
        case SDL_SCANCODE_UP:
            return VK_UP;
        case SDL_SCANCODE_DOWN:
            return VK_DOWN;
        case SDL_SCANCODE_NUMLOCKCLEAR:
            return VK_NUMLOCK;
        case SDL_SCANCODE_KP_PLUS:
            return VK_ADD;
        case SDL_SCANCODE_KP_MINUS:
            return VK_SUBTRACT;
        case SDL_SCANCODE_KP_MULTIPLY:
            return VK_MULTIPLY;
        case SDL_SCANCODE_KP_DIVIDE:
            return VK_DIVIDE;
        case SDL_SCANCODE_KP_ENTER:
            return VK_RETURN;
        case SDL_SCANCODE_COMMA:
            return VK_OEM_COMMA;
        case SDL_SCANCODE_MINUS:
            return VK_OEM_MINUS;
        case SDL_SCANCODE_PERIOD:
            return VK_OEM_PERIOD;
        case SDL_SCANCODE_EQUALS:
            return VK_OEM_PLUS;
        case SDL_SCANCODE_SLASH:
            return VK_OEM_2;
        case SDL_SCANCODE_SEMICOLON:
            return VK_OEM_1;
        case SDL_SCANCODE_BACKSLASH:
            return VK_OEM_5;
        case SDL_SCANCODE_LEFTBRACKET:
            return VK_OEM_4;
        case SDL_SCANCODE_RIGHTBRACKET:
            return VK_OEM_6;
        case SDL_SCANCODE_MEDIA_PLAY:
            return VK_PLAY;
        default:
            return 0;
    }
}

std::vector<std::string> TVPListAllRenderBackend()
{
    ttstr log(TJS_N("Available Render:"));
    std::vector<std::string> backends;
    int count = SDL_GetNumRenderDrivers();
    for (int i = 0; i < count; i++)
    {
        const char* name = SDL_GetRenderDriver(i);
        if (name)
        {
            backends.push_back(name);
            log += " " + ttstr((const char*)name);
        }
    }
    TVPAddImportantLog(log);

    return backends;
}

void TVPCreateTextureBackend(TVPSprite& sp)
{
    sp.texture.swTexture = SDL_CreateTexture(tvp_renderer, SDL_PIXELFORMAT_ABGR8888,
                                             SDL_TEXTUREACCESS_STREAMING, sp.width, sp.height);
    SDL_BlendMode customBlendMode =
        SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE,                 // 源因子
                                   SDL_BLENDFACTOR_ZERO,                // 目标因子
                                   SDL_BLENDOPERATION_ADD,              // 混合操作
                                   SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, // 源因子（Alpha）
                                   SDL_BLENDFACTOR_SRC_ALPHA,           // 目标因子（Alpha）
                                   SDL_BLENDOPERATION_ADD               // 混合操作（Alpha）
        );
    SDL_SetTextureBlendMode((SDL_Texture*)sp.texture.swTexture, customBlendMode);
}

void TVPUpdateTextureBackend(TVPSprite* sp,
                             uint8_t* buff,
                             int updateX,
                             int updateY,
                             int updateWidth,
                             int updateHeight,
                             int pitch)
{
    SDL_Rect rect = {updateX, updateY, updateWidth, updateHeight};
    SDL_UpdateTexture((SDL_Texture*)sp->texture.swTexture, &rect, buff, pitch);
}

void TVPDestroyTextureBackend(TVPSprite* sp)
{
    SDL_DestroyTexture((SDL_Texture*)sp->texture.swTexture);
}

void TVPRenderTextureBackend(TVPSprite* sp, int posX, int posY, int width, int height)
{
    SDL_FRect rectBuff;
    rectBuff.x = posX;
    rectBuff.y = posY;
    rectBuff.w = width;
    rectBuff.h = height;
    SDL_RenderTexture(tvp_renderer, (SDL_Texture*)sp->texture.swTexture, NULL, &rectBuff);
}
