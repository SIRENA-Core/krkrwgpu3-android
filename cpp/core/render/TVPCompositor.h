#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "PlatformView.h"

//---------------------------------------------------------------------------
// Windows Compositor
//---------------------------------------------------------------------------
namespace krkrwgpu3
{
// 场景贴图的成分统计。用于决定「场景该怎么合成」——这一步**必须看内容**，
// 不能看"游戏是否在驱动 Live2D"（切换后驱动残留会让静态 CG 被误键成透明），
// 也不能只看"有没有纯黑占位"（本游戏实测场景 alpha 通道整片为 0，
// 颜色全在 RGB 里：此时按普通 alpha 绘制会整屏（含对话框）不可见）。
struct TVPSceneProbeStats
{
    float clearRatio = -1.0f;       // alpha < 8 的像素占比（alpha 通道不可用）
    float opaqueRatio = -1.0f;      // alpha > 200 的像素占比（alpha 通道可用）
    float opaqueBlackRatio = -1.0f; // 不透明且 rgb ≤ 4（CG 层的纯黑占位）
    float colorOnlyRatio = -1.0f;   // alpha < 8 但 max(rgb) > 8（颜色被零 alpha 藏住）
    float meanAlpha = -1.0f;
};

struct RenderCapabilities
{
    bool normalizedWindow = false;
    bool bottomUpReadback = false;
    bool sampleTargetAsWindow = false;
    bool cpuTarget = true;
    // DrawMesh vertices use NDC with y=+1 at the top row (wgpu); the software
    // and OpenGL mesh paths use y=-1 at the top row.
    bool meshNDCYUp = false;
};

class iTVPRenderBackend
{
public:
    virtual ~iTVPRenderBackend() = default;
    virtual const char* GetName() const = 0;
    virtual RenderCapabilities Capabilities() const { return {}; }
    virtual void BeginFrame(int winWidth, int winHeight) = 0;
    virtual void EndFrame() = 0;
    virtual void* CreateWindowTexture(int width, int height) = 0;
    virtual bool UpdateWindowTexture(void* handle,
                                     const uint8_t* buff,
                                     int width,
                                     int height,
                                     int pitch,
                                     int updateX,
                                     int updateY,
                                     int updateWidth,
                                     int updateHeight) = 0;
    virtual void DestroyWindowTexture(void* handle) = 0;
    virtual void DrawWindowTexture(void* handle,
                                   float posX,
                                   float posY,
                                   float width,
                                   float height) = 0;
    // 以「预乘 alpha」合成方式把纹理叠加到当前帧缓冲（用于叠加已预乘的离屏内容，
    // 如 Live2D 模型 target）。GL 用 ONE / ONE_MINUS_SRC_ALPHA。
    virtual void DrawWindowTexturePremultiplied(void* handle,
                                                float posX,
                                                float posY,
                                                float width,
                                                float height)
    {
        DrawWindowTexture(handle, posX, posY, width, height);
    }
    // 以「直通 alpha」合成方式叠加（dst = src*src.a + dst*(1-src.a)），
    // 用于把含透明区的场景贴图盖在已绘内容之上（underlay 路径）。
    virtual void DrawWindowTextureStraightAlpha(void* handle,
                                                float posX,
                                                float posY,
                                                float width,
                                                float height)
    {
        DrawWindowTexture(handle, posX, posY, width, height);
    }
    // 以「滤色(screen)：dst = src + dst*(1-src)」把场景贴图叠到已绘内容上。
    // 游戏提交的场景已把半透明对话框压在纯黑背景上（纯黑=Live2D CG 层占位区）：
    // screen 下纯黑处完全露出模型，半透明对话框按自身亮度保留底下的 CG。
    virtual void DrawWindowTextureScreen(void* handle,
                                         float posX,
                                         float posY,
                                         float width,
                                         float height)
    {
        DrawWindowTextureStraightAlpha(handle, posX, posY, width, height);
    }
    // 探测场景贴图成分；返回值保留给"是否含大片不透明纯黑占位"。
    // 实现可自行节流（无需每帧精确）。
    virtual bool ProbeSceneTexture(void* handle, TVPSceneProbeStats& stats)
    {
        (void)handle;
        return false;
    }
    virtual bool CopyTexture(TVPSprite* sp,
                             uintptr_t sourceTexture,
                             int sourceWidth,
                             int sourceHeight,
                             int updateX,
                             int updateY,
                             int updateWidth,
                             int updateHeight)
    {
        return false;
    }
    virtual bool IsWindowAliasedTarget(uint64_t resourceId) const
    {
        (void)resourceId;
        return false;
    }
    virtual bool InvalidateWindowAlias(uint64_t resourceId,
                                       const uint8_t* fallbackPixels = nullptr,
                                       int fallbackWidth = 0,
                                       int fallbackHeight = 0,
                                       int fallbackPitch = 0)
    {
        (void)resourceId;
        (void)fallbackPixels;
        (void)fallbackWidth;
        (void)fallbackHeight;
        (void)fallbackPitch;
        return true;
    }
    // Force-detach a window alias before destroying the target, even when the
    // content-preserving copy failed. The window falls back to its texture.
    virtual void ClearWindowAlias(uint64_t resourceId) { (void)resourceId; }

