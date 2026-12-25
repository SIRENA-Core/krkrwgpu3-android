#include "tjsCommHead.h"

#ifdef _KRKRWGPU3_ANDROID
#include <android/log.h>
#endif

#include "TVPCompositor.h"
#include "SceneTrace.h"
#ifdef KR_ENABLE_WGPU
#include "wgpu/Output.h"
#include <unordered_map>
#endif
#include "krkrwgpu3_stage.h"
#ifdef KR_ENABLE_VULKAN
#include "vulkan/Presenter.h"
#include <unordered_map>
#endif

#if defined(KR_ENABLE_GL_RENDERER)
#include <GLES3/gl3.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <unordered_set>
#include "TVPDebug.h"
#include "Platform.h"
#include "PlatformSoftware.h"
#include "TVPSettings.h"

//---------------------------------------------------------------------------
// Windows Compositor
//---------------------------------------------------------------------------
static std::vector<TVPSprite*> renderTexture;

namespace krkrwgpu3
{
// SDL can deliver Android lifecycle events outside the render thread.
static std::atomic<bool> TVPPresentRequested{true};

// 预 present 钩子（Live2D 等插件在 KAG 本帧合成完毕后、上屏前叠加内容）
static TVPPrePresentHook TVPPrePresentHookFn = nullptr;
void TVPSetPrePresentHook(TVPPrePresentHook hook)
{
    TVPPrePresentHookFn = hook;
}
static TVPOverlayPresentHook TVPOverlayPresentHookFn = nullptr;
void TVPSetOverlayPresentHook(TVPOverlayPresentHook hook)
{
    TVPOverlayPresentHookFn = hook;
}
static TVPUnderlayPresentHook TVPUnderlayPresentHookFn = nullptr;
void TVPSetUnderlayPresentHook(TVPUnderlayPresentHook hook)
{
    TVPUnderlayPresentHookFn = hook;
}
// 本帧下层钩子是否真的绘制了内容（每帧由钩子重置/置位）
static bool TVPUnderlayPresented = false;
static bool emoteLayerUsed = false;
void TVPMarkEmoteLayer()
{
    emoteLayerUsed = true;
}
void TVPSetUnderlayPresented(bool presented)
{
    TVPUnderlayPresented = presented;
}
int g_l2dCompositeCount = 0; // Live2D 插件合成帧计数（诊断门控）
// Live2D 图层桥最近成功回填的时间戳（0=从未）：仅用于显示/诊断。
uint64_t g_l2dBridgeBlitTick = 0;
// 游戏最近一次驱动 Live2D 的时间戳（= 调用过 Live2DModel.render 或图层回填）。
// 这是"当前正处于动态 CG 场景"的最可靠信号：只有动态 CG 的绘制分支会调用它，
// 静态 CG / 普通对话不会；场景结束后 1.5s 内自然过期。
uint64_t g_l2dActiveTick = 0;

void TVPRequestPresent()
{
    TVPPresentRequested.store(true, std::memory_order_relaxed);
}

bool TVPConsumePresentRequest()
{
    return TVPPresentRequested.exchange(false, std::memory_order_relaxed);
}

// base
#if defined(KR_ENABLE_GL_RENDERER)
static std::unordered_set<std::string> sTVPGLExtensions;
static void GL_FetchInfo()
{
    const GLubyte* vendor = glGetString(GL_VENDOR);
    const GLubyte* renderer = glGetString(GL_RENDERER);
    const GLubyte* version = glGetString(GL_VERSION);
    const GLubyte* glslVersion = glGetString(GL_SHADING_LANGUAGE_VERSION);

    ttstr log(TJS_N("OpenGL Vendor: "));
    log += ttstr((const char*)vendor) + TJS_N(" / ") + ttstr((const char*)renderer);
    TVPAddImportantLog(log);
    log = TJS_N("OpenGL Version: ") + ttstr((const char*)version);
    TVPAddImportantLog(log);
    log = TJS_N("GLSL Version: ") + ttstr((const char*)glslVersion);
    TVPAddImportantLog(log);

    GLint numExtensions;
    glGetIntegerv(GL_NUM_EXTENSIONS, &numExtensions);
    log = TJS_N("OpenGL extensions (") + ttstr(numExtensions) + TJS_N("):");
    for (int i = 0; i < numExtensions; i++)
    {
        const GLubyte* ext = glGetStringi(GL_EXTENSIONS, i);
        sTVPGLExtensions.emplace(std::string((const char*)ext));
        log += " " + ttstr((const char*)ext);
    }
    TVPAddImportantLog(log);
}
bool checkGLExtension(const std::string& extname)
{
    return sTVPGLExtensions.find(extname) != sTVPGLExtensions.end();
}

// 全部都在这里搞定
static GLuint krkrwgpu3_program = 0, krkrwgpu3_vao = 0, krkrwgpu3_vbo = 0, krkrwgpu3_ebo = 0;
#if _KRKRWGPU3_GL
const char* vertexShaderSrc = R"(
#version 330 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec2 aTexCoord;
out vec2 TexCoord;

uniform vec2 windowSize;
uniform vec2 texture_Position;
uniform vec2 texture_Size;
uniform int flipV; // 1 = 采样时翻转 V（离屏 FBO 目标与 CPU 上传纹理的 V 方向相反）

void main()
{
    vec2 pixelPos = texture_Position + vec2(texture_Size.x * aPos.x, texture_Size.y * aPos.y);
    vec2 ndcPos = pixelPos * 2.0 - 1.0;

    gl_Position = vec4(ndcPos, 0.0, 1.0);
    TexCoord = (flipV == 1) ? vec2(aTexCoord.x, 1.0 - aTexCoord.y) : aTexCoord;
}
)";
const char* fragmentShaderSrc = R"(
#version 330 core
out vec4 FragColor;
in vec2 TexCoord;
uniform sampler2D texture1;
uniform int dialogAlpha; // 1 = 场景叠在模型上：alpha 取 max(rgb) 反推对话框不透明度

void main()
{
    vec4 c = texture(texture1, TexCoord);
    if (dialogAlpha == 1) {
        // 游戏提交的场景是「对话框 × alpha 压在纯黑占位区上」：c.rgb = a * color。
        // 对话框接近白色，故用 a ≈ max(rgb) 反推，得到正确的 alpha 合成
        // out = a*color + model*(1-a)，避免用 c.rgb 当不透明度导致的整体偏透。
        c.a = max(c.r, max(c.g, c.b));
    }
    FragColor = c;
}
)";
#else
const char* vertexShaderSrc = R"(#version 300 es
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec2 aTexCoord;
out vec2 TexCoord;

uniform vec2 windowSize;
uniform vec2 texture_Position;
uniform vec2 texture_Size;
uniform int flipV; // 1 = 采样时翻转 V（离屏 FBO 目标与 CPU 上传纹理的 V 方向相反）

void main()
{
    vec2 pixelPos = texture_Position + vec2(texture_Size.x * aPos.x, texture_Size.y * aPos.y);
    vec2 ndcPos = pixelPos * 2.0 - 1.0;

    gl_Position = vec4(ndcPos, 0.0, 1.0);
    TexCoord = (flipV == 1) ? vec2(aTexCoord.x, 1.0 - aTexCoord.y) : aTexCoord;
}
)";
const char* fragmentShaderSrc = R"(#version 300 es
precision mediump float;
out vec4 FragColor;
in vec2 TexCoord;
uniform sampler2D texture1;
uniform int dialogAlpha; // 1 = 场景叠在模型上：alpha 取 max(rgb) 反推对话框不透明度

void main()
{
    vec4 c = texture(texture1, TexCoord);
    if (dialogAlpha == 1) {
        // 游戏提交的场景是「对话框 × alpha 压在纯黑占位区上」：c.rgb = a * color。
        // 对话框接近白色，故用 a ≈ max(rgb) 反推，得到正确的 alpha 合成
        // out = a*color + model*(1-a)，避免用 c.rgb 当不透明度导致的整体偏透。
        c.a = max(c.r, max(c.g, c.b));
    }
    FragColor = c;
}
)";
#endif
GLuint compileShader(GLenum type, const char* src)
{
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint success = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success)
    {
        char log[512];
        glGetShaderInfoLog(shader, 512, nullptr, log);
        TVPConsoleLog("Shader compile error: %s", log);
    }
    return shader;
}
GLuint createProgram()
{
    GLuint vs = compileShader(GL_VERTEX_SHADER, vertexShaderSrc);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, fragmentShaderSrc);
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    GLint success = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &success);
    if (!success)
    {
        char log[512];
        glGetProgramInfoLog(prog, 512, nullptr, log);
        TVPConsoleLog("Program link error: %s", log);
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    if (!success)
    {
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

bool CheckWindowProgram()
{
    krkrwgpu3_program = createProgram();
    return krkrwgpu3_program != 0;
}
#else
bool CheckWindowProgram()
{
    return false;
}
#endif

namespace
{
thread_local KrStageHost stageHost{};
thread_local KrStageTarget stageTarget{};
thread_local bool stageBusy = false;
thread_local void* stageMain = nullptr;

class StageFrame
{
#if defined(KR_ENABLE_GL_RENDERER)
    bool owner = false;
    bool accepted = false;

public:
    StageFrame(int width, int height, bool gles)
    {
        if (!gles || !stageHost.begin || stageBusy)
            return;
        TVPSprite* sprite = KRKR_Get_Current_Sprite();
        const bool valid = sprite && sprite->texture.gpuTexture &&
                           sprite->width > 0 && sprite->height > 0;
        stageBusy = owner = true;
        KrStageTarget target{};
        if (!stageHost.begin(valid ? sprite->width : 0, valid ? sprite->height : 0,
                             width, height, &target))
            return;
        if (!valid || !target.framebuffer || target.width <= 0 || target.height <= 0 ||
            !glIsFramebuffer(target.framebuffer))
        {
            stageHost.finish(0);
            return;
        }
        stageMain = sprite->texture.swTexture;
        stageTarget = target;
        accepted = true;
    }

    void Finish(bool complete)
    {
        if (!owner)
            return;
        stageTarget = {};
        stageMain = nullptr;
        if (accepted)
            stageHost.finish(complete);
        stageBusy = owner = false;
    }

    ~StageFrame() { Finish(false); }
#else
public:
    StageFrame(int, int, bool) {}
    void Finish(bool) {}
#endif
};
} // namespace

extern "C" __attribute__((visibility("default")))
int32_t krkrwgpu3_register_stage(const KrStageHost* host)
{
    if (stageBusy)
        return 0;
    if (host && (stageHost.begin || host->version != KR_STAGE_V1 ||
                 host->size < sizeof(KrStageHost) || host->backend != KR_STAGE_GLES3 ||
                 host->capabilities != KR_STAGE_RGBA8 || !host->begin || !host->mapRect ||
                 !host->finish || !host->invalidate))
        return 0;
    stageHost = host ? *host : KrStageHost{};
    return 1;
}

#if defined(KR_ENABLE_GL_RENDERER)
static void BindWindowOutput(int width, int height)
{
    glBindFramebuffer(GL_FRAMEBUFFER, stageTarget.framebuffer);
    if (stageTarget.framebuffer)
    {
        width = stageTarget.width;
        height = stageTarget.height;
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    if (width > 0 && height > 0)
        glViewport(0, 0, width, height);
}

static void GL_BaseSet(int w, int h)
{
    BindWindowOutput(w, h);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glClear(GL_COLOR_BUFFER_BIT);
    if (krkrwgpu3_program == 0 || glIsProgram(krkrwgpu3_program) != GL_TRUE)
        krkrwgpu3_program = createProgram();
    if (!krkrwgpu3_vao)
    {
        glGenVertexArrays(1, &krkrwgpu3_vao);
        glGenBuffers(1, &krkrwgpu3_vbo);
        glGenBuffers(1, &krkrwgpu3_ebo);
        // VBO
        glBindVertexArray(krkrwgpu3_vao);
        glBindBuffer(GL_ARRAY_BUFFER, krkrwgpu3_vbo);
        // 顶点数据
        float vertices[] = {
            // 位置          // 纹理坐标
            0.0f, 0.0f, 0.0f, 0.0f, 1.0f, // 左下
            1.0f, 0.0f, 0.0f, 1.0f, 1.0f, // 右下
            1.0f, 1.0f, 0.0f, 1.0f, 0.0f, // 右上
            0.0f, 1.0f, 0.0f, 0.0f, 0.0f, // 左上
        };
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
        // EBO
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, krkrwgpu3_ebo);
        unsigned int indices[] = {
            0, 1, 2, // 第一个三角形
            2, 3, 0  // 第二个三角形
        };
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);

        // 位置属性
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(0);
        // 纹理坐标属性
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                              (void*)(3 * sizeof(float)));
        glEnableVertexAttribArray(1);
    }
    glUseProgram(krkrwgpu3_program);
    glBindVertexArray(krkrwgpu3_vao);
}
static void GL_BaseShutdown()
{
    if (krkrwgpu3_ebo)
    {
        glDeleteBuffers(1, &krkrwgpu3_ebo);
        krkrwgpu3_ebo = 0;
    }
    if (krkrwgpu3_vbo)
    {
        glDeleteBuffers(1, &krkrwgpu3_vbo);
        krkrwgpu3_vbo = 0;
    }
    if (krkrwgpu3_vao)
    {
        glDeleteVertexArrays(1, &krkrwgpu3_vao);
        krkrwgpu3_vao = 0;
    }
    if (krkrwgpu3_program)
    {
        glDeleteProgram(krkrwgpu3_program);
        krkrwgpu3_program = 0;
    }
}
static void GL_DrawTexture(TVPSprite* sp, int w, int h)
{
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)sp->texture.gpuTexture);
    glUniform1i(glGetUniformLocation(krkrwgpu3_program, "texture1"), 0);
    glUniform2f(glGetUniformLocation(krkrwgpu3_program, "windowSize"), w, h);
    float currScale = std::min(((float)w) / sp->width, ((float)h) / sp->height);
    sp->scale = currScale;
    float scaledW = currScale * sp->width;
    float scaledH = currScale * sp->height;
    float xPos = (w - scaledW) / 2.0;
    sp->xPos = xPos;
    float yPos = (h - scaledH) / 2.0;
    sp->yPos = yPos;
    glUniform2f(glGetUniformLocation(krkrwgpu3_program, "texture_Position"), xPos / w, yPos / h);
    glUniform2f(glGetUniformLocation(krkrwgpu3_program, "texture_Size"), scaledW / w, scaledH / h);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, 0);
}
#endif

class TVPSoftwareRenderBackend : public iTVPRenderBackend
{
    struct Target
    {
        std::vector<uint8_t> pixels;
        std::vector<uint8_t> stencil;
        int width = 0;
        int height = 0;
    };
    struct Texture
    {
        std::vector<uint8_t> pixels;
        int width = 0;
        int height = 0;
    };
    struct ColorRGBA
    {
        uint8_t r, g, b, a;
    };

    Target* CurrentTarget = nullptr;
    Target* MaskTarget = nullptr;
    bool MaskInverted = false;
    int BlendMode = 0;
    bool SkipDraw = false;
    float UniformColor[4] = {0, 0, 0, 0};
    int LayerMethod = 0;
    int LayerOpa8 = 255;
    float LayerColor[4] = {0, 0, 0, 0};
    // Motion pipeline state. ActiveMotionBlend < 0 means legacy DrawMesh blending
    // (SetBlendMode path); 0..5 selects iTVPRenderBackend::MotionBlendMode.
    int ActiveMotionBlend = -1;
    int AlphaTestThreshold = 0;
    // GL-matching stencil state applied to CurrentTarget in DrawMesh.
    bool StencilTest = false;
    bool StencilLequal = true; // true: LEQUAL (ref <= stencil), false: ALWAYS
    uint8_t StencilRef = 0;
    uint8_t StencilWriteMask = 0;
    bool StencilReplace = false; // REPLACE on pass when true, KEEP otherwise
    std::vector<Target*> Targets;
    std::vector<Texture*> Textures;
    std::vector<uint32_t> framePixels;
    std::vector<int> frameColumns;
    int frameW = 0;
    int frameH = 0;

