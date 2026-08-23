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
    virtual void* GetTargetTexture(void* target) = 0;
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
    virtual void SetMask(void* maskTarget) = 0;
    virtual void SetBlendMode(int mode, const float* uniformColor = nullptr) = 0;
    virtual void DrawMesh(const float* vertices,
                          int vertexCount,
                          const uint16_t* indices,
                          int indexCount,
                          void* texture,
                          float opacity) = 0;

    enum LayerBlendMethod
    {
        LBM_COPY = 0,
        LBM_ALPHA = 1,
        LBM_CONSTALPHA = 2,
        LBM_ADD = 3,
        LBM_SUB = 4,
        LBM_MUL = 5,
        LBM_MUL_HDA = 6,
        LBM_FILL = 7,
        LBM_COPYCOLOR = 8,
        LBM_COPYOPAQUE = 9,
        LBM_COPYMASK = 10,
    };
    virtual void LayerSetBlend(int method, float opacity, const float* uniformColor = nullptr) = 0;
    virtual void LayerDrawRect(void* texture,
                               float x,
                               float y,
                               float w,
                               float h,
                               float u0 = 0.0f,
                               float v0 = 0.0f,
                               float u1 = 1.0f,
                               float v1 = 1.0f) = 0;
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