    virtual void* CreateTarget(int width, int height) = 0;
    virtual void DestroyTarget(void* target) = 0;
    virtual void SetTarget(void* target) = 0;
    virtual void ClearTarget(bool clearColor) = 0;
    virtual uint8_t* LockTarget(void* target, int& pitch) = 0;
    virtual void UnlockTarget(void* target) = 0;
    // 目标作为可采样纹理使用（GPU 纹理可直接作为绘制目标；返回的句柄
    // 可传给 DrawMesh 的 texture 参数与 SetMask）。GL 返回 FBO 颜色纹理，
    // Vulkan 返回目标自身（其图像视图），软渲染返回目标自身（其缓冲）。
    virtual void* GetTargetTexture(void* target) = 0;
    // 直接更新目标内容（整幅上传；用于 GPU 纹理的像素上传）。
    // GL 走 glTexSubImage2D，Vulkan 走 staging buffer + copy，
    // 软渲染直接写缓冲。调用后目标内容立即可作为采样/回读源。
    virtual bool UpdateTargetTexture(void* target,
                                     const uint8_t* pixels,
                                     int width,
                                     int height,
                                     int pitch) = 0;

    virtual void* CreateTexture(int width, int height) = 0;
    virtual bool UpdateTexture(void* texture,
                               const uint8_t* pixels,
                               int width,
                               int height,
                               int pitch) = 0;
    virtual void DestroyTexture(void* texture) = 0;
    // ETC2 压缩贴图上传（Live2D KTX 用）：data 为 KTX1 纹理体（各 mip 4 字节对齐，
    // 依次为 mip0..mipN-1，ETC2 4bpp 块编码）。不支持时返回 nullptr（调用方可软件解压）。
    virtual void* CreateETC2Texture(int width,
                                    int height,
                                    int mipLevels,
                                    const uint8_t* data)
    {
        (void)width;
        (void)height;
        (void)mipLevels;
        (void)data;
        return nullptr;
    }
    // 读取一般贴图像素（SW=CPU 缓冲零拷贝；GPU 后端返回 nullptr，GPU 走别名路径）
    virtual uint8_t* LockTexture(void* texture, int& pitch) { return nullptr; }