    static uint8_t Clampf(float v)
    {
        if (v < 0)
            return 0;
        if (v > 255)
            return 255;
        return (uint8_t)v;
    }
    static uint8_t Roundf(float v)
    {
        if (v <= 0.0f)
            return 0;
        if (v >= 255.0f)
            return 255;
        return (uint8_t)(v + 0.5f);
    }
    // Motion (E-mote) reference blend modes from RenderManager_ogl.cpp
    // (AlphaBlend_color[_a], PsAdd/PsSub/PsMul/PsScreen_blend_color). `src` is
    // already modulated by colorModulation/opacity; `dst` is the destination pixel.
    static ColorRGBA BlendMotionPixels(ColorRGBA src, ColorRGBA dst, int mode)
    {
        const float sa = src.a / 255.0f;
        if (sa <= 0.0f)
            return dst;
        const float sr = src.r / 255.0f, sg = src.g / 255.0f, sb = src.b / 255.0f;
        const float da = dst.a / 255.0f;
        const float dr = dst.r / 255.0f, dg = dst.g / 255.0f, db = dst.b / 255.0f;
        float outR = dr, outG = dg, outB = db, outA = da;
        switch (mode)
        {
            case iTVPRenderBackend::MOTION_BLEND_ALPHA:
                // AlphaBlend_color_a: gl_FragColor = s;
                // blend RGB (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), A (ONE, ONE_MINUS_SRC_ALPHA)
                outR = sr * sa + dr * (1.0f - sa);
                outG = sg * sa + dg * (1.0f - sa);
                outB = sb * sa + db * (1.0f - sa);
                outA = sa + da * (1.0f - sa);
                break;
            case iTVPRenderBackend::MOTION_BLEND_ALPHA_ADD:
                // AlphaBlend_color: gl_FragColor = s;
                // blend RGB (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), A (ZERO, ONE)
                outR = sr * sa + dr * (1.0f - sa);
                outG = sg * sa + dg * (1.0f - sa);
                outB = sb * sa + db * (1.0f - sa);
                outA = da;
                break;
            case iTVPRenderBackend::MOTION_BLEND_PS_ADD:
                // PsAddBlend_color: d.rgb = mix(d.rgb, clamp(s.rgb + d.rgb, 0, 1), s.a)
                outR = dr + (std::min(std::max(sr + dr, 0.0f), 1.0f) - dr) * sa;
                outG = dg + (std::min(std::max(sg + dg, 0.0f), 1.0f) - dg) * sa;
                outB = db + (std::min(std::max(sb + db, 0.0f), 1.0f) - db) * sa;
                outA = da;
                break;
            case iTVPRenderBackend::MOTION_BLEND_PS_SUB:
                // PsSubBlend_color: d.rgb = mix(d.rgb, clamp(d.rgb + s.rgb - 1, 0, 1), s.a)
                outR = dr + (std::min(std::max(dr + sr - 1.0f, 0.0f), 1.0f) - dr) * sa;
                outG = dg + (std::min(std::max(dg + sg - 1.0f, 0.0f), 1.0f) - dg) * sa;
                outB = db + (std::min(std::max(db + sb - 1.0f, 0.0f), 1.0f) - db) * sa;
                outA = da;
                break;
            case iTVPRenderBackend::MOTION_BLEND_PS_MUL:
                // PsMulBlend_color: s.rgb = s.rgb * s.a + (1 - s.a);
                // blend RGB (ZERO, SRC_COLOR), A (ZERO, ONE) => dst.rgb * s.rgb, dst.a
                outR = dr * (sr * sa + (1.0f - sa));
                outG = dg * (sg * sa + (1.0f - sa));
                outB = db * (sb * sa + (1.0f - sa));
                outA = da;
                break;
            case iTVPRenderBackend::MOTION_BLEND_PS_SCREEN:
                // PsScreenBlend_color: s.rgb *= s.a;
                // blend RGB (ONE_MINUS_DST_COLOR, ONE), A (ZERO, ONE)
                // => out.rgb = s.rgb * s.a * (1 - d.rgb) + d.rgb
                outR = dr + sr * sa * (1.0f - dr);
                outG = dg + sg * sa * (1.0f - dg);
                outB = db + sb * sa * (1.0f - db);
                outA = da;
                break;
            default: // fallback to AlphaBlend_color_a
                outR = sr * sa + dr * (1.0f - sa);
                outG = sg * sa + dg * (1.0f - sa);
                outB = sb * sa + db * (1.0f - sa);
                outA = sa + da * (1.0f - sa);
                break;
        }
        return {Roundf(outR * 255.0f), Roundf(outG * 255.0f), Roundf(outB * 255.0f),
                Roundf(outA * 255.0f)};
    }
    static ColorRGBA BlendPixels(ColorRGBA src,
                                 ColorRGBA dst,
                                 int mode,
                                 float opa,
                                 ColorRGBA uniformColor)
    {
        float sa = src.a / 255.0f * opa;
        float da = dst.a / 255.0f;

        if (sa <= 0.001f)
            return dst;
        if (sa >= 0.999f && mode == 0)
            return src;

        if (mode == 21)
        {
            src = uniformColor;
            src.a = (uint8_t)(uniformColor.a * opa);
            sa = src.a / 255.0f;
        }
        float sr = src.r / 255.0f, sg = src.g / 255.0f, sb = src.b / 255.0f;
        float dr = dst.r / 255.0f, dg = dst.g / 255.0f, db = dst.b / 255.0f;
        // Live2D PMA 混合码：源色需预乘自身 alpha（纹理存直通色）
        if (mode == 30 || mode == 31 || mode == 32)
        {
            sr *= sa;
            sg *= sa;
            sb *= sa;
        }
        float outR = 0, outG = 0, outB = 0, outA = 0;

        switch (mode)
        {
            case 1:
            case 4:
                outR = sr * dr + dr;
                outG = sg * dg + dg;
                outB = sb * db + db;
                outA = da;
                break;
            // ---- Live2D 预乘语义（src 为预乘色；dst 亦为预乘存储）----
            case 30: // PMA normal: dst = src + dst*(1-src.a)
                outR = sr + dr * (1.0f - sa);
                outG = sg + dg * (1.0f - sa);
                outB = sb + db * (1.0f - sa);
                outA = sa + da * (1.0f - sa);
                break;
            case 31: // PMA add: dst += src（alpha 不累积，官方 SRC_ALPHA=0/DST_ALPHA=1）
                outR = sr + dr;
                outG = sg + dg;
                outB = sb + db;
                outA = da;
                break;
            case 32: // PMA multiply: dst.rgb = dst.rgb*src.rgb + dst.rgb*(1-src.a)
                outR = dr * sr + dr * (1.0f - sa);
                outG = dg * sg + dg * (1.0f - sa);
                outB = db * sb + db * (1.0f - sa);
                outA = da;
                break;
            case 3:
                outR = sr * sa + dr * (1 - sa);
                outG = sg * sa + dg * (1 - sg);
                outB = sb * sa + db * (1 - sb);
                outA = std::max(sa, da);
                break;
            case 6:
                return dst;
            case 0:
            default:
                outA = sa + da * (1.0f - sa);
                if (outA > 0.001f)
                {
                    outR = (sr * sa + dr * da * (1.0f - sa)) / outA;
                    outG = (sg * sa + dg * da * (1.0f - sa)) / outA;
                    outB = (sb * sa + db * da * (1.0f - sa)) / outA;
                }
                else
                {
                    outR = sr;
                    outG = sg;
                    outB = sb;
                }
                outA = sa + da;
                break;
        }

        return {Clampf(outR * 255), Clampf(outG * 255), Clampf(outB * 255), Clampf(outA * 255)};
    }
    // Each half-plane clips a row to a prefix or suffix. Keep the original
    // repeated float additions: closed-form intersections can move seam pixels.
    struct MeshEdge
    {
        float value, dx, dy;

        void Clip(int origin, int& left, int& right) const
        {
            float f = value;
            int x = origin;
            if (dx > 0)
            {
                while (x <= right && f < 0)
                {
                    f += dx;
                    ++x;
                }
                left = std::max(left, x);
            }
            else if (dx < 0)
            {
                while (x <= right && f >= 0)
                {
                    f += dx;
                    ++x;
                }
                right = x - 1;
            }
            else if (f < 0)
            {
                right = origin - 1;
            }
        }
    };

    std::vector<int> meshColumns;

    void DrawSeparableTriangle(ColorRGBA* dst, int width, const ColorRGBA* texture,
                               int texW, int texH, int minX, int maxX, int minY, int maxY,
                               float u, float v, float du, float dv, MeshEdge edges[3])
    {
        int left = minX, right = maxX;
        for (int i = 0; i < 3; ++i)
            if (edges[i].dy == 0)
                edges[i].Clip(minX, left, right);

        meshColumns.resize(maxX - minX + 1);
        for (int x = minX; x <= maxX; ++x, u += du)
            meshColumns[x - minX] = std::clamp(int(u * (texW - 1) + 0.5f), 0, texW - 1);

        for (int y = minY; y <= maxY; ++y, v += dv)
        {
            int first = left, last = right;
            for (int i = 0; i < 3; ++i)
            {
                if (edges[i].dy != 0)
                {
                    edges[i].Clip(minX, first, last);
                    edges[i].value += edges[i].dy;
                }
            }
            if (first > last)
                continue;
            const int ty = std::clamp(int(v * (texH - 1) + 0.5f), 0, texH - 1);
            const auto* src = texture + size_t(ty) * texW;
            auto* row = dst + size_t(y) * width;
            for (int x = first; x <= last; ++x)
            {
                const auto pixel = src[meshColumns[x - minX]];
                if (pixel.a == 255)
                    row[x] = pixel;
                else if (pixel.a != 0)
                    row[x] = BlendPixels(pixel, row[x], 0, 1.0f, {});
            }
        }
    }

    // Fast path for the motion AlphaBlend_color[_a] pair with identity
    // modulation/opacity and no mask/stencil/alpha-test. Integer math matches
    // BlendMotionPixels rounding (numerator / 255, half-up).
    inline void BlendMotionPixelFast(ColorRGBA src, ColorRGBA& dst, int mode)
    {
        const int a = src.a;
        if (a == 0)
            return;
        if (mode == iTVPRenderBackend::MOTION_BLEND_ALPHA)
        {
            if (a == 255)
            {
                dst = src;
                return;
            }
            const int inv = 255 - a;
            const int dr = dst.r, dg = dst.g, db = dst.b, da = dst.a;
            dst.r = (uint8_t)((src.r * a + dr * inv + 127) / 255);
            dst.g = (uint8_t)((src.g * a + dg * inv + 127) / 255);
            dst.b = (uint8_t)((src.b * a + db * inv + 127) / 255);
            dst.a = (uint8_t)((a * 255 + da * inv + 127) / 255);
        }
        else
        {
            if (a == 255)
            {
                dst.r = src.r;
                dst.g = src.g;
                dst.b = src.b;
                return;
            }
            const int inv = 255 - a;
            const int dr = dst.r, dg = dst.g, db = dst.b;
            dst.r = (uint8_t)((src.r * a + dr * inv + 127) / 255);
            dst.g = (uint8_t)((src.g * a + dg * inv + 127) / 255);
            dst.b = (uint8_t)((src.b * a + db * inv + 127) / 255);
        }
    }

    template <int Mode>
    inline void BlendMotionPixelFastT(ColorRGBA src, ColorRGBA& dst)
    {
        const int a = src.a;
        if (a == 0)
            return;
        if (a == 255)
        {
            if constexpr (Mode == iTVPRenderBackend::MOTION_BLEND_ALPHA)
                dst = src;
            else
            {
                dst.r = src.r;
                dst.g = src.g;
                dst.b = src.b;
            }
            return;
        }
        const int inv = 255 - a;
        const int dr = dst.r, dg = dst.g, db = dst.b;
        dst.r = (uint8_t)((src.r * a + dr * inv + 127) / 255);
        dst.g = (uint8_t)((src.g * a + dg * inv + 127) / 255);
        dst.b = (uint8_t)((src.b * a + db * inv + 127) / 255);
        if constexpr (Mode == iTVPRenderBackend::MOTION_BLEND_ALPHA)
            dst.a = (uint8_t)(a + (dst.a * inv + 127) / 255);
    }

    template <int Mode, bool ClampUV>
    inline void DrawMotionSpan(ColorRGBA* row, const ColorRGBA* texture,
                               int texW, int texH, int texW_1, int texH_1,
                               int pxBegin, int pxEnd,
                               float su, float sv, float dsu, float dsv)
    {
        if constexpr (!ClampUV)
        {
            for (int px = pxBegin; px <= pxEnd; ++px)
            {
                const int tx = (int)su;
                const int ty = (int)sv;
                BlendMotionPixelFastT<Mode>(
                    texture[(size_t)ty * texW + tx], row[px]);
                su += dsu;
                sv += dsv;
            }
        }
        else
        {
            for (int px = pxBegin; px <= pxEnd; ++px)
            {
                int tx = (int)su;
                int ty = (int)sv;
                tx = std::max(0, std::min(tx, texW_1));
                ty = std::max(0, std::min(ty, texH_1));
                BlendMotionPixelFastT<Mode>(
                    texture[(size_t)ty * texW + tx], row[px]);
                su += dsu;
                sv += dsv;
            }
        }
    }

    void DrawSeparableTriangleMotion(ColorRGBA* dst, int width, const ColorRGBA* texture,
                                     int texW, int texH, int minX, int maxX, int minY, int maxY,
                                     float u, float v, float du, float dv, MeshEdge edges[3],
                                     int mode)
    {
        int left = minX, right = maxX;
        for (int i = 0; i < 3; ++i)
            if (edges[i].dy == 0)
                edges[i].Clip(minX, left, right);

        meshColumns.resize(maxX - minX + 1);
        for (int x = minX; x <= maxX; ++x, u += du)
            meshColumns[x - minX] = std::clamp(int(u * (texW - 1) + 0.5f), 0, texW - 1);

        for (int y = minY; y <= maxY; ++y, v += dv)
        {
            int first = left, last = right;
            for (int i = 0; i < 3; ++i)
            {
                if (edges[i].dy != 0)
                {
                    edges[i].Clip(minX, first, last);
                    edges[i].value += edges[i].dy;
                }
            }
            if (first > last)
                continue;
            const int ty = std::clamp(int(v * (texH - 1) + 0.5f), 0, texH - 1);
            const auto* src = texture + size_t(ty) * texW;
            auto* row = dst + size_t(y) * width;
            for (int x = first; x <= last; ++x)
                BlendMotionPixelFast(src[meshColumns[x - minX]], row[x], mode);
        }
    }

