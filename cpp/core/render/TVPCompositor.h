#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "PlatformView.h"

//---------------------------------------------------------------------------
// Windows Compositor
//---------------------------------------------------------------------------
namespace krkrsdl3
{
class iTVPRenderBackend
{
public:
    virtual ~iTVPRenderBackend() = default;
    virtual const char* GetName() const = 0;
    virtual bool IsHardware() const { return false; }
    virtual void BeginFrame(int winWidth, int winHeight) = 0;
    virtual void EndFrame() = 0;
    virtual void* CreateWindowTexture(int width, int height) = 0;
    virtual void UpdateWindowTexture(void* handle,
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
    virtual void UpdateTargetTexture(void* target,
                                     const uint8_t* pixels,
                                     int width,
                                     int height,
                                     int pitch) = 0;

    virtual void* CreateTexture(int width, int height) = 0;
    virtual void UpdateTexture(void* texture,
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
    virtual void SetBlendMode(int mode, const float* uniformColor = nullptr) = 0;
    virtual void DrawMesh(const float* vertices,
                          int vertexCount,
                          const uint16_t* indices,
                          int indexCount,
                          void* texture,
                          float opacity,
                          const float* colorModulation = nullptr) = 0;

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
};

void TVPInitializeRenderBackend();
void TVPShutdownRenderBackend();
iTVPRenderBackend* TVPGetRenderBackend();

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
// Live2D 插件合成帧计数（诊断用：门控 FBO0 截屏在 CG 场景触发）
extern int g_l2dCompositeCount;
// The SDL software presenter is driven by a high-frequency application loop.
// Keep presentation demand separate from that loop so an unchanged scene does
// not continuously clear, draw and present the same frame.
void TVPRequestPresent();
bool TVPConsumePresentRequest();
void TVPCreateTexture(TVPSprite& sp);
void TVPUpdateTexture(TVPSprite* sp,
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
void TVPClearAllTexture();
} // namespace krkrsdl3