    // 蒙版：绑定蒙版目标（alpha >= 128 为有效像素）；nullptr 关闭蒙版
    virtual void SetMask(void* maskTarget) = 0;
    // 蒙版反转（Live2D 反向遮罩：遮罩 alpha 低处才绘制）。默认不支持则忽略。
    virtual void SetMaskInverted(bool inverted) { (void)inverted; }
    virtual void SetBlendMode(int mode, const float* uniformColor = nullptr) = 0;
    // 网格混合码（SetBlendMode 用；emoteplayer 与 Live2D 共用）：
    //   0/3 = alpha（非预乘）        1/4 = 乘性（旧约定）
    //   21  = uniform color          6   = 跳过绘制
    //   L2D_* = Live2D 预乘语义（源颜色须预乘 alpha，片元阶段乘 alpha）
    enum MeshBlendCode
    {
        MBC_PMA_NORMAL = 30, // GL_ONE, GL_ONE_MINUS_SRC_ALPHA
        MBC_PMA_ADD = 31,    // GL_ONE, GL_ONE
        MBC_PMA_MUL = 32,    // GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA
    };
    virtual void DrawMesh(const float* vertices,
                          int vertexCount,
                          const uint16_t* indices,
                          int indexCount,
                          void* texture,
                          float opacity,
                          const float* colorModulation = nullptr) = 0;

    // ---- MotionPlayer (E-mote) 绘制能力扩展 ----
    // 默认空实现；未调用这些接口时原有绘制行为完全不变。
    //
    // DrawMesh 与 MotionBlend 的约定：
    //   Motion 兼容层把 packedColor（RGBA 各通道乘数，含 opacity 在 A 通道：
    //   R = bits0..7, G = 8..15, B = 16..23, A = 24..31，各通道按 /255 归一化）
    //   转成 colorModulation 传给 DrawMesh，并把 opacity 传 1.0f。纹理先按
    //   colorModulation 各通道调制（等效 GL 着色器 `s *= color`），再参与下述
    //   混合/alpha test；alpha test 与混合均发生在调制之后。
    //
    // SetMotionBlend 选择随后 DrawMesh 的混合模式（MotionBlendMode 枚举）；
    // 调用 SetBlendMode（旧混合码）会退出 motion 混合路径，恢复旧行为。
    // SetAlphaTest / SetStencil 状态作用于随后 DrawMesh，直到再次修改或
    // EndStencil / BeginStencil 重置。
    enum MotionBlendMode
    {
        MOTION_BLEND_ALPHA = 0,     // 参照 AlphaBlend_color_a（GL_FUNC_ADD, SRC_ALPHA,
                                    // ONE_MINUS_SRC_ALPHA, ONE, ONE_MINUS_SRC_ALPHA）
        MOTION_BLEND_ALPHA_ADD = 1, // 参照 AlphaBlend_color（GL_SRC_ALPHA, ONE_MINUS_SRC_ALPHA,
                                    // ZERO, ONE；按需保留）
        MOTION_BLEND_PS_ADD = 2,    // 参照 PsAddBlend_color
        MOTION_BLEND_PS_SUB = 3,    // 参照 PsSubBlend_color
        MOTION_BLEND_PS_MUL = 4,    // 参照 PsMulBlend_color
        MOTION_BLEND_PS_SCREEN = 5, // 参照 PsScreenBlend_color
    };
    // 当前后端是否支持上述 motion 能力（软件与 wgpu 均返回 true）。
    virtual bool SupportsMotionPipeline() const { return false; }
    // 清空 target 的 stencil 缓冲并关闭 stencil 测试；target 为后端目标句柄
    // （与 SetTarget 同值）。
    virtual void BeginStencil(void* target) { (void)target; }
    // 语义严格对应参照 MotionRenderBackend.cpp applyStencilState_guess（GL 语义）：
    //   writeRef != 0：开启测试（LEQUAL, ref=writeRef, mask=255）；maskRef != 0 时写入掩码
    //     maskRef（REPLACE），否则 KEEP
    //   writeRef == 0 && maskRef != 0：开启测试（ALWAYS, ref=maskRef, mask=255），写入掩码
    //     maskRef（REPLACE）
    //   writeRef == 0 && maskRef == 0：关闭测试
    // 写入按 GL 规则：(old & ~maskRef) | (value & maskRef)，测试通过才写入。
    virtual void SetStencil(unsigned char maskRef, unsigned char writeRef)
    {
        (void)maskRef;
        (void)writeRef;
    }
    // 结束 stencil 阶段并关闭 stencil 测试。
    virtual void EndStencil() {}
    // 选择 motion 混合模式（MotionBlendMode 枚举）；作用于后续 DrawMesh。
    virtual void SetMotionBlend(int mode) { (void)mode; }
    // <=0 关闭；否则对颜色调制后的 src.a < threshold 的片元丢弃（参照
    // RenderManager_ogl.cpp AlphaTest：threshold 为 0..255 尺度，等价于
    // 归一化 alpha < threshold / 255.0）。丢弃发生在 stencil/颜色写入之前。
    virtual void SetAlphaTest(int threshold) { (void)threshold; }