    static uint8_t Sat8(int v)
    {
        return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v);
    }
    static int Lerp8(int dst, int src, int opa)
    {
        return dst + ((src - dst) * opa >> 8);
    }
    static uint32_t LayerBlendPixel(int method, uint32_t src, uint32_t dst, int opa8, uint32_t color)
    {
        int sr = (int)(src & 0xFF), sg = (int)((src >> 8) & 0xFF),
            sb = (int)((src >> 16) & 0xFF), sa = (int)((src >> 24) & 0xFF);
        int dr = (int)(dst & 0xFF), dg = (int)((dst >> 8) & 0xFF),
            db = (int)((dst >> 16) & 0xFF), da = (int)((dst >> 24) & 0xFF);

        switch (method)
        {
            case iTVPRenderBackend::LBM_COPY:
                return src;
            case iTVPRenderBackend::LBM_ALPHA:
            {
                int sopa = (sa * opa8) >> 8;
                return (uint32_t)Lerp8(dr, sr, sopa) | (uint32_t)Lerp8(dg, sg, sopa) << 8 |
                       (uint32_t)Lerp8(db, sb, sopa) << 16 |
                       (uint32_t)Lerp8(da, sa, sopa) << 24;
            }
            case iTVPRenderBackend::LBM_CONSTALPHA:
                return (uint32_t)Lerp8(dr, sr, opa8) | (uint32_t)Lerp8(dg, sg, opa8) << 8 |
                       (uint32_t)Lerp8(db, sb, opa8) << 16 |
                       (uint32_t)Lerp8(da, sa, opa8) << 24;
            case iTVPRenderBackend::LBM_ADD:
            {
                int s_r = (sr * opa8) >> 8, s_g = (sg * opa8) >> 8,
                    s_b = (sb * opa8) >> 8;
                return (uint32_t)Sat8(dr + s_r) | (uint32_t)Sat8(dg + s_g) << 8 |
                       (uint32_t)Sat8(db + s_b) << 16 | (uint32_t)da << 24;
            }
            case iTVPRenderBackend::LBM_SUB:
            {
                int s_r = 255 - ((255 - sr) * opa8 >> 8);
                int s_g = 255 - ((255 - sg) * opa8 >> 8);
                int s_b = 255 - ((255 - sb) * opa8 >> 8);
                return (uint32_t)Sat8(dr - s_r) | (uint32_t)Sat8(dg - s_g) << 8 |
                       (uint32_t)Sat8(db - s_b) << 16 | (uint32_t)Sat8(da - sa) << 24;
            }
            case iTVPRenderBackend::LBM_MUL:
            case iTVPRenderBackend::LBM_MUL_HDA:
            {
                int s_r = 255 - ((255 - sr) * opa8 >> 8);
                int s_g = 255 - ((255 - sg) * opa8 >> 8);
                int s_b = 255 - ((255 - sb) * opa8 >> 8);
                uint32_t rgb = (uint32_t)((dr * s_r) >> 8) |
                               (uint32_t)((dg * s_g) >> 8) << 8 |
                               (uint32_t)((db * s_b) >> 8) << 16;
                return method == iTVPRenderBackend::LBM_MUL_HDA ? rgb | (uint32_t)da << 24 : rgb;
            }
            case iTVPRenderBackend::LBM_FILL:
                return color;
            case iTVPRenderBackend::LBM_COPYCOLOR:
                return (dst & 0xff000000) | (src & 0x00ffffff);
            case iTVPRenderBackend::LBM_COPYOPAQUE:
                return src | 0xff000000;
            case iTVPRenderBackend::LBM_COPYMASK:
                return (dst & 0x00ffffff) | (src & 0xff000000);
            default:
                return src;
        }
    }
    Target* FindTarget(void* handle) const
    {
        for (auto* target : Targets)
        {
            if (target == handle)
                return target;
        }
        return nullptr;
    }
protected:
    Texture* FindTexture(void* handle) const
    {
        for (auto* texture : Textures)
        {
            if (texture == handle)
                return texture;
        }
        return nullptr;
    }
    struct PixelSource
    {
        const uint32_t* pixels = nullptr;
        int width = 0;
        int height = 0;
    };
    PixelSource FindPixelSource(void* handle) const
    {
        if (Texture* texture = FindTexture(handle))
        {
            if (texture->width > 0 && texture->height > 0 && !texture->pixels.empty())
                return {(const uint32_t*)texture->pixels.data(), texture->width, texture->height};
        }
        if (Target* target = FindTarget(handle))
        {
            if (target->width > 0 && target->height > 0 && !target->pixels.empty())
                return {(const uint32_t*)target->pixels.data(), target->width, target->height};
        }
        return {};
    }

public:
    ~TVPSoftwareRenderBackend() override
    {
        for (auto* target : Targets)
            delete target;
        for (auto* texture : Textures)
            delete texture;
    }
    const char* GetName() const override { return "software"; }
    void BeginFrame(int winWidth, int winHeight) override
    {
        frameW = winWidth > 0 ? winWidth : 0;
        frameH = winHeight > 0 ? winHeight : 0;
        if (frameW > 0 && frameH > 0)
            framePixels.assign((size_t)frameW * frameH, 0xFF000000u);
        else
            framePixels.clear();
    }
    void EndFrame() override
    {
        if (frameW > 0 && frameH > 0 && !framePixels.empty())
            krkrwgpu3::software::PresentFrame(reinterpret_cast<const uint8_t*>(framePixels.data()),
                                             frameW, frameH, frameW * 4);
    }
    void* CreateWindowTexture(int width, int height) override
    {
        return CreateTexture(width, height);
    }
    bool UpdateWindowTexture(void* handle,
                             const uint8_t* buff,
                             int width,
                             int height,
                             int pitch,
                             int updateX,
                             int updateY,
                             int updateWidth,
                             int updateHeight) override
    {
        (void)width;
        (void)height;
        Texture* texture = FindTexture(handle);
        if (!texture || !buff || updateX < 0 || updateY < 0 || updateWidth <= 0 ||
            updateHeight <= 0 || updateX > texture->width - updateWidth ||
            updateY > texture->height - updateHeight || pitch < updateWidth * 4)
            return false;
        uint8_t* dst = texture->pixels.data();
        const size_t dstPitch = (size_t)texture->width * 4;
        for (int i = 0; i < updateHeight; ++i)
        {
            std::memcpy(dst + (size_t)(updateY + i) * dstPitch + (size_t)updateX * 4,
                        buff + (size_t)i * pitch, (size_t)updateWidth * 4);
        }
        return true;
    }
    void DestroyWindowTexture(void* handle) override
    {
        DestroyTexture(handle);
    }
    void DrawWindowTexture(void* handle, float posX, float posY, float width, float height) override
    {
        const PixelSource src = FindPixelSource(handle);
        if (!src.pixels || frameW <= 0 || frameH <= 0 || framePixels.empty() || width <= 0.0f ||
            height <= 0.0f)
            return;
        const int dstW = (int)width;
        const int dstH = (int)height;
        if (dstW <= 0 || dstH <= 0)
            return;
        const int dstX = (int)posX;
        const int dstY = (int)posY;
        const int startX = std::max(0, dstX);
        const int startY = std::max(0, dstY);
        const int endX = std::min(frameW, dstX + dstW);
        const int endY = std::min(frameH, dstY + dstH);
        if (startX >= endX || startY >= endY)
            return;
        const bool sameSize = src.width == dstW && src.height == dstH;
        if (!sameSize)
        {
            frameColumns.resize(endX - startX);
            for (int x = startX; x < endX; ++x)
            {
                const int rel = x - dstX;
                frameColumns[x - startX] =
                    std::min(src.width - 1, (int)((int64_t)rel * src.width / dstW));
            }
        }
        for (int y = startY; y < endY; ++y)
        {
            const int relY = y - dstY;
            const int sy = sameSize
                               ? relY
                               : std::min(src.height - 1,
                                          (int)((int64_t)relY * src.height / dstH));
            const uint32_t* srcRow = src.pixels + (size_t)sy * src.width;
            uint32_t* dstRow = framePixels.data() + (size_t)y * frameW;
            for (int x = startX; x < endX; ++x)
            {
                const int sx = sameSize ? (x - dstX) : frameColumns[x - startX];
                // Match the previous SDL window-texture blend (source color
                // replaces destination); RGB-only scenes keep alpha 0.
                const uint32_t p = srcRow[sx];
                dstRow[x] = (p & 0x00FFFFFFu) | 0xFF000000u;
            }
        }
    }
    // 软件后端：扫像素统计场景贴图的 alpha 通道是否可用、是否含纯黑占位。
    // alpha 通道整片为 0 且颜色在 RGB 里时（本游戏实测形态），场景必须按
    // 「alpha ≈ max(rgb)」合成——这正是 DrawWindowTextureScreen 做的事。
    bool ProbeSceneTexture(void* handle, TVPSceneProbeStats& stats) override
    {
        stats = TVPSceneProbeStats();
        // handle 可能是 window texture 或 Target：软件后端两者都直接持有 CPU 像素。
        const PixelSource source = FindPixelSource(handle);
        if (!source.pixels)
            return false;
        const int w = source.width, h = source.height;
        const uint32_t* px = source.pixels;
        // 稀疏采样：每 16 行取一行，每 16 列取一列。
        // 纯黑判定 ≤4/255：CG 层的占位是游戏用 0xff000000 填出来的绝对黑，
        // 而美术的暗部（头发/阴影）几乎不会整片落在 0~4，据此区分。
        size_t clear = 0, opaque = 0, black = 0, colorOnly = 0, total = 0;
        uint64_t alphaSum = 0;
        for (int y = 0; y < h; y += 16)
        {
            const uint32_t* row = px + (size_t)y * w;
            for (int x = 0; x < w; x += 16)
            {
                const uint32_t p = row[x];
                const int a = (int)(p >> 24);
                const int r = (int)(p & 0xff), g = (int)((p >> 8) & 0xff),
                          b = (int)((p >> 16) & 0xff);
                const int mx = std::max(r, std::max(g, b));
                alphaSum += (uint64_t)a;
                if (a < 8)
                {
                    ++clear;
                    if (mx > 8)
                        ++colorOnly;
                }
                else if (a > 200)
                    ++opaque;
                if (a >= 8 && mx <= 4)
                    ++black;
                ++total;
            }
        }
        if (total == 0)
            return false;
        stats.clearRatio = (float)((double)clear / (double)total);
        stats.opaqueRatio = (float)((double)opaque / (double)total);
        stats.opaqueBlackRatio = (float)((double)black / (double)total);
        stats.colorOnlyRatio = (float)((double)colorOnly / (double)total);
        stats.meanAlpha = (float)((double)alphaSum / (double)total);
        return stats.opaqueBlackRatio > 0.25f;
    }
    // 软件后端：把场景贴图以「纯黑视为透明」的方式叠加到当前缓冲。
    // target 句柄（Live2D 模型层也是 target）在 SW 下按像素缓冲直接混合。
    // 软件后端：场景贴图以「滤色(screen)」叠加到当前缓冲：
    //   dst = src + dst*(1-src)
    // 游戏给我们的场景已把半透明对话框压在纯黑背景上（纯黑=CG 占位区），
    // screen 合成下纯黑处完全露出模型，半透明对话框按自身亮度保留底下的 CG。
    void DrawWindowTextureScreen(void* handle, float posX, float posY, float width,
                                     float height) override
    {
        if (width <= 0 || height <= 0)
            return;
        if (Target* src = FindTarget(handle))
        {
            if (CurrentTarget)
            {
                const int sw = src->width, sh = src->height;
                const int dw = CurrentTarget->width, dh = CurrentTarget->height;
                uint32_t* dst = (uint32_t*)CurrentTarget->pixels.data();
                const uint32_t* s = (const uint32_t*)src->pixels.data();
                const int x0 = (int)posX, y0 = (int)posY;
                for (int y = 0; y < (int)height; ++y)
                {
                    const int dy = y0 + y;
                    if (dy < 0 || dy >= dh)
                        continue;
                    const int sy = (int)((float)y * sh / height);
                    if (sy < 0 || sy >= sh)
                        continue;
                    for (int x = 0; x < (int)width; ++x)
                    {
                        const int dx = x0 + x;
                        if (dx < 0 || dx >= dw)
                            continue;
                        const int sx = (int)((float)x * sw / width);
                        if (sx < 0 || sx >= sw)
                            continue;
                        const uint32_t p = s[(size_t)sy * sw + sx];
                        const int sr = (int)(p & 0xff), sg = (int)((p >> 8) & 0xff),
                                  sb = (int)((p >> 16) & 0xff);
                        // 场景是「元素 × alpha 压在纯黑占位区上」：rgb = a*color。
                        // 取 a ≈ max(rgb) 反推不透明度，再做标准 alpha 合成
                        // out = src.rgb + dst*(1-a)：纯黑占位区露出模型，对话框与原始设计一致。
                        int a = sr;
                        if (sg > a) a = sg;
                        if (sb > a) a = sb;
                        uint32_t& d = dst[(size_t)dy * dw + dx];
                        const int dr = (int)(d & 0xff), dg = (int)((d >> 8) & 0xff),
                                  db = (int)((d >> 16) & 0xff);
                        int nr = sr + dr * (255 - a) / 255;
                        int ng = sg + dg * (255 - a) / 255;
                        int nb = sb + db * (255 - a) / 255;
                        if (nr > 255) nr = 255;
                        if (ng > 255) ng = 255;
                        if (nb > 255) nb = 255;
                        d = (uint32_t)nr | ((uint32_t)ng << 8) | ((uint32_t)nb << 16) |
                            (d & 0xff000000u);
                    }
                }
                return;
            }
        }
        const PixelSource src = FindPixelSource(handle);
        if (!src.pixels || frameW <= 0 || frameH <= 0 || framePixels.empty())
            return;
        const int dstW = (int)width;
        const int dstH = (int)height;
        if (dstW <= 0 || dstH <= 0)
            return;
        const int dstX = (int)posX;
        const int dstY = (int)posY;
        const int startX = std::max(0, dstX);
        const int startY = std::max(0, dstY);
        const int endX = std::min(frameW, dstX + dstW);
        const int endY = std::min(frameH, dstY + dstH);
        if (startX >= endX || startY >= endY)
            return;
        const bool sameSize = src.width == dstW && src.height == dstH;
        if (!sameSize)
        {
            frameColumns.resize(endX - startX);
            for (int x = startX; x < endX; ++x)
            {
                const int rel = x - dstX;
                frameColumns[x - startX] =
                    std::min(src.width - 1, (int)((int64_t)rel * src.width / dstW));
            }
        }
        for (int y = startY; y < endY; ++y)
        {
            const int relY = y - dstY;
            const int sy = sameSize
                               ? relY
                               : std::min(src.height - 1,
                                          (int)((int64_t)relY * src.height / dstH));
            const uint32_t* srcRow = src.pixels + (size_t)sy * src.width;
            uint32_t* dstRow = framePixels.data() + (size_t)y * frameW;
            for (int x = startX; x < endX; ++x)
            {
                const int sx = sameSize ? (x - dstX) : frameColumns[x - startX];
                const uint32_t p = srcRow[sx];
                const int sr = (int)(p & 0xff), sg = (int)((p >> 8) & 0xff),
                          sb = (int)((p >> 16) & 0xff);
                // 场景贴图按「alpha ≈ max(rgb)」键控，screen 合成到 CPU 帧缓冲。
                int a = sr;
                if (sg > a) a = sg;
                if (sb > a) a = sb;
                const uint32_t d = dstRow[x];
                const int dr = (int)(d & 0xff), dg = (int)((d >> 8) & 0xff),
                          db = (int)((d >> 16) & 0xff);
                int nr = sr + dr * (255 - a) / 255;
                int ng = sg + dg * (255 - a) / 255;
                int nb = sb + db * (255 - a) / 255;
                if (nr > 255) nr = 255;
                if (ng > 255) ng = 255;
                if (nb > 255) nb = 255;
                dstRow[x] = (uint32_t)nr | ((uint32_t)ng << 8) | ((uint32_t)nb << 16) |
                            0xFF000000u;
            }
        }
    }
    void* CreateTarget(int width, int height) override
    {
        if (width <= 0 || height <= 0)
            return nullptr;
        auto* target = new Target();
        target->width = width;
        target->height = height;
        target->pixels.resize((size_t)width * height * 4, 0);
        target->stencil.assign((size_t)width * height, 0);
        Targets.push_back(target);
        return target;
    }
    void DestroyTarget(void* handle) override
    {
        Target* target = FindTarget(handle);
        if (!target)
            return;
        if (CurrentTarget == target)
            CurrentTarget = nullptr;
        if (MaskTarget == target)
            MaskTarget = nullptr;
        Targets.erase(std::remove(Targets.begin(), Targets.end(), target), Targets.end());
        delete target;
    }
    void SetTarget(void* handle) override
    {
        CurrentTarget = FindTarget(handle);
    }
    void ClearTarget(bool clearColor) override
    {
        if (CurrentTarget && clearColor)
            std::memset(CurrentTarget->pixels.data(), 0, CurrentTarget->pixels.size());
    }
    uint8_t* LockTarget(void* handle, int& pitch) override
    {
        Target* target = FindTarget(handle);
        if (!target)
            return nullptr;
        pitch = target->width * 4;
        return target->pixels.data();
    }
    void UnlockTarget(void* handle) override {}
    void* GetTargetTexture(void* handle) override
    {
        return FindTarget(handle) ? handle : nullptr;
    }
    bool UpdateTargetTexture(void* handle,
                             const uint8_t* pixels,
                             int width,
                             int height,
                             int pitch) override
    {
        Target* target = FindTarget(handle);
        if (!target || !pixels || width <= 0 || height <= 0 || pitch <= 0)
            return false;
        const int copyWidth = std::min(width, target->width);
        const int copyHeight = std::min(height, target->height);
        if (copyWidth <= 0 || copyHeight <= 0 || pitch / 4 < copyWidth)
            return false;
        for (int y = 0; y < copyHeight; y++)
        {
            std::memcpy(target->pixels.data() + (size_t)y * target->width * 4,
                        pixels + (size_t)y * pitch, (size_t)copyWidth * 4);
        }
        return true;
    }
    void* CreateTexture(int width, int height) override
    {
        if (width <= 0 || height <= 0)
            return nullptr;
        auto* texture = new Texture();
        texture->width = width;
        texture->height = height;
        texture->pixels.resize((size_t)width * height * 4, 0);
        Textures.push_back(texture);
        return texture;
    }
    bool UpdateTexture(void* handle, const uint8_t* pixels, int width, int height, int pitch) override
    {
        Texture* texture = FindTexture(handle);
        if (!texture || !pixels || width <= 0 || height <= 0 || pitch <= 0)
            return false;
        const int copyWidth = std::min(width, texture->width);
        const int copyHeight = std::min(height, texture->height);
        if (copyWidth <= 0 || copyHeight <= 0 || pitch / 4 < copyWidth)
            return false;
        for (int y = 0; y < copyHeight; y++)
        {
            std::memcpy(texture->pixels.data() + (size_t)y * texture->width * 4,
                        pixels + (size_t)y * pitch, (size_t)copyWidth * 4);
        }
        return true;
    }
    void DestroyTexture(void* handle) override
    {
        Texture* texture = FindTexture(handle);
        if (!texture)
            return;
        Textures.erase(std::remove(Textures.begin(), Textures.end(), texture), Textures.end());
        delete texture;
    }
    void SetMask(void* handle) override
    {
        MaskTarget = FindTarget(handle);
    }
    void SetMaskInverted(bool inverted) override
    {
        MaskInverted = inverted;
    }
    void SetBlendMode(int mode, const float* uniformColor = nullptr) override
    {
        BlendMode = mode;
        SkipDraw = (mode == 6);
        ActiveMotionBlend = -1; // legacy blend code path disables motion blending
        if (mode == 21 && uniformColor)
            std::memcpy(UniformColor, uniformColor, sizeof(UniformColor));
    }
    bool SupportsMotionPipeline() const override { return true; }
    void BeginStencil(void* handle) override
    {
        Target* target = FindTarget(handle);
        if (target && target->stencil.size() == (size_t)target->width * target->height)
            std::fill(target->stencil.begin(), target->stencil.end(), (uint8_t)0);
        // Mirrors beginStencil_guess: clear stencil, disable GL_STENCIL_TEST.
        StencilTest = false;
        StencilLequal = true;
        StencilRef = 0;
        StencilWriteMask = 0;
        StencilReplace = false;
    }
    void SetStencil(unsigned char maskRef, unsigned char writeRef) override
    {
        // Mirrors applyStencilState_guess(maskRef, writeRef) / GL state.
        if (writeRef != 0)
        {
            StencilTest = true;
            StencilLequal = true;
            StencilRef = writeRef;
            if (maskRef != 0)
            {
                StencilWriteMask = maskRef;
                StencilReplace = true;
            }
            else
            {
                StencilWriteMask = 0;
                StencilReplace = false;
            }
        }
        else if (maskRef != 0)
        {
            StencilTest = true;
            StencilLequal = false; // GL_ALWAYS
            StencilRef = maskRef;
            StencilWriteMask = maskRef;
            StencilReplace = true;
        }
        else
        {
            StencilTest = false;
            StencilWriteMask = 0;
            StencilReplace = false;
        }
    }
    void EndStencil() override
    {
        StencilTest = false;
        StencilWriteMask = 0;
        StencilReplace = false;
    }
    void SetMotionBlend(int mode) override
    {
        if (mode < 0)
            ActiveMotionBlend = -1;
        else if (mode <= iTVPRenderBackend::MOTION_BLEND_PS_SCREEN)
            ActiveMotionBlend = mode;
        else
            ActiveMotionBlend = iTVPRenderBackend::MOTION_BLEND_ALPHA;
    }
    void SetAlphaTest(int threshold) override
    {
        AlphaTestThreshold = threshold > 0 ? threshold : 0;
    }
