#include "tjsCommHead.h"

#include "sdl3_platform.h"
#include "PlatformView.h"
#include "TVPCompositor.h"
#include "TVPDebug.h"
#include "TVPSettings.h"
#include "tvpinputdefs.h"

#ifdef _KRKRSDL3_GL
#include "glad/glad.h"
#else
#include "glad/glad_egl.h"
#endif

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_video.h>

namespace
{
SDL_Window* tvp_window = NULL;
SDL_Renderer* tvp_renderer = NULL;
SDL_GLContext tvp_glContext = NULL;
int winWidth = 1280, winHeight = 720;
} // namespace

namespace krkrsdl3
{
namespace platform
{
WindowProperties::WindowProperties()
{
    id = SDL_CreateProperties();
    if (!id)
        return;
    SDL_SetStringProperty(id, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "TVP Engine");
    SDL_SetNumberProperty(id, SDL_PROP_WINDOW_CREATE_X_NUMBER, SDL_WINDOWPOS_CENTERED);
    SDL_SetNumberProperty(id, SDL_PROP_WINDOW_CREATE_Y_NUMBER, SDL_WINDOWPOS_CENTERED);
    SDL_SetNumberProperty(id, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, winWidth);
    SDL_SetNumberProperty(id, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, winHeight);
}

WindowProperties::~WindowProperties()
{
    SDL_DestroyProperties(id);
}

SDL_Window* Window()
{
    return tvp_window;
}

SDL_Renderer* Renderer()
{
    return tvp_renderer;
}

SDL_GLContext GLContext()
{
    return tvp_glContext;
}

bool QuerySize(OutputSize& size)
{
    return SDL_GetWindowSize(tvp_window, &size.logicalW, &size.logicalH) &&
           SDL_GetWindowSizeInPixels(tvp_window, &size.pixelsW, &size.pixelsH);
}

void CreateWindowWithProperties(SDL_PropertiesID props)
{
    tvp_window = SDL_CreateWindowWithProperties(props);
}

void DestroyWindow()
{
    if (tvp_window)
    {
        SDL_DestroyWindow(tvp_window);
        tvp_window = NULL;
    }
}

void HideWindow()
{
    SDL_HideWindow(tvp_window);
}

void ShowWindow()
{
    SDL_ShowWindow(tvp_window);
}

bool InitSoftwareRenderer()
{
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
}

bool InitOpenGL()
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
        return false;
    }
    if (!SDL_GL_SetSwapInterval(1))
        SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "GLES swap interval unavailable");
    // GL相关信息初始化
    krkrsdl3::fetchGLInfo();
    return true;
}

bool FallbackToSoftware(SDL_PropertiesID props)
{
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
    return InitSoftwareRenderer();
}

void DestroyGLContext()
{
    if (tvp_glContext)
    {
        SDL_GL_DestroyContext(tvp_glContext);
        tvp_glContext = NULL;
    }
}

void DestroyRenderer()
{
    if (tvp_renderer)
    {
        SDL_DestroyRenderer(tvp_renderer);
        tvp_renderer = NULL;
    }
}
} // namespace platform
} // namespace krkrsdl3

void TVPSetWindowTitle(const char* title)
{
    SDL_SetWindowTitle(krkrsdl3::platform::Window(), title);
}

std::string TVPGetWindowTitle()
{
    return SDL_GetWindowTitle(krkrsdl3::platform::Window());
}

void TVPSetWindowFullscreen(bool isFullscreen)
{
    SDL_SetWindowFullscreen(krkrsdl3::platform::Window(), isFullscreen);
}

void TVPGetWindowSize(int* w, int* h)
{
    SDL_GetWindowSize(krkrsdl3::platform::Window(), w, h);
}

void TVPSetWindowSize(int w, int h)
{
    SDL_SetWindowSize(krkrsdl3::platform::Window(), w, h);
}

void TVPShowIME(int x, int y, int w, int h)
{
    SDL_StartTextInput(krkrsdl3::platform::Window());
}

void TVPHideIME()
{
    SDL_StopTextInput(krkrsdl3::platform::Window());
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
    SDL_Renderer* renderer = krkrsdl3::platform::Renderer();
    sp.texture.swTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888,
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
    SDL_RenderTexture(krkrsdl3::platform::Renderer(), (SDL_Texture*)sp->texture.swTexture, NULL,
                      &rectBuff);
}