    // ---- Layer 合成（图层合成路径，供 DrawDeviceD3D 的 GPU RenderManager 使用）----
    // 与 2D 网格（DrawMesh，emoteplayer 用）的区别：混合公式遵循软件 RenderManager
    // （gl/tvpgl.cpp 的 bm* 方法语义），而非 emoteplayer 的混合约定。GL/VK/SW
    // 三个后端实现与软件合成保持一致（允许 ±1 舍入误差）。
    //
    // opacity 为 0..1 的浮点（对应软件方法 0..255 的 opacity 参数，后端内部换算）。
    enum LayerBlendMethod
    {
        LBM_COPY = 0,       // dest = src（直写，含 alpha）
        LBM_ALPHA = 1,      // dest = dest + (src - dest) * ((src.a * opa8) >> 8) >> 8（全通道）
        LBM_CONSTALPHA = 2, // dest = dest + (src - dest) * opa8 >> 8（源视为不透明）
        LBM_ADD = 3,        // dest = sat(dest + s)；s.RGB = src.RGB * opa8 >> 8，s.A = 0
        LBM_SUB = 4,        // dest = sat(dest - s)；s.RGB = 255-(255-src.RGB)*opa8>>8，s.A = src.A
        LBM_MUL = 5,        // dest.RGB = dest.RGB * s.RGB >> 8（s 同 SUB），dest.A = 0
        LBM_MUL_HDA = 6,    // 同 LBM_MUL，dest.A 保留
        LBM_FILL = 7,       // dest = uniformColor（直写，含 alpha；opacity 忽略）
        LBM_COPYCOLOR = 8,  // dest = (dest & 0xff000000) | (src & 0x00ffffff)
        LBM_COPYOPAQUE = 9, // dest = src | 0xff000000
        LBM_COPYMASK = 10,  // dest = (dest & 0x00ffffff) | (src & 0xff000000)
    };
    // 设置图层合成混合状态（作用于当前目标；uniformColor 仅 LBM_FILL 使用）
    virtual void LayerSetBlend(int method, float opacity, const float* uniformColor = nullptr) = 0;
    // 在当前目标上绘制源贴图矩形（目标像素坐标；uv0/uv1 为归一化源矩形）。
    // 坐标约定与 DrawDeviceD3D 的合成路径一致：内容 y 向下，内容顶(t=0)
    // 映射到 NDC -1（GL/VK/SW 三后端回读结果一致）。
    virtual void LayerDrawRect(void* texture,
                               float x,
                               float y,
                               float w,
                               float h,
                               float u0 = 0.0f,
                               float v0 = 0.0f,
                               float u1 = 1.0f,
                               float v1 = 1.0f) = 0;