#ifdef KR_MESH_REFERENCE
#include "mesh_reference.inc"
#endif
    void DrawMesh(const float* vertices,
                  int vertexCount,
                  const uint16_t* indices,
                  int indexCount,
                  void* handle,
                  float opacity,
                  const float* colorModulation = nullptr) override
    {
#ifdef KR_SCENE_TRACE
        kr_scene::Timer timer{kr_scene::stats.mesh};
#endif
        if ((SkipDraw && ActiveMotionBlend < 0) || !CurrentTarget || !vertices || !indices ||
            vertexCount <= 0 || indexCount <= 0)
            return;
        Texture* texture = FindTexture(handle);
        Target* targetAsTexture = texture ? nullptr : FindTarget(handle);
        if (!texture && !targetAsTexture)
            return;

#ifdef KR_MESH_REFERENCE
        // Run the original on identical input, including target-as-texture aliases.
        auto expected = CurrentTarget->pixels;
        ReferenceMesh(vertices, vertexCount, indices, indexCount, handle, opacity, colorModulation);
        expected.swap(CurrentTarget->pixels);
#endif
        const int width = CurrentTarget->width;
        const int height = CurrentTarget->height;
        uint32_t* dst = (uint32_t*)CurrentTarget->pixels.data();
        const uint32_t* maskBase = MaskTarget ? (const uint32_t*)MaskTarget->pixels.data() : nullptr;
        const ColorRGBA* texData = (const ColorRGBA*)(texture ? texture->pixels.data()
                                                              : targetAsTexture->pixels.data());
        const int texW = texture ? texture->width : targetAsTexture->width;
        const int texH = texture ? texture->height : targetAsTexture->height;
        if (!texData)
            return;
        ColorRGBA uniformColor = {(uint8_t)(UniformColor[0] * 255),
                                  (uint8_t)(UniformColor[1] * 255),
                                  (uint8_t)(UniformColor[2] * 255),
                                  (uint8_t)(UniformColor[3] * 255)};
        const float whiteModulation[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        const float* modulation = colorModulation ? colorModulation : whiteModulation;
        const bool motionActive = ActiveMotionBlend >= 0;
        const bool stencilActive = StencilTest;
        uint8_t* const stencilBase =
            stencilActive && CurrentTarget->stencil.size() == (size_t)width * height
                ? CurrentTarget->stencil.data()
                : nullptr;
        const bool useStencil = stencilBase != nullptr;
        const int alphaTest = AlphaTestThreshold;

        const bool plain = !maskBase && !useStencil && alphaTest <= 0 && !motionActive &&
                           BlendMode == 0 && opacity == 1.0f && modulation[0] == 1 &&
                           modulation[1] == 1 && modulation[2] == 1 && modulation[3] == 1 &&
                           targetAsTexture != CurrentTarget;
        const bool motionFast = !maskBase && !useStencil && alphaTest <= 0 && motionActive &&
                                opacity == 1.0f && modulation[0] == 1 &&
                                modulation[1] == 1 && modulation[2] == 1 &&
                                modulation[3] == 1 && targetAsTexture != CurrentTarget &&
                                (ActiveMotionBlend == iTVPRenderBackend::MOTION_BLEND_ALPHA ||
                                 ActiveMotionBlend == iTVPRenderBackend::MOTION_BLEND_ALPHA_ADD);

        for (int idx = 0; idx + 2 < indexCount; idx += 3)
        {
            uint16_t i0 = indices[idx];
            uint16_t i1 = indices[idx + 1];
            uint16_t i2 = indices[idx + 2];
            if (i0 >= (uint16_t)vertexCount || i1 >= (uint16_t)vertexCount ||
                i2 >= (uint16_t)vertexCount)
                continue;
            const float* v0 = vertices + (size_t)i0 * 4;
            const float* v1 = vertices + (size_t)i1 * 4;
            const float* v2 = vertices + (size_t)i2 * 4;
            float x0 = (v0[0] + 1.0f) * 0.5f * width;
            float y0 = (v0[1] + 1.0f) * 0.5f * height;
            float x1 = (v1[0] + 1.0f) * 0.5f * width;
            float y1 = (v1[1] + 1.0f) * 0.5f * height;
            float x2 = (v2[0] + 1.0f) * 0.5f * width;
            float y2 = (v2[1] + 1.0f) * 0.5f * height;

            int minX = (int)std::max(0.0f, std::min(x0, std::min(x1, x2)));
            int maxX = (int)std::min((float)width - 1, std::max(x0, std::max(x1, x2)));
            int minY = (int)std::max(0.0f, std::min(y0, std::min(y1, y2)));
            int maxY = (int)std::min((float)height - 1, std::max(y0, std::max(y1, y2)));
            if (minX > maxX || minY > maxY)
                continue;

            float a01 = y0 - y1, b01 = x1 - x0, c01 = x0 * y1 - x1 * y0;
            float a12 = y1 - y2, b12 = x2 - x1, c12 = x1 * y2 - x2 * y1;
            float a20 = y2 - y0, b20 = x0 - x2, c20 = x2 * y0 - x0 * y2;
            float area = a12 * x0 + b12 * y0 + c12;
            if (std::abs(area) < 1e-6f)
                continue;
            float invArea = 1.0f / area;
            bool ccw = area > 0;

            float A_u = v0[2] * a12 + v1[2] * a20 + v2[2] * a01;
            float B_u = v0[2] * b12 + v1[2] * b20 + v2[2] * b01;
            float A_v = v0[3] * a12 + v1[3] * a20 + v2[3] * a01;
            float B_v = v0[3] * b12 + v1[3] * b20 + v2[3] * b01;
            float tu0 =
                (A_u * minX + B_u * minY + (v0[2] * c12 + v1[2] * c20 + v2[2] * c01)) *
                invArea;
            float tv0 =
                (A_v * minX + B_v * minY + (v0[3] * c12 + v1[3] * c20 + v2[3] * c01)) *
                invArea;
            float du_dx = A_u * invArea, dv_dx = A_v * invArea;
            float du_dy = B_u * invArea, dv_dy = B_v * invArea;

            float f01 = a01 * minX + b01 * minY + c01;
            float f12 = a12 * minX + b12 * minY + c12;
            float f20 = a20 * minX + b20 * minY + c20;
            float df01_dx = a01, df12_dx = a12, df20_dx = a20;
            float df01_dy = b01, df12_dy = b12, df20_dy = b20;
            const int texW_1 = texW - 1;
            const int texH_1 = texH - 1;

            if ((plain || motionFast) && du_dy == 0 && dv_dx == 0 &&
                maxX - minX >= 32 && maxY - minY >= 8)
            {
                const float sign = ccw ? 1.0f : -1.0f;
                MeshEdge edges[] = {{sign * f01, sign * a01, sign * b01},
                                    {sign * f12, sign * a12, sign * b12},
                                    {sign * f20, sign * a20, sign * b20}};
                if (plain)
                    DrawSeparableTriangle(reinterpret_cast<ColorRGBA*>(dst), width, texData,
                                          texW, texH, minX, maxX, minY, maxY,
                                          tu0, tv0, du_dx, dv_dy, edges);
                else
                    DrawSeparableTriangleMotion(reinterpret_cast<ColorRGBA*>(dst), width,
                                                 texData, texW, texH, minX, maxX,
                                                 minY, maxY, tu0, tv0, du_dx, dv_dy,
                                                 edges, ActiveMotionBlend);
                continue;
            }

            if (motionFast)
            {
                const int mode = ActiveMotionBlend;
                const float sign = ccw ? 1.0f : -1.0f;
                const float sx0 = sign * df01_dx;
                const float sx1 = sign * df12_dx;
                const float sx2 = sign * df20_dx;
                const float inv0 = sx0 != 0.0f ? 1.0f / sx0 : 0.0f;
                const float inv1 = sx1 != 0.0f ? 1.0f / sx1 : 0.0f;
                const float inv2 = sx2 != 0.0f ? 1.0f / sx2 : 0.0f;
                const int spanWidth = maxX - minX;
                for (int py = minY; py <= maxY; py++)
                {
                    const float g0 = sign * f01;
                    const float g1 = sign * f12;
                    const float g2 = sign * f20;
                    float lo = 0.0f;
                    float hi = (float)spanWidth;
                    if (sx0 > 0)
                    {
                        const float t = -g0 * inv0;
                        if (t > lo) lo = t;
                    }
                    else if (sx0 < 0)
                    {
                        const float t = -g0 * inv0;
                        if (t < hi) hi = t;
                    }
                    else if (g0 < 0)
                        lo = hi + 1.0f;
                    if (sx1 > 0)
                    {
                        const float t = -g1 * inv1;
                        if (t > lo) lo = t;
                    }
                    else if (sx1 < 0)
                    {
                        const float t = -g1 * inv1;
                        if (t < hi) hi = t;
                    }
                    else if (g1 < 0)
                        lo = hi + 1.0f;
                    if (sx2 > 0)
                    {
                        const float t = -g2 * inv2;
                        if (t > lo) lo = t;
                    }
                    else if (sx2 < 0)
                    {
                        const float t = -g2 * inv2;
                        if (t < hi) hi = t;
                    }
                    else if (g2 < 0)
                        lo = hi + 1.0f;
                    if (lo <= hi)
                    {
                        int firstT = (int)std::ceil(lo);
                        int lastT = (int)std::floor(hi);
                        if (firstT < 0) firstT = 0;
                        if (lastT > spanWidth) lastT = spanWidth;
                        auto insideAt = [&](int t) {
                            const float ft = (float)t;
                            return (g0 + sx0 * ft) >= 0.0f &&
                                   (g1 + sx1 * ft) >= 0.0f &&
                                   (g2 + sx2 * ft) >= 0.0f;
                        };
                        while (firstT <= lastT && !insideAt(firstT))
                            ++firstT;
                        while (firstT > 0 && insideAt(firstT - 1))
                            --firstT;
                        while (lastT >= firstT && !insideAt(lastT))
                            --lastT;
                        while (lastT + 1 <= spanWidth && insideAt(lastT + 1))
                            ++lastT;
                        if (firstT <= lastT)
                        {
                            const int span = lastT - firstT + 1;
                            const int pxBegin = minX + firstT;
                            const int pxEnd = minX + lastT;
                            const float tu = tu0 + du_dx * (float)firstT;
                            const float tv = tv0 + dv_dx * (float)firstT;
                            const float su = tu * (float)texW_1 + 0.5f;
                            const float sv = tv * (float)texH_1 + 0.5f;
                            const float dsu = du_dx * (float)texW_1;
                            const float dsv = dv_dx * (float)texH_1;
                            const float suEnd = su + dsu * (float)(span - 1);
                            const float svEnd = sv + dsv * (float)(span - 1);
                            const bool safeUV =
                                su >= 0.0f && suEnd >= 0.0f &&
                                su <= (float)texW - 0.25f &&
                                suEnd <= (float)texW - 0.25f &&
                                sv >= 0.0f && svEnd >= 0.0f &&
                                sv <= (float)texH - 0.25f &&
                                svEnd <= (float)texH - 0.25f;
                            ColorRGBA* row =
                                reinterpret_cast<ColorRGBA*>(dst + (size_t)py * width);
                            if (mode == iTVPRenderBackend::MOTION_BLEND_ALPHA)
                            {
                                if (safeUV)
                                    DrawMotionSpan<
                                        iTVPRenderBackend::MOTION_BLEND_ALPHA, false>(
                                        row, texData, texW, texH, texW_1, texH_1,
                                        pxBegin, pxEnd, su, sv, dsu, dsv);
                                else
                                    DrawMotionSpan<
                                        iTVPRenderBackend::MOTION_BLEND_ALPHA, true>(
                                        row, texData, texW, texH, texW_1, texH_1,
                                        pxBegin, pxEnd, su, sv, dsu, dsv);
                            }
                            else
                            {
                                if (safeUV)
                                    DrawMotionSpan<
                                        iTVPRenderBackend::MOTION_BLEND_ALPHA_ADD, false>(
                                        row, texData, texW, texH, texW_1, texH_1,
                                        pxBegin, pxEnd, su, sv, dsu, dsv);
                                else
                                    DrawMotionSpan<
                                        iTVPRenderBackend::MOTION_BLEND_ALPHA_ADD, true>(
                                        row, texData, texW, texH, texW_1, texH_1,
                                        pxBegin, pxEnd, su, sv, dsu, dsv);
                            }
                        }
                    }
                    f01 += df01_dy;
                    f12 += df12_dy;
                    f20 += df20_dy;
                    tu0 += du_dy;
                    tv0 += dv_dy;
                }
                continue;
            }

            for (int py = minY; py <= maxY; py++)
            {
                float f01_row = f01, f12_row = f12, f20_row = f20;
                float tu_row = tu0, tv_row = tv0;
                ColorRGBA* row = (ColorRGBA*)(dst + (size_t)py * width);
                const uint32_t* maskRow = maskBase ? maskBase + (size_t)py * width : nullptr;

                for (int px = minX; px <= maxX; px++)
                {
                    bool inside = ccw ? (f01_row >= 0 && f12_row >= 0 && f20_row >= 0)
                                      : (f01_row <= 0 && f12_row <= 0 && f20_row <= 0);
                    if (inside)
                    {
                        int tx = (int)(tu_row * texW_1 + 0.5f);
                        int ty = (int)(tv_row * texH_1 + 0.5f);
                        tx = std::max(0, std::min(tx, texW_1));
                        ty = std::max(0, std::min(ty, texH_1));
                        float maskValue = 1.0f;
                        if (maskRow)
                        {
                            maskValue = (float)((maskRow[px] >> 24) & 0xFF) / 255.0f;
                            if (MaskInverted)
                                maskValue = 1.0f - maskValue;
                        }
                        if (maskValue > 0.0f)
                        {
                            const ColorRGBA texel = texData[(size_t)ty * texW + tx];
                            bool keep = true;
                            if (alphaTest > 0)
                            {
                                // Reference: s *= color; if (s.a < alpha_threshold) discard;
                                // alpha_threshold is threshold / 255 in normalized units,
                                // so compare the 0..255-scaled modulated alpha directly.
                                const float modulatedAlpha =
                                    (float)texel.a * modulation[3] * opacity;
                                if (modulatedAlpha < (float)alphaTest)
                                    keep = false;
                            }
                            if (keep && useStencil)
                            {
                                uint8_t& st = stencilBase[(size_t)py * width + px];
                                const bool pass =
                                    !StencilLequal || (unsigned)StencilRef <= (unsigned)st;
                                if (!pass)
                                    keep = false;
                                else if (StencilReplace)
                                    st = (uint8_t)((st & ~StencilWriteMask) |
                                                   (StencilRef & StencilWriteMask));
                            }
                            if (keep)
                            {
                                if (motionFast)
                                {
                                    BlendMotionPixelFast(texel, row[px], ActiveMotionBlend);
                                }
                                else
                                {
                                    ColorRGBA src = texel;
                                    if (maskRow)
                                    {
                                        src.r = static_cast<uint8_t>(src.r * maskValue + 0.5f);
                                        src.g = static_cast<uint8_t>(src.g * maskValue + 0.5f);
                                        src.b = static_cast<uint8_t>(src.b * maskValue + 0.5f);
                                        src.a = static_cast<uint8_t>(src.a * maskValue + 0.5f);
                                    }
                                    src.r = static_cast<uint8_t>(src.r * modulation[0] + 0.5f);
                                    src.g = static_cast<uint8_t>(src.g * modulation[1] + 0.5f);
                                    src.b = static_cast<uint8_t>(src.b * modulation[2] + 0.5f);
                                    src.a = static_cast<uint8_t>(src.a * modulation[3] + 0.5f);
                                    if (motionActive)
                                    {
                                        if (opacity != 1.0f)
                                            src.a = static_cast<uint8_t>(src.a * opacity + 0.5f);
                                        row[px] = BlendMotionPixels(src, row[px],
                                                                    ActiveMotionBlend);
                                    }
                                    else
                                        row[px] = BlendPixels(src, row[px], BlendMode, opacity,
                                                              uniformColor);
                                }
                            }
                        }
                    }
                    f01_row += df01_dx;
                    f12_row += df12_dx;
                    f20_row += df20_dx;
                    tu_row += du_dx;
                    tv_row += dv_dx;
                }
                f01 += df01_dy;
                f12 += df12_dy;
                f20 += df20_dy;
                tu0 += du_dy;
                tv0 += dv_dy;
            }
        }
#ifdef KR_MESH_REFERENCE
        static uint64_t checked = 0, different = 0;
        if (expected != CurrentTarget->pixels)
            ++different;
        if (++checked % 64 == 0 || different)
            __android_log_print(ANDROID_LOG_INFO, "KRMesh", "checked=%llu different=%llu",
                                (unsigned long long)checked, (unsigned long long)different);
#endif
    }
    void LayerSetBlend(int method, float opacity, const float* uniformColor = nullptr) override
    {
        LayerMethod = method;
        int opa8 = (int)(opacity * 255.0f + 0.5f);
        LayerOpa8 = std::max(0, std::min(255, opa8));
        if (uniformColor)
            std::memcpy(LayerColor, uniformColor, sizeof(LayerColor));
    }
    void LayerDrawRect(void* handle,
                       float x,
                       float y,
                       float w,
                       float h,
                       float u0 = 0.0f,
                       float v0 = 0.0f,
                       float u1 = 1.0f,
                       float v1 = 1.0f) override
    {
#ifdef KR_SCENE_TRACE
        kr_scene::Timer timer{kr_scene::stats.rect};
#endif
        if (!CurrentTarget || w <= 0.0f || h <= 0.0f)
            return;
        Texture* texture = FindTexture(handle);
        Target* targetAsTexture = texture ? nullptr : FindTarget(handle);
        if (!texture && !targetAsTexture)
            return;

        const uint32_t* texData =
            (const uint32_t*)(texture ? texture->pixels.data() : targetAsTexture->pixels.data());
        const int texW = texture ? texture->width : targetAsTexture->width;
        const int texH = texture ? texture->height : targetAsTexture->height;
        if (!texData || texW <= 0 || texH <= 0)
            return;

        const int width = CurrentTarget->width;
        const int height = CurrentTarget->height;
        uint32_t* dst = (uint32_t*)CurrentTarget->pixels.data();
        int x0 = std::max(0, (int)std::floor(x));
        int y0 = std::max(0, (int)std::floor(y));
        int x1 = std::min(width, (int)std::ceil(x + w));
        int y1 = std::min(height, (int)std::ceil(y + h));
        if (x0 >= x1 || y0 >= y1)
            return;

        const int texW_1 = texW - 1;
        const int texH_1 = texH - 1;
        const uint32_t fillColor = ((uint32_t)(LayerColor[3] * 255.0f + 0.5f) << 24) |
                                   ((uint32_t)(LayerColor[2] * 255.0f + 0.5f) << 16) |
                                   ((uint32_t)(LayerColor[1] * 255.0f + 0.5f) << 8) |
                                   ((uint32_t)(LayerColor[0] * 255.0f + 0.5f));
        if (LayerMethod == iTVPRenderBackend::LBM_FILL)
        {
            for (int py = y0; py < y1; py++)
                std::fill_n(dst + (size_t)py * width + x0, x1 - x0, fillColor);
            return;
        }

        for (int py = y0; py < y1; py++)
        {
            float ty = ((float)py - y + 0.5f) / h;
            int sy = (int)((v0 + (v1 - v0) * ty) * texH_1 + 0.5f);
            sy = std::max(0, std::min(sy, texH_1));
            uint32_t* row = dst + (size_t)py * width;
            const uint32_t* texRow = texData + (size_t)sy * texW;
            for (int px = x0; px < x1; px++)
            {
                float tx = ((float)px - x + 0.5f) / w;
                int sx = (int)((u0 + (u1 - u0) * tx) * texW_1 + 0.5f);
                sx = std::max(0, std::min(sx, texW_1));
                row[px] = LayerBlendPixel(LayerMethod, texRow[sx], row[px], LayerOpa8, fillColor);
            }
        }
    }
};

