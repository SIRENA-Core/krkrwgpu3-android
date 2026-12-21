#pragma once

// iTVPTexture2D implementation backed by the current krkrwgpu3 render backend
// (software / wgpu) with a CPU shadow.  Used by the motionplayer compatibility
// render layer so existing reference code that creates/updates/reads
// iTVPTexture2D objects continues to work unchanged.

#include <cstdint>
#include <vector>

#include "tjsCommHead.h"
#include "RenderManager.h"

namespace krkrwgpu3 {
class iTVPRenderBackend;
}

namespace motion {

class BackendTexture2D final : public iTVPTexture2D {
public:
    BackendTexture2D(tjs_uint width,
                     tjs_uint height,
                     TVPTextureFormat::e format,
                     const void* pixels,
                     int pitch,
                     bool staticTexture);
    // Wraps an existing backend render target handle (borrowed; the caller
    // keeps owning/destroying it).  No CPU shadow is allocated up front.
    BackendTexture2D(void* externalTarget, tjs_uint width, tjs_uint height);
    static BackendTexture2D* CreateTargetWrapper(void* externalTarget,
                                                 tjs_uint width,
                                                 tjs_uint height);
    ~BackendTexture2D() override;

    // iTVPTexture2D
    TVPTextureFormat::e GetFormat() const override { return TVPTextureFormat::RGBA; }
    const void* GetScanLineForRead(tjs_uint l) override;
    const void* GetPixelData() override;
    void* GetScanLineForWrite(tjs_uint l) override;
    tjs_int GetPitch() const override { return Width * 4; }
    void Update(const void* pixel,
                TVPTextureFormat::e format,
                int pitch,
                const tTVPRect& rc) override;
    uint32_t GetPoint(int x, int y) override;
    void SetPoint(int x, int y, uint32_t clr) override;
    bool IsStatic() override { return StaticTexture; }
    bool IsOpaque() override { return false; }
    bool GetTextureData(void* picData, tjs_int& pic_pitch) override;
    bool GetScale(float& x, float& y) override
    {
        x = 1.f;
        y = 1.f;
        return true;
    }
    bool IsCPUResident() const override { return true; }
    void* GetTextureHandle() override { return nullptr; }
    void* LockCPURead() override { return const_cast<void*>(GetPixelData()); }
    void UnlockCPU() override {}
    void MarkCPUModified() override { TextureDirty = true; }
    void InvalidateCPUCache() override {}
    void SetSize(unsigned int w, unsigned int h) override;

    // ---- compatibility layer helpers ----
    // Backend texture handle for sampling (uploads pending CPU shadow).
    void* EnsureSamplingHandle();
    // Lazily converts this texture into a backend render target and returns
    // the backend target handle.
    void* EnsureRenderTarget();
    // Upload CPU shadow if it was modified after the target was created.
    void PrepareTargetForDraw();
    // Called after the backend drew into this target: CPU shadow is stale.
    void InvalidateShadowFromBackend();
    bool IsRenderTarget() const { return TargetMode; }
    const std::vector<uint8_t>& ShadowData() const { return Shadow; }

private:
    friend class CompatRenderManager;

    krkrwgpu3::iTVPRenderBackend* ResolveBackend();
    void EnsureShadowStorage();
    bool EnsureShadowValid();
    void CreateTextureResourceIfNeeded();
    void UploadShadowToTexture();
    void CopyPixelsIntoShadow(const void* pixels,
                              TVPTextureFormat::e format,
                              int pitch,
                              int dstX,
                              int dstY,
                              int width,
                              int height);

    krkrwgpu3::iTVPRenderBackend* Backend = nullptr;
    void* TextureHandle = nullptr;
    void* TargetHandle = nullptr;
    void* TargetSamplingHandle = nullptr;
    bool TargetMode = false;
    bool OwnsTarget = true;
    bool StaticTexture = false;
    bool ShadowValid = true;
    bool TextureDirty = false;
    std::vector<uint8_t> Shadow;
};

} // namespace motion