    // 后端信息采集（GL 的厂商/版本/扩展日志等），无操作默认实现
    virtual void FetchInfo() {}
    virtual void Shutdown() {}
    // Drop reclaimable scratch buffers owned by the backend on compact.
    virtual void ReleaseCompactCaches() {}
};

void TVPInitializeRenderBackend();
void TVPShutdownRenderBackend();
iTVPRenderBackend* TVPGetRenderBackend();

bool CheckWindowProgram();
void fetchGLInfo();
TVPSprite* KRKR_Get_Current_Sprite();
// 贴图管理
void TVPJoinTexture(TVPSprite* sp);
void TVPDepartTexture(TVPSprite* sp);
// 渲染函数
void TVPRenderOnce(int winWidth, int winHeight);
// 预 present 钩子：在 TVPRenderOnce 绘制 currentSprite 之前调用，供插件
// （如 Live2D）把内容合成进当前画面（此时 KAG 合成器已完成本帧图层绘制）
typedef void (*TVPPrePresentHook)();
void TVPSetPrePresentHook(TVPPrePresentHook hook);
// 叠加钩子：在 TVPRenderOnce 画完 currentSprite 与 overlay 之后、swap 之前调用。
// rect 为 currentSprite 在窗口中的实际绘制矩形（已含 letterbox 与缩放），
// 插件（如 Live2D）据此把模型画面叠加到场景之上，且不干扰游戏自身图层更新。
typedef void (*TVPOverlayPresentHook)(int winWidth, int winHeight, float x, float y, float w,
                                      float h);
void TVPSetOverlayPresentHook(TVPOverlayPresentHook hook);
// 下层钩子：在 TVPRenderOnce 画 currentSprite **之前**调用（rect 同 overlay 语义）。
// 供 Live2D 这类"CG 层"插件把模型画在场景之下：KAG 场景在模型区域是透明的
// （游戏把该区域留给 Live2D 层），随后场景（含对话框）以 alpha 混合覆盖其上，
// 因此对话框等 UI 天然位于模型之上。注册后场景贴图改为带 alpha 混合绘制。
typedef void (*TVPUnderlayPresentHook)(int winWidth, int winHeight, float x, float y, float w,
                                       float h);
void TVPSetUnderlayPresentHook(TVPUnderlayPresentHook hook);
// 由下层钩子每帧调用：本帧是否真的画了 CG 层内容。
// 仅当为 true 时，场景贴图才按「纯黑视为透明」绘制（露出下方模型）；
// 否则场景按不透明绘制，避免普通场景的黑色区域被误当透明。
void TVPSetUnderlayPresented(bool presented);
void TVPMarkEmoteLayer();
// Live2D 插件合成帧计数（诊断用：门控 FBO0 截屏在 CG 场景触发）
extern int g_l2dCompositeCount;
// Live2D 插件最近一次把模型帧回填进游戏 KAG 图层的时间戳（TVPGetRoughTickCount）。
// 非零且新鲜时说明游戏自身的图层桥已在工作，插件的 underlay 叠加必须让位，
// 否则同一模型会被画两遍（对话框/转场/触摸判定的归属也随之出错）。
extern uint64_t g_l2dBridgeBlitTick;
// 游戏最近一次驱动 Live2D 的时间戳（render/图层回填）。合成器用它判定
// "当前是动态 CG 场景"，据此决定是否应用 underlay 叠加与场景合成方式。
extern uint64_t g_l2dActiveTick;
// The SDL software presenter is driven by a high-frequency application loop.
// Keep presentation demand separate from that loop so an unchanged scene does
// not continuously clear, draw and present the same frame.
void TVPRequestPresent();
bool TVPConsumePresentRequest();
void TVPCreateTexture(TVPSprite& sp);
bool TVPUpdateTexture(TVPSprite* sp,
                      uint8_t* buff,
                      int width,
                      int height,
                      int pitch,
                      int updateX = 0,
                      int updateY = 0,
                      int updateWidth = -1,
                      int updateHeight = -1);
bool TVPCopyTexture(TVPSprite* sp,
                    uintptr_t sourceTexture,
                    int sourceWidth,
                    int sourceHeight,
                    int updateX,
                    int updateY,
                    int updateWidth,
                    int updateHeight);
void TVPDestroyTexture(TVPSprite* sp);
bool TVPIsWindowAliasedTarget(uint64_t resourceId);
bool TVPInvalidateWindowAlias(uint64_t resourceId,
                              const uint8_t* fallbackPixels = nullptr,
                              int fallbackWidth = 0,
                              int fallbackHeight = 0,
                              int fallbackPitch = 0);
void TVPClearWindowAlias(uint64_t resourceId);
void TVPClearAllTexture();
} // namespace krkrwgpu3