#if defined(KR_ENABLE_GL_RENDERER)
#if _KRKRWGPU3_GL
static const char* meshVertexShaderSrc = R"(
#version 330 core
layout (location = 0) in vec2 aPos;
layout (location = 1) in vec2 aTexCoord;
out vec2 texCoord;

void main()
{
    gl_Position = vec4(aPos.xy, 0.0, 1.0);
    texCoord = aTexCoord;
}
)";
static const char* meshFragmentShaderSrc = R"(
#version 330 core
out vec4 FragColor;
in vec2 texCoord;
uniform sampler2D texture1;
uniform bool enableMask;
uniform vec2 viewportSize;
uniform sampler2D maskTexture;
uniform float opa;
uniform bool enableColor;
uniform vec4 uniformColor;
uniform vec4 colorModulation;
void main()
{
    vec4 maskColor = vec4(1.0f);
    if (enableMask) {
        vec2 normalizedCoord = gl_FragCoord.xy / viewportSize;
        maskColor = texture(maskTexture, normalizedCoord);
    }

    vec4 color = texture(texture1, texCoord);
    if (enableMask)
    {
        // Live2D 遮罩：**必须按覆盖率相乘**，不能用二值 discard。
        // 本后端的遮罩缓冲约定：清成透明(0) → 用 alpha 混合叠加遮罩绘制体，
        // 于是 alpha 通道就是覆盖率（0=不遮挡，1=完全可见）。
        // 旧实现用 `if (alpha < 0.5) discard`：遮罩绘制体在 Live2D 里常是
        // 边缘渐变的软遮罩（本模型 d146/d155 的纹理 alpha 均值仅 76/68），
        // 二值判断会把渐变区整块切掉——舌/口内就是这样消失的。
        // 官方 Cubism 的语义等价形式：maskVal = (1 - maskBuffer) 相乘。
        float maskVal = maskColor.a;
        if (maskInverted) maskVal = 1.0 - maskVal;
        color *= maskVal;
    }
    {
        if(enableColor)
        {
            color = vec4(uniformColor.xyz, uniformColor.a * color.a);
        }
        color *= colorModulation;
        color.a = color.a * opa;
        if (premultiply) {
            color.rgb *= color.a;
        }
        FragColor = vec4(color.rgba);
    }
}
)";
#else
static const char* meshVertexShaderSrc = R"(#version 100
attribute vec2 aPos;
attribute vec2 aTexCoord;
varying vec2 texCoord;

void main()
{
    gl_Position = vec4(aPos.xy, 0.0, 1.0);
    texCoord = aTexCoord;
}
)";
static const char* meshFragmentShaderSrc = R"(#version 100
precision mediump float;
varying vec2 texCoord;
uniform sampler2D texture1;
uniform bool enableMask;
uniform bool maskInverted;
uniform bool premultiply;
uniform vec2 viewportSize;
uniform sampler2D maskTexture;
uniform float opa;
uniform bool enableColor;
uniform vec4 uniformColor;
uniform vec4 colorModulation;
void main()
{
    vec4 maskColor = vec4(1.0);
    if (enableMask) {
        vec2 normalizedCoord = gl_FragCoord.xy / viewportSize;
        maskColor = texture2D(maskTexture, normalizedCoord);
    }

    vec4 color = texture2D(texture1, texCoord);
    if (enableMask)
    {
        // 同桌面变体：按覆盖率（mask 缓冲的 alpha）相乘，而不是二值 discard。
        float maskVal = maskColor.a;
        if (maskInverted) maskVal = 1.0 - maskVal;
        color *= maskVal;
    }
    {
        if(enableColor)
        {
            color = vec4(uniformColor.xyz, uniformColor.a * color.a);
        }
        color *= colorModulation;
        color.a = color.a * opa;
        if (premultiply) {
            color.rgb *= color.a;
        }
        gl_FragColor = color;
    }
}
)";
#endif

#if _KRKRWGPU3_GL
static const char* layerFragmentShaderSrc = R"(
#version 330 core
out vec4 FragColor;
in vec2 texCoord;
uniform sampler2D texture1;
uniform int method;
uniform float opa;
uniform vec4 uniformColor;
void main()
{
    vec4 c = texture(texture1, texCoord);
    if (method == 7) {
        c = uniformColor;
    } else if (method == 2) {
        c.a = floor(opa * 255.0 * (255.0 / 256.0)) / 255.0;
    } else if (method == 1) {
        c.a = floor(c.a * opa * 255.0 * (255.0 / 256.0)) / 255.0;
    } else if (method == 3) {
        c.rgb = c.rgb * opa * (255.0 / 256.0);
        c.a = 0.0;
    } else if (method == 4 || method == 5 || method == 6) {
        c.rgb = 1.0 - (1.0 - c.rgb) * opa * (255.0 / 256.0);
    } else if (method == 9) {
        c.a = 1.0;
    }
    FragColor = c;
}
)";
#else
static const char* layerFragmentShaderSrc = R"(#version 100
precision mediump float;
varying vec2 texCoord;
uniform sampler2D texture1;
uniform int method;
uniform float opa;
uniform vec4 uniformColor;
void main()
{
    vec4 c = texture2D(texture1, texCoord);
    if (method == 7) {
        c = uniformColor;
    } else if (method == 2) {
        c.a = floor(opa * 255.0 * (255.0 / 256.0)) / 255.0;
    } else if (method == 1) {
        c.a = floor(c.a * opa * 255.0 * (255.0 / 256.0)) / 255.0;
    } else if (method == 3) {
        c.rgb = c.rgb * opa * (255.0 / 256.0);
        c.a = 0.0;
    } else if (method == 4 || method == 5 || method == 6) {
        c.rgb = 1.0 - (1.0 - c.rgb) * opa * (255.0 / 256.0);
    } else if (method == 9) {
        c.a = 1.0;
    }
    gl_FragColor = c;
}
)";
#endif
#endif

#ifdef KR_ENABLE_VULKAN
#include "vulkan/Backend.inc"
#elif defined(KR_ENABLE_WGPU)
#include "wgpu/Backend.inc"
#endif

#if defined(KR_ENABLE_GL_RENDERER)
class TVPOpenGLRenderBackend : public iTVPRenderBackend
{
    struct Texture
    {
        GLuint id = 0;
        int width = 0;
        int height = 0;
    };
    struct Target
    {
        GLuint fbo = 0;
        GLuint colorTex = 0;
        GLuint depthTex = 0;
        int width = 0;
        int height = 0;
        std::vector<uint8_t> readback;
    };

    GLuint CopyFramebuffer = 0;
    GLuint ProbeFBO = 0; // 场景纯黑占位探测用临时 FBO
    GLuint MeshProgram = 0;
    GLuint MeshVAO = 0;
    GLuint MeshVBO = 0;
    GLuint MeshIBO = 0;
    GLuint LayerProgram = 0;
    size_t MeshVBOSize = 0;
    size_t MeshIBOSize = 0;
    GLint MeshLocTexture = -1;
    GLint MeshLocMask = -1;
    GLint MeshLocEnableMask = -1;
    GLint MeshLocMaskInverted = -1;
    GLint MeshLocPremultiply = -1;
    GLint MeshLocEnableColor = -1;
    GLint MeshLocOpa = -1;
    GLint MeshLocUniformColor = -1;
    GLint MeshLocColorModulation = -1;
    GLint MeshLocViewportSize = -1;
    GLint LayerLocTexture = -1;
    GLint LayerLocMethod = -1;
    GLint LayerLocOpa = -1;
    GLint LayerLocUniformColor = -1;
    Target* CurrentTarget = nullptr;
    Target* MaskTarget = nullptr;
    bool MaskInverted = false;
    bool Premultiply = false;
    bool SkipDraw = false;
    bool EnableColor = false;
    float UniformColor[4] = {0, 0, 0, 0};
    int LayerMethod = 0;
    float LayerOpa = 1.0f;
    float LayerUniformColor[4] = {0, 0, 0, 0};
    // 当前帧窗口尺寸（DrawWindowTextureEx 在插件绘制之后恢复 GL 状态需要）
    int WinWidth = 0, WinHeight = 0;
    bool KeyBlack = false;
    bool DialogAlpha = false;
    bool FlipV = false;
    std::vector<Target*> Targets;
    std::vector<Texture*> Textures;

