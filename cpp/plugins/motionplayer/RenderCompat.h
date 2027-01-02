#pragma once

// Compatibility render manager for the krkr2-web motionplayer port.
//
// The reference plugin talks to iTVPRenderManager / iTVPTexture2D and uses a
// private OpenGL manager.  The current project renders through
// krkrwgpu3::iTVPRenderBackend (software / wgpu), so CompatRenderManager
// implements the iTVPRenderManager surface used by motionplayer and forwards
// draw work to the current backend (including the W1 motion/stencil/alpha-test
// capabilities).

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "tjsCommHead.h"
#include "ComplexRect.h"
#include "RenderManager.h"

// GL enum fallbacks used only by dead/never-executed GPU reference branches
// (kept compiling because the current software path takes precedence).
#ifndef GL_ZERO
#define GL_ZERO 0
#endif
#ifndef GL_ONE
#define GL_ONE 1
#endif
#ifndef GL_SRC_ALPHA
#define GL_SRC_ALPHA 0x0302
#endif
#ifndef GL_ONE_MINUS_SRC_ALPHA
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#endif
#ifndef GL_FUNC_ADD
#define GL_FUNC_ADD 0x8006
#endif
#ifndef GL_MAX
#define GL_MAX 0x8008
#endif

namespace motion {

class BackendTexture2D;

class CompatRenderMethod final : public iTVPRenderMethod {
public:
    enum class Kind {
        MotionBlend,
        FillARGB,
        Bitmap,
        Script,
    };

    Kind MethodKind = Kind::MotionBlend;
    std::string MethodName;
    int BlendModeValue = 0; // iTVPRenderBackend::MotionBlendMode
    bool AlphaTestValue = false;
    int AlphaThreshold = 64;
    uint32_t PackedColor = 0xffffffffu;
    int OpacityValue = 255;
    bool HdaValue = false;
    int BitmapMethodValue = 0;
    int StretchTypeValue = 0;
    int BlendFuncs[5] = {0, 0, 0, 0, 0};

    int EnumParameterID(const char* name) override;
    void SetParameterUInt(int id, unsigned int Value) override;
    void SetParameterInt(int id, int Value) override;
    void SetParameterPtr(int id, const void* Value) override;
    void SetParameterFloat(int id, float Value) override;
    void SetParameterColor4B(int id, unsigned int clr) override;
    unsigned int GetParameterColor4B() const override { return PackedColor; }
    void SetParameterOpa(int id, int Value) override;
    int GetParameterOpa() const override { return AlphaThreshold; }
    void SetParameterFloatArray(int id, float* Value, int nElem) override;
    iTVPRenderMethod* SetBlendFuncSeparate(int func,
                                           int srcRGB,
                                           int dstRGB,
                                           int srcAlpha,
                                           int dstAlpha) override;
};

class CompatRenderManager final : public iTVPRenderManager {
public:
    CompatRenderManager();
    ~CompatRenderManager() override = default;

    // iTVPRenderManager
    iTVPTexture2D* CreateTexture2D(const void* pixel,
                                   int pitch,
                                   unsigned int w,
                                   unsigned int h,
                                   TVPTextureFormat::e format,
                                   int flags = RENDER_CREATE_TEXTURE_FLAG_ANY) override;
    iTVPTexture2D* CreateTexture2D(tTVPBitmap* bmp) override;
    iTVPTexture2D* CreateTexture2D(TJS::tTJSBinaryStream* s) override;
    iTVPTexture2D* CreateTexture2D(unsigned int neww,
                                   unsigned int newh,
                                   iTVPTexture2D* tex) override;

    iTVPRenderMethod* GetRenderMethod(const char* name, uint32_t* hint = nullptr) override;
    bool IsSoftware() override { return true; }
    const char* GetName() override { return "motion-compat"; }
    bool GetRenderStat(unsigned int& drawCount, uint64_t& vmemsize) override;
    bool GetTextureStat(iTVPTexture2D* texture, uint64_t& vmemsize) override;

    void BeginStencil(iTVPTexture2D* reftex) override;
    void EndStencil() override;
    void SetRenderTarget(iTVPTexture2D* target) override;

    int EnumParameterID(const char* name) override;
    void SetParameterUInt(int id, unsigned int Value) override;
    void SetParameterInt(int id, int Value) override;
    void SetParameterPtr(int id, const void* Value) override;
    void SetParameterFloat(int id, float Value) override;

    void OperateRect(iTVPRenderMethod* method,
                     iTVPTexture2D* tar,
                     iTVPTexture2D* reftar,
                     const tTVPRect& rctar,
                     const tRenderTexRectArray& textures) override;
    void OperateTriangles(iTVPRenderMethod* method,
                          int nTriangles,
                          iTVPTexture2D* target,
                          iTVPTexture2D* reftar,
                          const tTVPRect& rcclip,
                          const tTVPPointD* pttar,
                          const tRenderTexQuadArray& textures,
                          bool affineBlt) override;
    void OperatePerspective(iTVPRenderMethod* method,
                            int nQuads,
                            iTVPTexture2D* target,
                            iTVPTexture2D* reftar,
                            const tTVPRect& rcclip,
                            const tTVPPointD* pttar,
                            const tRenderTexQuadArray& textures) override;

    // Compatibility helpers used by MotionRenderBackend's stencil wrapper.
    void applyStencilState(unsigned char maskRef, unsigned char writeRef);

protected:
    iTVPRenderMethod* GetRenderMethodFromScript(const char* script,
                                                int nTex,
                                                unsigned int flags) override;

private:
    struct ProxyEntry {
        BackendTexture2D* Wrapper = nullptr;
        int Width = 0;
        int Height = 0;
        uint64_t LastUse = 0;
    };

    CompatRenderMethod* GetNamedMethod(const std::string& name);
    void* EnsureTargetHandle(iTVPTexture2D* target, bool reloadProxy);
    bool EnsureSourceHandle(iTVPTexture2D* source, void*& handle, int& width, int& height);
    void FlushProxyBackToOriginal(iTVPTexture2D* original, BackendTexture2D* proxy);
    void* EnsureDummyTexture();
    void NotifyTargetDrawn(iTVPTexture2D* target);
    void EvictLeastRecentTargetProxy();
    void EvictLeastRecentSourceProxy();
    iTVPRenderMethod* GetBitmapMethod(tjs_int opa, bool hda, int method);

    std::unordered_map<std::string, CompatRenderMethod*> MethodTable;
    // Proxy contents are fully reloaded and read back per draw, so target
    // proxies can be shared by matching dimensions instead of caching one GPU
    // target per transient layer texture pointer.
    std::unordered_map<uint64_t, ProxyEntry> TargetProxyTable;
    std::unordered_map<iTVPTexture2D*, ProxyEntry> SourceProxyTable;
    uint64_t ProxyUseClock = 0;
    iTVPTexture2D* SelectedTarget = nullptr;
    iTVPTexture2D* StencilTarget = nullptr;
    void* DummyTexture = nullptr;
    int StretchType = 0;
    unsigned int DrawCount = 0;
    std::vector<float> TriangleVerticesScratch;
    std::vector<uint16_t> TriangleIndicesScratch;
};

namespace render_backend_guess {
    iTVPRenderManager* getCompatRenderManager_guess();
    bool isCompatSoftware_guess();
    void compatApplyStencilState(unsigned char maskRef, unsigned char writeRef);
} // namespace render_backend_guess

} // namespace motion