    Texture* FindTexture(void* handle) const
    {
        for (auto* texture : Textures)
        {
            if (texture == handle)
                return texture;
        }
        return nullptr;
    }
    Target* FindTarget(void* handle) const
    {
        for (auto* target : Targets)
        {
            if (target == handle)
                return target;
        }
        return nullptr;
    }
    bool EnsureMeshProgram()
    {
        if (MeshProgram != 0 && glIsProgram(MeshProgram) == GL_TRUE)
            return true;

        GLuint vs = compileShader(GL_VERTEX_SHADER, meshVertexShaderSrc);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, meshFragmentShaderSrc);
        GLuint prog = glCreateProgram();
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        // GLSL ES 1.00 链接期 attribute location 不由声明顺序保证，必须显式绑定
        glBindAttribLocation(prog, 0, "aPos");
        glBindAttribLocation(prog, 1, "aTexCoord");
        glLinkProgram(prog);
        GLint success = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &success);
        if (!success)
        {
            char log[512];
            glGetProgramInfoLog(prog, 512, nullptr, log);
            TVPConsoleLog("Mesh program link error: %s", log);
        }
        glDeleteShader(vs);
        glDeleteShader(fs);

        glGenVertexArrays(1, &MeshVAO);
        MeshLocTexture = glGetUniformLocation(prog, "texture1");
        MeshLocMask = glGetUniformLocation(prog, "maskTexture");
        MeshLocEnableMask = glGetUniformLocation(prog, "enableMask");
        MeshLocMaskInverted = glGetUniformLocation(prog, "maskInverted");
        MeshLocPremultiply = glGetUniformLocation(prog, "premultiply");
        MeshLocEnableColor = glGetUniformLocation(prog, "enableColor");
        MeshLocOpa = glGetUniformLocation(prog, "opa");
        MeshLocUniformColor = glGetUniformLocation(prog, "uniformColor");
        MeshLocColorModulation = glGetUniformLocation(prog, "colorModulation");
        MeshLocViewportSize = glGetUniformLocation(prog, "viewportSize");
        MeshProgram = prog;
        return true;
    }
    bool EnsureLayerProgram()
    {
        if (LayerProgram != 0 && glIsProgram(LayerProgram) == GL_TRUE)
            return true;

        GLuint vs = compileShader(GL_VERTEX_SHADER, meshVertexShaderSrc);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, layerFragmentShaderSrc);
        GLuint prog = glCreateProgram();
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        glBindAttribLocation(prog, 0, "aPos");
        glBindAttribLocation(prog, 1, "aTexCoord");
        glLinkProgram(prog);
        GLint success = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &success);
        if (!success)
        {
            char log[512];
            glGetProgramInfoLog(prog, 512, nullptr, log);
            TVPConsoleLog("Layer program link error: %s", log);
        }
        glDeleteShader(vs);
        glDeleteShader(fs);

        LayerLocTexture = glGetUniformLocation(prog, "texture1");
        LayerLocMethod = glGetUniformLocation(prog, "method");
        LayerLocOpa = glGetUniformLocation(prog, "opa");
        LayerLocUniformColor = glGetUniformLocation(prog, "uniformColor");
        LayerProgram = prog;
        return true;
    }

public:
    ~TVPOpenGLRenderBackend() override
    {
        Shutdown();
    }

    const char* GetName() const override { return "opengl"; }
    RenderCapabilities Capabilities() const override
    {
        return {true, true, true, false};
    }
    void BeginFrame(int winWidth, int winHeight) override
    {
        WinWidth = winWidth;
        WinHeight = winHeight;
        GL_BaseSet(WinWidth, WinHeight);
    }
    void EndFrame() override {}
    void* CreateWindowTexture(int width, int height) override
    {
        return CreateTexture(width, height);
    }
    bool UpdateWindowTexture(void* handle,
                             const uint8_t* buff,
                             int width,
                             int height,
                             int pitch,
                             int updateX,
                             int updateY,
                             int updateWidth,
                             int updateHeight) override
    {
        (void)width;
        (void)height;
        Texture* texture = FindTexture(handle);
        if (!texture || !buff)
            return false;
        glBindTexture(GL_TEXTURE_2D, texture->id);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 4);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, updateX, updateY, updateWidth, updateHeight, GL_RGBA,
                        GL_UNSIGNED_BYTE, buff);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        return true;
    }
    void DestroyWindowTexture(void* handle) override
    {
        DestroyTexture(handle);
    }
    void DrawWindowTexture(void* handle, float posX, float posY, float width, float height) override
    {
        DrawWindowTextureEx(handle, posX, posY, width, height, false);
    }
    void DrawWindowTexturePremultiplied(void* handle,
                                        float posX,
                                        float posY,
                                        float width,
                                        float height) override
    {
        // 用于叠加离屏 target（Live2D 模型）：FBO 是 GL 原生朝向（V=0 在底），
        // 与 CPU 上传的场景纹理（V=0 在顶）相反，采样时需翻转 V，否则模型上下颠倒。
        FlipV = true;
        DrawWindowTextureEx(handle, posX, posY, width, height, true);
        FlipV = false;
    }
    void DrawWindowTextureStraightAlpha(void* handle,
                                        float posX,
                                        float posY,
                                        float width,
                                        float height) override
    {
        DrawWindowTextureEx(handle, posX, posY, width, height, false);
    }
    // GPU 后端：把场景贴图挂到临时 FBO，按行稀疏回读统计成分。
    // 关键判据是 alpha 通道是否可用：本游戏实测场景 alpha 整片为 0、颜色在 RGB 里，
    // 此时必须走「alpha ≈ max(rgb)」的合成路径，否则整屏（含对话框）不可见。
    // 结果缓存并每 6 帧才重新探测（回读 1920×1080 太贵，但 CG 切换需要较快响应）。
    bool ProbeSceneTexture(void* handle, TVPSceneProbeStats& stats) override
    {
        stats = TVPSceneProbeStats();
        GLuint texId = 0;
        int w = 0, h = 0;
        if (Texture* texture = FindTexture(handle))
        {
            texId = texture->id;
            w = texture->width;
            h = texture->height;
        }
        else if (Target* t = FindTarget(handle))
        {
            texId = t->colorTex;
            w = t->width;
            h = t->height;
        }
        if (!texId || w <= 0 || h <= 0)
        {
            // 句柄既不是 Texture 也不是 Target：探测失效必须让上层知道，
            // 否则会被误判成"已离开动态 CG 场景"→ 停止叠加模型 → 黑屏。
            static int missLog = 0;
            if (++missLog <= 5)
                TVPAddLog(TJS_N("Live2D scene probe: handle unresolved (no tex/target)"));
            return false;
        }

        static int frameCounter = 0;
        static TVPSceneProbeStats cached;
        static bool cachedHasBlack = false;
        static GLuint lastProbeTexture = 0;
        if (lastProbeTexture == texId && ++frameCounter % 6 != 0)
        {
            stats = cached;
            return cachedHasBlack;
        }

        lastProbeTexture = texId;
        if (!ProbeFBO)
            glGenFramebuffers(1, &ProbeFBO);
        GLint prevFbo = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, ProbeFBO);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texId, 0);
        bool hasBlack = false;
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        {
            // 每次 glReadPixels 都会强制 GPU 管线同步，**调用次数**远比数据量贵：
            // 原实现逐行读 16 次 = 16 次停顿（实测拖慢主循环）。改为 4 条连续行带
            // （上/中/下/更下），覆盖整个画面高度但只需 4 次回读。
            // 纯黑判定 ≤4/255：CG 层占位是游戏用 0xff000000 填的绝对黑，
            // 美术暗部不会整片落在 0~4。
            const int rowsPerBand = std::max(1, h / 68); // 1080 下 = 15 行
            const int bands = 4;
            std::vector<uint8_t> band((size_t)w * rowsPerBand * 4);
            size_t clear = 0, opaque = 0, black = 0, colorOnly = 0, total = 0;
            uint64_t alphaSum = 0;
            for (int b = 0; b < bands; ++b)
            {
                // 1/8,3/8,5/8,7/8 处各取一带（减去半带高度使其居中）
                const int y0 = (int)((int64_t)h * (2 * b + 1) / (2 * bands)) - rowsPerBand / 2;
                if (y0 < 0 || y0 + rowsPerBand > h)
                    continue;
                glReadPixels(0, y0, w, rowsPerBand, GL_RGBA, GL_UNSIGNED_BYTE, band.data());
                for (size_t i = 0; i < (size_t)w * rowsPerBand; i += 16)
                {
                    const uint8_t* c = &band[i * 4];
                    const int a = c[3];
                    const int mx = std::max((int)c[0], std::max((int)c[1], (int)c[2]));
                    alphaSum += (uint64_t)a;
                    if (a < 8)
                    {
                        ++clear;
                        if (mx > 8)
                            ++colorOnly;
                    }
                    else if (a > 200)
                        ++opaque;
                    if (a >= 8 && mx <= 4)
                        ++black;
                    ++total;
                }
            }
            if (total > 0)
            {
                stats.clearRatio = (float)((double)clear / (double)total);
                stats.opaqueRatio = (float)((double)opaque / (double)total);
                stats.opaqueBlackRatio = (float)((double)black / (double)total);
                stats.colorOnlyRatio = (float)((double)colorOnly / (double)total);
                stats.meanAlpha = (float)((double)alphaSum / (double)total);
                hasBlack = stats.opaqueBlackRatio > 0.25f;
            }
        }
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        cached = stats;
        cachedHasBlack = hasBlack;
        static int logCount = 0;
        if (++logCount <= 10 || logCount % 60 == 0)
            TVPAddLog(TJS_N("Live2D scene probe: clear=") +
                      ttstr((tjs_int)(stats.clearRatio * 100)) + TJS_N("% opaque=") +
                      ttstr((tjs_int)(stats.opaqueRatio * 100)) + TJS_N("% colorOnly=") +
                      ttstr((tjs_int)(stats.colorOnlyRatio * 100)) + TJS_N("% black=") +
                      ttstr((tjs_int)(stats.opaqueBlackRatio * 100)) + TJS_N("% meanA=") +
                      ttstr((tjs_int)stats.meanAlpha));
        return hasBlack;
    }
    void DrawWindowTextureScreen(void* handle,
                                     float posX,
                                     float posY,
                                     float width,
                                     float height) override
    {
        DialogAlpha = true;
        DrawWindowTextureEx(handle, posX, posY, width, height, false);
        DialogAlpha = false;
    }
    void DrawWindowTextureEx(void* handle,
                             float posX,
                             float posY,
                             float width,
                             float height,
                             bool premultiplied)
    {
        GLuint texId = 0;
        if (Texture* texture = FindTexture(handle))
            texId = texture->id;
        else if (Target* t = FindTarget(handle))
            texId = t->colorTex; // 支持离屏 target 句柄直接上屏（Live2D 合成目标）
        if (!texId)
            return;
        if (stageTarget.framebuffer)
        {
            float rect[] = {posX, posY, width, height};
            stageHost.mapRect(handle == stageMain, rect);
            posX = rect[0];
            posY = rect[1];
            width = rect[2];
            height = rect[3];
        }
        // 该调用可能发生在插件的网格绘制（MeshProgram/MeshVAO）之后，GL 状态已被改变。
        // 这里显式恢复窗口四边形所需的全部状态，不能假定 BeginFrame 的 GL_BaseSet 仍然有效。
        glDisable(GL_DEPTH_TEST);
        BindWindowOutput(WinWidth, WinHeight);
        glUseProgram(krkrwgpu3_program);
        glBindVertexArray(krkrwgpu3_vao);
        glBindBuffer(GL_ARRAY_BUFFER, krkrwgpu3_vbo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, krkrwgpu3_ebo);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        if (premultiplied)
        {
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glBlendEquation(GL_FUNC_ADD);
        }
        else if (DialogAlpha)
        {
            // 场景叠在模型之上：片元把 alpha 改写为 max(rgb)（对话框不透明度的估计），
            // out = src.rgb + dst*(1-a)。纯黑占位区 a=0 → 完全露出模型；
            // 半透明对话框 a≈自身不透明度 → 与游戏原始 alpha 合成一致（文字清晰）。
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glBlendEquation(GL_FUNC_ADD);
        }
        else
        {
            // 直通 alpha：场景贴图（含对话框）盖在已绘内容（Live2D）之上
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glBlendEquation(GL_FUNC_ADD);
        }
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texId);
        glUniform1i(glGetUniformLocation(krkrwgpu3_program, "texture1"), 0);
        glUniform1i(glGetUniformLocation(krkrwgpu3_program, "dialogAlpha"), DialogAlpha ? 1 : 0);
        glUniform1i(glGetUniformLocation(krkrwgpu3_program, "flipV"), FlipV ? 1 : 0);
        glUniform2f(glGetUniformLocation(krkrwgpu3_program, "texture_Position"), posX, posY);
        glUniform2f(glGetUniformLocation(krkrwgpu3_program, "texture_Size"), width, height);
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, 0);
    }
    bool CopyTexture(TVPSprite* sp,
                     uintptr_t sourceTexture,
                     int sourceWidth,
                     int sourceHeight,
                     int updateX,
                     int updateY,
                     int updateWidth,
                     int updateHeight) override
    {
        if (!sp || !sourceTexture || !sp->texture.gpuTexture)
            return false;
        Texture* texture = FindTexture((void*)sp->texture.gpuTexture);
        if (!texture || !texture->id)
            return false;
        updateX = std::max(0, updateX);
        updateY = std::max(0, updateY);
        updateWidth = std::min(updateWidth, sourceWidth - updateX);
        updateHeight = std::min(updateHeight, sourceHeight - updateY);
        if (updateWidth <= 0 || updateHeight <= 0)
            return false;

        if (!CopyFramebuffer)
            glGenFramebuffers(1, &CopyFramebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, CopyFramebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               (GLuint)sourceTexture, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            return false;
        glBindTexture(GL_TEXTURE_2D, texture->id);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, updateX, updateY, updateX, updateY, updateWidth,
                            updateHeight);
        static bool loggedDirectPresent = false;
        if (!loggedDirectPresent)
        {
            TVPAddImportantLog(TJS_N("GPU direct present active: no CPU readback"));
            loggedDirectPresent = true;
        }
        return true;
    }
    void* CreateTarget(int width, int height) override
    {
        if (width <= 0 || height <= 0)
            return nullptr;
        auto* target = new Target();
        target->width = width;
        target->height = height;
        target->readback.resize((size_t)width * height * 4);

        glGenTextures(1, &target->colorTex);
        glBindTexture(GL_TEXTURE_2D, target->colorTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

        glGenTextures(1, &target->depthTex);
        glBindTexture(GL_TEXTURE_2D, target->depthTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0,
                     GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

        glGenFramebuffers(1, &target->fbo);
        GLint prevFbo = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, target->fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               target->colorTex, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                               target->depthTex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            TVPConsoleLog("Framebuffer incomplete!");
        // 创建 target 不应改变当前绘制目标：若把新 FBO 留在绑定状态，调用方接着调
        // SetTarget(A) 后再 CreateTarget(B) 时，下一次 DrawMesh 会画进 B 而不是 A
        // （曾导致 Live2D 首个 drawable 被画进遮罩缓冲、背景板整片丢失）。
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);

        Targets.push_back(target);
        return target;
    }
    void DestroyTarget(void* handle) override
    {
        Target* target = FindTarget(handle);
        if (!target)
            return;
        if (CurrentTarget == target)
            CurrentTarget = nullptr;
        if (MaskTarget == target)
            MaskTarget = nullptr;
        // 若被销毁的 target 正绑在 GL 上（例如诊断落盘用完就删），必须先解绑：
        // 否则删掉 FBO 后它仍是当前绘制目标，这一帧后续所有绘制都会丢进
        // 已删除的帧缓冲（表现为整块黑屏，且不会有任何 GL 报错可见）。
        GLint boundFbo = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &boundFbo);
        if (target->fbo && (GLuint)boundFbo == target->fbo)
        {
            BindWindowOutput(WinWidth, WinHeight);
        }
        Targets.erase(std::remove(Targets.begin(), Targets.end(), target), Targets.end());
        if (target->fbo)
            glDeleteFramebuffers(1, &target->fbo);
        if (target->colorTex)
            glDeleteTextures(1, &target->colorTex);
        if (target->depthTex)
            glDeleteTextures(1, &target->depthTex);
        delete target;
    }
    void SetTarget(void* handle) override
    {
        if (!EnsureMeshProgram())
            return;
        CurrentTarget = FindTarget(handle);
        if (!CurrentTarget)
            return;
        glBindFramebuffer(GL_FRAMEBUFFER, CurrentTarget->fbo);
        glViewport(0, 0, CurrentTarget->width, CurrentTarget->height);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
#if _KRKRWGPU3_GL
        glClearDepth(-1.0f);
#else
        glClearDepthf(-1.0f);
#endif
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GEQUAL);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glBlendEquation(GL_FUNC_ADD);
        glUseProgram(MeshProgram);
        glBindVertexArray(MeshVAO);
    }
    void ClearTarget(bool clearColor) override
    {
        if (!CurrentTarget)
            return;
        glBindFramebuffer(GL_FRAMEBUFFER, CurrentTarget->fbo);
        glClear(clearColor ? (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT) : GL_DEPTH_BUFFER_BIT);
    }
    uint8_t* LockTarget(void* handle, int& pitch) override
    {
        Target* target = FindTarget(handle);
        if (!target)
            return nullptr;
        // 回读只是取像素，不能改变调用方的绘制目标：图层桥会在场景绘制中途
        // 回读模型 target，若把该 FBO 留在绑定状态，后续图层会画进离屏目标。
        GLint prevFbo = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, target->fbo);
        glReadPixels(0, 0, target->width, target->height, GL_RGBA, GL_UNSIGNED_BYTE,
                     target->readback.data());
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
        pitch = target->width * 4;
        return target->readback.data();
    }
    void UnlockTarget(void* handle) override {}
    void* GetTargetTexture(void* handle) override
    {
        return FindTarget(handle) ? handle : nullptr;
    }
    bool UpdateTargetTexture(void* handle,
                             const uint8_t* pixels,
                             int width,
                             int height,
                             int pitch) override
    {
        Target* target = FindTarget(handle);
        if (!target || !pixels || width <= 0 || height <= 0 || pitch <= 0)
            return false;
        const int copyWidth = std::min(width, target->width);
        const int copyHeight = std::min(height, target->height);
        if (copyWidth <= 0 || copyHeight <= 0 || pitch / 4 < copyWidth)
            return false;
        glBindTexture(GL_TEXTURE_2D, target->colorTex);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 4);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, copyWidth, copyHeight, GL_RGBA,
                        GL_UNSIGNED_BYTE, pixels);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        return true;
    }
    void* CreateTexture(int width, int height) override
    {
        if (width <= 0 || height <= 0)
            return nullptr;
        auto* texture = new Texture();
        texture->width = width;
        texture->height = height;
        glGenTextures(1, &texture->id);
        glBindTexture(GL_TEXTURE_2D, texture->id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        Textures.push_back(texture);
        return texture;
    }
    void* CreateETC2Texture(int width, int height, int mipLevels, const uint8_t* data) override
    {
        // GL_COMPRESSED_RGB8_ETC2（0x8e8c）是 GLES3 核心格式；ETC2 4bpp 块编码，
        // 每 4x4 块 8 字节。只上传 mip0 + GL_LINEAR（不依赖 mip 链完整，
        // 规避 KTX 体层级布局与理论体积不一致导致的采样黑屏）。
        if (!data || width <= 0 || height <= 0)
            return nullptr;
        const size_t level0Size = (size_t)((width + 3) / 4) * ((height + 3) / 4) * 8;
        auto* texture = new Texture();
        texture->width = width;
        texture->height = height;
        glGenTextures(1, &texture->id);
        glBindTexture(GL_TEXTURE_2D, texture->id);
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8e8c, width, height, 0,
                               (GLsizei)level0Size, data);
#ifdef _KRKRWGPU3_ANDROID
        if (const GLenum err = glGetError())
        {
            __android_log_print(ANDROID_LOG_INFO, "krkrwgpu3-gles",
                                "ETC2 upload err=0x%x w=%d h=%d size=%zu", err, width, height,
                                level0Size);
        }
#endif
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        Textures.push_back(texture);
        return texture;
    }
    bool UpdateTexture(void* handle, const uint8_t* pixels, int width, int height, int pitch) override
    {
        Texture* texture = FindTexture(handle);
        if (!texture || !pixels || width <= 0 || height <= 0 || pitch <= 0)
            return false;
        const int copyWidth = std::min(width, texture->width);
        const int copyHeight = std::min(height, texture->height);
        if (copyWidth <= 0 || copyHeight <= 0 || pitch / 4 < copyWidth)
            return false;
        glBindTexture(GL_TEXTURE_2D, texture->id);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 4);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, copyWidth, copyHeight, GL_RGBA,
                        GL_UNSIGNED_BYTE, pixels);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glGenerateMipmap(GL_TEXTURE_2D);
        return true;
    }
    void DestroyTexture(void* handle) override
    {
        Texture* texture = FindTexture(handle);
        if (!texture)
            return;
        Textures.erase(std::remove(Textures.begin(), Textures.end(), texture), Textures.end());
        if (texture->id)
            glDeleteTextures(1, &texture->id);
        delete texture;
    }
    void SetMask(void* handle) override
    {
        MaskTarget = FindTarget(handle);
    }
    void SetMaskInverted(bool inverted) override
    {
        MaskInverted = inverted;
    }
    void SetBlendMode(int mode, const float* uniformColor = nullptr) override
    {
        SkipDraw = (mode == 6);
        EnableColor = false;
        Premultiply = (mode == 30 || mode == 31 || mode == 32);
        if (mode == 21 && uniformColor)
        {
            EnableColor = true;
            std::memcpy(UniformColor, uniformColor, sizeof(UniformColor));
        }
        if (SkipDraw)
            return;
        glEnable(GL_BLEND);
        switch (mode)
        {
            case 1:
            case 4:
                glBlendFuncSeparate(GL_DST_COLOR, GL_ONE, GL_ZERO, GL_ONE);
                glBlendEquation(GL_FUNC_ADD);
                break;
            case 21:
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glBlendEquation(GL_FUNC_ADD);
                break;
            // ---- Live2D 预乘语义（片元已按 premultiply 乘过 alpha）----
            case 30: // normal
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                    GL_ONE_MINUS_SRC_ALPHA);
                glBlendEquation(GL_FUNC_ADD);
                break;
            case 31: // additive
                glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
                glBlendEquation(GL_FUNC_ADD);
                break;
            case 32: // multiplicative
                glBlendFuncSeparate(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                glBlendEquation(GL_FUNC_ADD);
                break;
            case 0:
            case 3:
            default:
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
                glBlendEquationSeparate(GL_FUNC_ADD, GL_MAX);
                break;
        }
    }
    void DrawMesh(const float* vertices,
                  int vertexCount,
                  const uint16_t* indices,
                  int indexCount,
                  void* handle,
                  float opacity,
                  const float* colorModulation = nullptr) override
    {
#ifdef KR_SCENE_TRACE
        kr_scene::Timer timer{kr_scene::stats.mesh};
#endif
        if (SkipDraw || !CurrentTarget || !vertices || !indices || vertexCount <= 0 ||
            indexCount <= 0)
            return;
        Texture* texture = FindTexture(handle);
        Target* targetAsTexture = texture ? nullptr : FindTarget(handle);
        if ((!texture && !targetAsTexture) || !EnsureMeshProgram())
            return;
        GLuint sourceTexture = texture ? texture->id : targetAsTexture->colorTex;

        const size_t vertexBytes = (size_t)vertexCount * 4 * sizeof(float);
        const size_t indexBytes = (size_t)indexCount * sizeof(uint16_t);
        if (!MeshVBO)
            glGenBuffers(1, &MeshVBO);
        if (!MeshIBO)
            glGenBuffers(1, &MeshIBO);
        glBindVertexArray(MeshVAO);
        glBindBuffer(GL_ARRAY_BUFFER, MeshVBO);
        if (vertexBytes > MeshVBOSize)
        {
            glBufferData(GL_ARRAY_BUFFER, vertexBytes, vertices, GL_DYNAMIC_DRAW);
            MeshVBOSize = vertexBytes;
        }
        else
        {
            glBufferSubData(GL_ARRAY_BUFFER, 0, vertexBytes, vertices);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, MeshIBO);
        if (indexBytes > MeshIBOSize)
        {
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, indexBytes, indices, GL_STATIC_DRAW);
            MeshIBOSize = indexBytes;
        }
        else
        {
            glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, indexBytes, indices);
        }

        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              (void*)(2 * sizeof(float)));
        glEnableVertexAttribArray(1);

        glUseProgram(MeshProgram);
        glUniform1f(MeshLocOpa, opacity);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, sourceTexture);
        glUniform1i(MeshLocTexture, 0);
        glUniform1i(MeshLocEnableMask, MaskTarget ? GL_TRUE : GL_FALSE);
        glUniform1i(MeshLocMaskInverted, MaskInverted ? GL_TRUE : GL_FALSE);
        glUniform1i(MeshLocPremultiply, Premultiply ? GL_TRUE : GL_FALSE);
        glUniform1i(MeshLocEnableColor, EnableColor ? GL_TRUE : GL_FALSE);
        glUniform4f(MeshLocUniformColor, UniformColor[0], UniformColor[1], UniformColor[2],
                    UniformColor[3]);
        const float whiteModulation[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        const float* modulation = colorModulation ? colorModulation : whiteModulation;
        glUniform4f(MeshLocColorModulation, modulation[0], modulation[1], modulation[2],
                    modulation[3]);
        glUniform2f(MeshLocViewportSize, (float)CurrentTarget->width, (float)CurrentTarget->height);
        if (MaskTarget)
        {
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, MaskTarget->colorTex);
            glUniform1i(MeshLocMask, 1);
        }
        glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_SHORT, 0);
    }
    void LayerSetBlend(int method, float opacity, const float* uniformColor = nullptr) override
    {
        LayerMethod = method;
        LayerOpa = opacity;
        if (uniformColor)
            std::memcpy(LayerUniformColor, uniformColor, sizeof(LayerUniformColor));

        glBlendEquation(GL_FUNC_ADD);
        switch (method)
        {
            case iTVPRenderBackend::LBM_COPY:
            case iTVPRenderBackend::LBM_FILL:
            case iTVPRenderBackend::LBM_COPYOPAQUE:
                glDisable(GL_BLEND);
                break;
            case iTVPRenderBackend::LBM_ALPHA:
            case iTVPRenderBackend::LBM_CONSTALPHA:
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA,
                                    GL_ONE_MINUS_SRC_ALPHA);
                break;
            case iTVPRenderBackend::LBM_ADD:
                glEnable(GL_BLEND);
                glBlendFunc(GL_ONE, GL_ONE);
                break;
            case iTVPRenderBackend::LBM_SUB:
                glEnable(GL_BLEND);
                glBlendFunc(GL_ONE, GL_ONE);
                glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
                break;
            case iTVPRenderBackend::LBM_MUL:
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ZERO, GL_ZERO);
                break;
            case iTVPRenderBackend::LBM_MUL_HDA:
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ONE, GL_ZERO);
                break;
            case iTVPRenderBackend::LBM_COPYCOLOR:
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ZERO, GL_ONE);
                break;
            case iTVPRenderBackend::LBM_COPYMASK:
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_ZERO, GL_ONE, GL_ONE, GL_ZERO);
                break;
            default:
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA,
                                    GL_ONE_MINUS_SRC_ALPHA);
                break;
        }
    }
    void LayerDrawRect(void* handle,
                       float x,
                       float y,
                       float w,
                       float h,
                       float u0 = 0.0f,
                       float v0 = 0.0f,
                       float u1 = 1.0f,
                       float v1 = 1.0f) override
    {
#ifdef KR_SCENE_TRACE
        kr_scene::Timer timer{kr_scene::stats.rect};
#endif
        if (!CurrentTarget || !handle)
            return;
        Texture* texture = FindTexture(handle);
        Target* targetAsTexture = texture ? nullptr : FindTarget(handle);
        if (!texture && !targetAsTexture)
            return;
        if (!EnsureLayerProgram())
            return;
        GLuint sourceTexture = texture ? texture->id : targetAsTexture->colorTex;

        float tw = (float)CurrentTarget->width;
        float th = (float)CurrentTarget->height;
        float lndc = x / tw * 2.0f - 1.0f;
        float tndc = y / th * 2.0f - 1.0f;
        float rndc = (x + w) / tw * 2.0f - 1.0f;
        float bndc = (y + h) / th * 2.0f - 1.0f;
        float vertices[] = {
            lndc, tndc, u0, v0,
            rndc, tndc, u1, v0,
            rndc, bndc, u1, v1,
            lndc, bndc, u0, v1,
        };
        uint16_t indices[] = {0, 1, 2, 2, 3, 0};
        const size_t vertexBytes = sizeof(vertices);
        const size_t indexBytes = sizeof(indices);
        if (!MeshVBO)
            glGenBuffers(1, &MeshVBO);
        if (!MeshIBO)
            glGenBuffers(1, &MeshIBO);
        glBindVertexArray(MeshVAO);
        glBindBuffer(GL_ARRAY_BUFFER, MeshVBO);
        if (vertexBytes > MeshVBOSize)
        {
            glBufferData(GL_ARRAY_BUFFER, vertexBytes, vertices, GL_DYNAMIC_DRAW);
            MeshVBOSize = vertexBytes;
        }
        else
        {
            glBufferSubData(GL_ARRAY_BUFFER, 0, vertexBytes, vertices);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, MeshIBO);
        if (indexBytes > MeshIBOSize)
        {
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, indexBytes, indices, GL_STATIC_DRAW);
            MeshIBOSize = indexBytes;
        }
        else
        {
            glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, indexBytes, indices);
        }
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              (void*)(2 * sizeof(float)));
        glEnableVertexAttribArray(1);

        glUseProgram(LayerProgram);
        glUniform1i(LayerLocMethod, LayerMethod);
        glUniform1f(LayerLocOpa, LayerOpa);
        glUniform4f(LayerLocUniformColor, LayerUniformColor[0], LayerUniformColor[1],
                    LayerUniformColor[2], LayerUniformColor[3]);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, sourceTexture);
        glUniform1i(LayerLocTexture, 0);
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0);
    }
    void FetchInfo() override
    {
        GL_FetchInfo();
    }
    void Shutdown() override
    {
        if (CopyFramebuffer)
        {
            glDeleteFramebuffers(1, &CopyFramebuffer);
            CopyFramebuffer = 0;
        }
        for (auto* target : Targets)
        {
            if (target->fbo)
                glDeleteFramebuffers(1, &target->fbo);
            if (target->colorTex)
                glDeleteTextures(1, &target->colorTex);
            if (target->depthTex)
                glDeleteTextures(1, &target->depthTex);
            delete target;
        }
        Targets.clear();
        for (auto* texture : Textures)
        {
            if (texture->id)
                glDeleteTextures(1, &texture->id);
            delete texture;
        }
        Textures.clear();
        CurrentTarget = nullptr;
        MaskTarget = nullptr;
        if (MeshIBO)
        {
            glDeleteBuffers(1, &MeshIBO);
            MeshIBO = 0;
        }
        if (MeshVBO)
        {
            glDeleteBuffers(1, &MeshVBO);
            MeshVBO = 0;
        }
        if (MeshVAO)
        {
            glDeleteVertexArrays(1, &MeshVAO);
            MeshVAO = 0;
        }
        if (MeshProgram)
        {
            glDeleteProgram(MeshProgram);
            MeshProgram = 0;
        }
        if (LayerProgram)
        {
            glDeleteProgram(LayerProgram);
            LayerProgram = 0;
        }
        MeshVBOSize = 0;
        MeshIBOSize = 0;
        GL_BaseShutdown();
    }
};
#endif

static iTVPRenderBackend* TVPCurrentRenderBackend = nullptr;
static std::string TVPCurrentRenderBackendName;

iTVPRenderBackend* TVPGetRenderBackend()
{
    return TVPCurrentRenderBackend;
}

void TVPShutdownRenderBackend()
{
    emoteLayerUsed = false;
    if (TVPCurrentRenderBackend)
    {
        if (stageHost.invalidate && TVPCurrentRenderBackendName == "opengl")
            stageHost.invalidate();
        TVPCurrentRenderBackend->Shutdown();
        delete TVPCurrentRenderBackend;
        TVPCurrentRenderBackend = nullptr;
        TVPCurrentRenderBackendName.clear();
    }
}

void TVPInitializeRenderBackend()
{
    if (TVPCurrentRenderBackend && TVPCurrentRenderBackendName == TVPSettings.renderer)
        return;

    TVPShutdownRenderBackend();
#if defined(KR_ENABLE_GL_RENDERER)
    if (TVPSettings.renderer == "opengl")
        TVPCurrentRenderBackend = new TVPOpenGLRenderBackend();
    else
#endif
#ifdef KR_ENABLE_VULKAN
    if (TVPSettings.renderer == "vulkan")
        TVPCurrentRenderBackend = new TVPVulkanRenderBackend();
    else
#elif defined(KR_ENABLE_WGPU)
    if (TVPSettings.renderer == "wgpu")
        TVPCurrentRenderBackend = new TVPWgpuBackend();
    else
#endif
        TVPCurrentRenderBackend = new TVPSoftwareRenderBackend();
    TVPCurrentRenderBackendName = TVPCurrentRenderBackend->GetName();
    TVPAddImportantLog(ttstr(TJS_N("Render backend initialized: ")) +
                       ttstr(TVPCurrentRenderBackend->GetName()));
}

void fetchGLInfo()
{
    TVPInitializeRenderBackend();
    if (TVPCurrentRenderBackend)
        TVPCurrentRenderBackend->FetchInfo();
}

// 素材加入渲染
void TVPJoinTexture(TVPSprite* sp)
{
    renderTexture.push_back(sp);
    TVPRequestPresent();
}

// 素材离开渲染
void TVPDepartTexture(TVPSprite* sp)
{
    for (size_t i = 0; i < renderTexture.size(); i++)
    {
        if (renderTexture.at(i) == sp)
        {
            renderTexture.erase(renderTexture.begin() + i);
            TVPRequestPresent();
            break;
        }
    }
}

void TVPRenderOnce(int winWidth, int winHeight)
{
    if (stageBusy)
        return;
    TVPInitializeRenderBackend();
    iTVPRenderBackend* backend = TVPGetRenderBackend();
    if (!backend)
        return;

    // 预 present 钩子：在 BeginFrame（GL_BaseSet 重置状态）之前调用；KAG 本帧
    // 图层已合成完毕，插件把内容合成进 currentSprite 纹理
    if (TVPPrePresentHookFn)
        TVPPrePresentHookFn();

    StageFrame stage(winWidth, winHeight, TVPCurrentRenderBackendName == "opengl");
    backend->BeginFrame(winWidth, winHeight);
    {
        auto drawSprite = [&](TVPSprite* sp) {
            if (!sp || !sp->texture.gpuTexture || sp->width <= 0 || sp->height <= 0)
                return;
            float currScale = std::min(((float)winWidth) / sp->width,
                                       ((float)winHeight) / sp->height);
            sp->scale = currScale;
            float scaledW = currScale * sp->width;
            float scaledH = currScale * sp->height;
            float xPos = (winWidth - scaledW) / 2.0f;
            float yPos = (winHeight - scaledH) / 2.0f;
            sp->xPos = (int)xPos;
            sp->yPos = (int)yPos;
            if (backend->Capabilities().normalizedWindow)
                backend->DrawWindowTexture(sp->texture.swTexture, xPos / winWidth, yPos / winHeight,
                                           scaledW / winWidth, scaledH / winHeight);
            else
                backend->DrawWindowTexture(sp->texture.swTexture, xPos, yPos, scaledW, scaledH);
        };

        // 绘制currentSprite
        TVPSprite* retSpr = KRKR_Get_Current_Sprite();
        if (retSpr)
            retSpr->scale = std::min(((float)winWidth) / retSpr->width,
                                     ((float)winHeight) / retSpr->height);
        // 下层钩子：在场景之前画 Live2D 等"CG 层"内容。
        // 两个独立判据，各管一件事（混用会出错，见 §4.14/§4.21/§4.22/§4.23）：
        //   a) 是否叠加模型 —— 只看"游戏是否在驱动 Live2D"（g_l2dActiveTick）。
        //      模型回填进游戏图层后占位会被内容填上，只靠占位会出现「CG 闪一下
        //      随即全黑」；场景结束后驱动停止、1.5s 内自然过期。
        //   b) 场景怎么合成 —— 只看"场景贴图的 alpha 通道是否可用"（实测探测）。
        //      切到静态 CG 后游戏仍继续驱动模型约 1.4s，用驱动时间去判合成方式
        //      会让静态 CG 被按黑键绘制（暗部整片消失 = 过渡黑屏）。
        TVPUnderlayPresented = false;
        const uint64_t nowTick = (uint64_t)TVPGetRoughTickCount();
        const bool live2dDriving =
            g_l2dActiveTick != 0 && nowTick - g_l2dActiveTick < 1500;
        // 场景内容探测（每 6 帧缓存一次，见后端实现）。
        // 实测（yanyun6krkr）：模型注册后游戏切到 D3D 合成路径，窗口场景贴图的
        // **alpha 通道整片为 0**（clear=100%，注册前是 0%），颜色全部在 RGB 里。
        // 此时按普通 alpha 绘制，场景（对话框、CG、UI）整片画不出来 →
        // 表现为黑屏 + 对话框消失。
        // 因此合成方式必须由**探测到的内容**决定，而不是由"游戏是否在驱动
        // Live2D"决定（切换后驱动还会残留约 1.4s，那条路会把静态 CG 也键掉）：
        //   - alpha 通道不可用 → 用 alpha ≈ max(rgb) 合成（对话框等亮色可见，
        //     纯黑区域 alpha=0 → 露出下层模型）；
        //   - alpha 通道可用 → 普通 alpha 绘制（不动）。
        const bool needSceneProbe = (TVPUnderlayPresentHookFn != nullptr) || emoteLayerUsed;
        TVPSceneProbeStats sceneProbe;
        if (needSceneProbe && retSpr && retSpr->texture.gpuTexture && retSpr->width > 0 &&
            retSpr->height > 0)
            backend->ProbeSceneTexture(retSpr->texture.swTexture, sceneProbe);
        const bool sceneNeedsKeyedAlpha = needSceneProbe && sceneProbe.clearRatio > 0.9f;
        // 是否叠加模型：只看「游戏是否正在驱动 Live2D」（见上面 a）。
        const bool dynCgScene = live2dDriving && retSpr && retSpr->texture.gpuTexture;
        if (needSceneProbe)
        {
            static int underlayLog = 0;
            if (++underlayLog <= 8 || underlayLog % 150 == 0)
                TVPAddLog(TJS_N("Live2D underlay: tick=") +
                          ttstr((tjs_int)(g_l2dActiveTick ? (int)(nowTick - g_l2dActiveTick)
                                                          : -1)) +
                          TJS_N("ms clear=") +
                          ttstr((tjs_int)(sceneProbe.clearRatio * 100)) + TJS_N("% colorOnly=") +
                          ttstr((tjs_int)(sceneProbe.colorOnlyRatio * 100)) +
                          TJS_N("% black=") +
                          ttstr((tjs_int)(sceneProbe.opaqueBlackRatio * 100)) + TJS_N("% keyed=") +
                          ttstr(sceneNeedsKeyedAlpha ? TJS_N("yes") : TJS_N("no")) +
                          TJS_N(" underlay=") + ttstr(dynCgScene ? TJS_N("draw") : TJS_N("skip")));
        }
        if (TVPUnderlayPresentHookFn && dynCgScene && retSpr->width > 0 && retSpr->height > 0)
        {
            const float sw = retSpr->scale * retSpr->width;
            const float sh = retSpr->scale * retSpr->height;
            TVPUnderlayPresentHookFn(winWidth, winHeight, (winWidth - sw) / 2.0f,
                                     (winHeight - sh) / 2.0f, sw, sh);
        }
        // 场景合成方式：由**探测到的场景内容**决定（`sceneNeedsKeyedAlpha`）。
        // 本游戏实测场景贴图 alpha 整片为 0、颜色在 RGB 里，所以正常路径就是
        // 「alpha ≈ max(rgb)」——这条路同时满足两种需求：
        //   - 纯黑占位区 max(rgb)=0 → alpha=0 → 完全露出下层模型；
        //   - 半透明对话框/UI 按自身亮度保留，文字清晰；
        //   - 静态 CG 等正常场景（alpha 通道可用）走普通 alpha，不做键控。
        // 关键：判定依据是**内容**而非"游戏是否在驱动 Live2D"——切到静态 CG 后
        // 驱动还会残留约 1.4s，用驱动判定会让静态 CG 被键成透明（过渡黑屏）。
        // Emote can switch to a scene with only RGB after opening a menu.
        // Check the main scene only; ordinary transparent overlays must stay transparent.
        const bool rgbOnly = emoteLayerUsed && sceneProbe.meanAlpha == 0.0f &&
                             sceneProbe.colorOnlyRatio > 0.0f;
        const bool useAlphaScene =
            sceneNeedsKeyedAlpha && (TVPUnderlayPresentHookFn || rgbOnly) && retSpr &&
            retSpr->texture.gpuTexture && retSpr->width > 0 && retSpr->height > 0;
        if (retSpr && useAlphaScene)
        {
            const float currScale = retSpr->scale;
            const float scaledW = currScale * retSpr->width;
            const float scaledH = currScale * retSpr->height;
            const float xPos = (winWidth - scaledW) / 2.0f;
            const float yPos = (winHeight - scaledH) / 2.0f;
            retSpr->xPos = (int)xPos;
            retSpr->yPos = (int)yPos;
            if (backend->Capabilities().normalizedWindow)
                backend->DrawWindowTextureScreen(retSpr->texture.swTexture,
                                                    xPos / winWidth, yPos / winHeight,
                                                    scaledW / winWidth, scaledH / winHeight);
            else
                backend->DrawWindowTextureScreen(retSpr->texture.swTexture, xPos, yPos,
                                                     scaledW, scaledH);
        }
        else if (retSpr)
            drawSprite(retSpr);

        // 绘制overlay
        for (auto texture : renderTexture)
        {
            if (texture->isVisible && texture->type == 2)
            {
                drawSprite(texture);
            }
        }

        // 叠加钩子：场景（含对话框）已画完，插件在此叠加额外内容（Live2D 模型）。
        // 与 pre-present 钩子的区别：不改写 currentSprite 的纹理句柄，游戏后续
        // 每帧对对话框/背景的更新不会被丢弃。
        if (TVPOverlayPresentHookFn && retSpr && retSpr->width > 0 && retSpr->height > 0)
        {
            const float currScale =
                std::min(((float)winWidth) / retSpr->width, ((float)winHeight) / retSpr->height);
            const float sw = currScale * retSpr->width;
            const float sh = currScale * retSpr->height;
            TVPOverlayPresentHookFn(winWidth, winHeight, (winWidth - sw) / 2.0f,
                                    (winHeight - sh) / 2.0f, sw, sh);
        }
    }
    backend->EndFrame();
    stage.Finish(true);
}

// 创建素材
void TVPCreateTexture(TVPSprite& sp)
{
    TVPInitializeRenderBackend();
    if (TVPCurrentRenderBackend)
        sp.texture.swTexture = TVPCurrentRenderBackend->CreateWindowTexture(sp.width, sp.height);
    TVPRequestPresent();
}

// 更新素材
bool TVPUpdateTexture(TVPSprite* sp,
                      uint8_t* buff,
                      int width,
                      int height,
                      int pitch,
                      int updateX,
                      int updateY,
                      int updateWidth,
                      int updateHeight)
{
    if (!sp || !buff || width <= 0 || height <= 0 || pitch <= 0)
        return false;
    if (updateWidth < 0)
        updateWidth = width;
    if (updateHeight < 0)
        updateHeight = height;
    updateX = std::max(0, updateX);
    updateY = std::max(0, updateY);
    updateWidth = std::min(updateWidth, width - updateX);
    updateHeight = std::min(updateHeight, height - updateY);
    if (updateWidth <= 0 || updateHeight <= 0)
        return false;

    uint8_t* updateBuffer = buff + updateY * pitch + updateX * 4;
    TVPInitializeRenderBackend();
    bool ok = false;
    if (TVPCurrentRenderBackend)
        ok = TVPCurrentRenderBackend->UpdateWindowTexture(sp->texture.swTexture, updateBuffer,
                                                          width, height, pitch, updateX, updateY,
                                                          updateWidth, updateHeight);
    TVPRequestPresent();
    return ok;
}

bool TVPCopyTexture(TVPSprite* sp,
                    uintptr_t sourceTexture,
                    int sourceWidth,
                    int sourceHeight,
                    int updateX,
                    int updateY,
                    int updateWidth,
                    int updateHeight)
{
    TVPInitializeRenderBackend();
    if (!TVPCurrentRenderBackend)
        return false;
    return TVPCurrentRenderBackend->CopyTexture(sp, sourceTexture, sourceWidth, sourceHeight,
                                                updateX, updateY, updateWidth, updateHeight);
}

bool TVPIsWindowAliasedTarget(uint64_t resourceId)
{
    if (!TVPCurrentRenderBackend || resourceId == 0)
        return false;
    return TVPCurrentRenderBackend->IsWindowAliasedTarget(resourceId);
}

bool TVPInvalidateWindowAlias(uint64_t resourceId,
                              const uint8_t* fallbackPixels,
                              int fallbackWidth,
                              int fallbackHeight,
                              int fallbackPitch)
{
    if (!TVPCurrentRenderBackend || resourceId == 0)
        return true;
    return TVPCurrentRenderBackend->InvalidateWindowAlias(resourceId, fallbackPixels,
                                                          fallbackWidth, fallbackHeight,
                                                          fallbackPitch);
}

void TVPClearWindowAlias(uint64_t resourceId)
{
    if (TVPCurrentRenderBackend && resourceId != 0)
        TVPCurrentRenderBackend->ClearWindowAlias(resourceId);
}

// 清理素材
void TVPDestroyTexture(TVPSprite* sp)
{
    if (sp && sp->loan)
        sp->loan->Reset();
    if (!sp || sp->texture.gpuTexture == 0)
        return;

    TVPInitializeRenderBackend();
    if (TVPCurrentRenderBackend)
        TVPCurrentRenderBackend->DestroyWindowTexture(sp->texture.swTexture);
    sp->texture.gpuTexture = 0;
    TVPRequestPresent();
}

// Clear compositor-owned texture list without changing application quit timing.
// Window-owned sprites are usually destroyed by TVPClearAllWindows(); this is a
// defensive cleanup hook for overlay/video textures left in the compositor list.
void TVPClearAllTexture()
{
    std::vector<TVPSprite*> textures = renderTexture;
    renderTexture.clear();
    for (auto* sp : textures)
        TVPDestroyTexture(sp);
    TVPRequestPresent();
}

} // namespace krkrwgpu3
