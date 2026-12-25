#include "BackendTexture2D.h"

#include <algorithm>
#include <cstring>

#include "TVPCompositor.h"

namespace motion {

namespace {
    inline int ClampInt(int v, int lo, int hi) {
        return v < lo ? lo : (v > hi ? hi : v);
    }
} // namespace

BackendTexture2D::BackendTexture2D(tjs_uint width,
                                   tjs_uint height,
                                   TVPTextureFormat::e format,
                                   const void* pixels,
                                   int pitch,
                                   bool staticTexture)
    : iTVPTexture2D(static_cast<tjs_int>(width), static_cast<tjs_int>(height)),
      StaticTexture(staticTexture) {
    if (Width <= 0)
        Width = 1;
    if (Height <= 0)
        Height = 1;
    EnsureShadowStorage();
    if (pixels) {
        CopyPixelsIntoShadow(pixels, format, pitch, 0, 0, Width, Height);
    }
    if (!pixels && !staticTexture) {
        // Empty mutable textures (D3DAdaptor target etc.) need no upload yet.
    }
    TextureDirty = pixels != nullptr;
}

BackendTexture2D::BackendTexture2D(void* externalTarget,
                                   tjs_uint width,
                                   tjs_uint height)
    : iTVPTexture2D(static_cast<tjs_int>(width), static_cast<tjs_int>(height)),
      StaticTexture(true) {
    if (Width <= 0)
        Width = 1;
    if (Height <= 0)
        Height = 1;
    TargetHandle = externalTarget;
    OwnsTarget = false;
    TargetMode = externalTarget != nullptr;
    ShadowValid = false;
    TextureDirty = false;
    if (TargetMode && ResolveBackend())
        TargetSamplingHandle = Backend->GetTargetTexture(TargetHandle);
}

BackendTexture2D* BackendTexture2D::CreateTargetWrapper(void* externalTarget,
                                                        tjs_uint width,
                                                        tjs_uint height) {
    if (!externalTarget)
        return nullptr;
    return new BackendTexture2D(externalTarget, width, height);
}

BackendTexture2D::~BackendTexture2D() {
    if (Backend) {
        if (TextureHandle) {
            Backend->DestroyTexture(TextureHandle);
            TextureHandle = nullptr;
        }
        if (TargetHandle && OwnsTarget) {
            Backend->DestroyTarget(TargetHandle);
        }
        TargetHandle = nullptr;
    }
}

krkrwgpu3::iTVPRenderBackend* BackendTexture2D::ResolveBackend() {
    if (!Backend) {
        Backend = krkrwgpu3::TVPGetRenderBackend();
    }
    return Backend;
}

void BackendTexture2D::EnsureShadowStorage() {
    const size_t needed = static_cast<size_t>(Width) * static_cast<size_t>(Height) * 4u;
    if (Shadow.size() != needed) {
        Shadow.assign(needed, 0);
    }
}

void BackendTexture2D::CopyPixelsIntoShadow(const void* pixels,
                                            TVPTextureFormat::e format,
                                            int pitch,
                                            int dstX,
                                            int dstY,
                                            int width,
                                            int height) {
    if (!pixels || width <= 0 || height <= 0) {
        return;
    }
    EnsureShadowStorage();
    const int srcBpp = format == TVPTextureFormat::Gray
        ? 1
        : (format == TVPTextureFormat::RGB ? 3 : 4);
    const int srcPitch = pitch > 0 ? pitch : width * srcBpp;
    const auto* srcBase = static_cast<const uint8_t*>(pixels);
    const int copyX0 = std::max(dstX, 0);
    const int copyX1 = std::min(dstX + width, static_cast<int>(Width));
    if (copyX0 >= copyX1) {
        return;
    }
    for (int y = 0; y < height; ++y) {
        const int dy = dstY + y;
        if (dy < 0 || dy >= Height) {
            continue;
        }
        const uint8_t* srcRow = srcBase + static_cast<size_t>(y) * srcPitch;
        uint8_t* dstRow = Shadow.data() + static_cast<size_t>(dy) * Width * 4;
        if (srcBpp == 4) {
            std::memcpy(dstRow + static_cast<size_t>(copyX0) * 4,
                        srcRow + static_cast<size_t>(copyX0 - dstX) * 4,
                        static_cast<size_t>(copyX1 - copyX0) * 4);
            continue;
        }
        for (int x = 0; x < width; ++x) {
            const int dx = dstX + x;
            if (dx < 0 || dx >= Width) {
                continue;
            }
            uint8_t r, g, b, a;
            if (srcBpp == 1) {
                const uint8_t v = srcRow[x];
                r = g = b = v;
                a = 255;
            } else if (srcBpp == 3) {
                r = srcRow[x * 3 + 0];
                g = srcRow[x * 3 + 1];
                b = srcRow[x * 3 + 2];
                a = 255;
            } else {
                r = srcRow[x * 4 + 0];
                g = srcRow[x * 4 + 1];
                b = srcRow[x * 4 + 2];
                a = srcRow[x * 4 + 3];
            }
            uint8_t* dst = dstRow + static_cast<size_t>(dx) * 4;
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
            dst[3] = a;
        }
    }
}

bool BackendTexture2D::EnsureShadowValid() {
    EnsureShadowStorage();
    if (!TargetMode || ShadowValid) {
        return true;
    }
    if (TextureDirty) {
        // CPU-side writes have not been uploaded yet; the shadow is
        // authoritative and must not be overwritten by a GPU readback.
        ShadowValid = true;
        return true;
    }
    if (!ResolveBackend() || !TargetHandle) {
        return false;
    }
    int pitch = 0;
    uint8_t* src = Backend->LockTarget(TargetHandle, pitch);
    if (!src) {
        return false;
    }
    const int rowBytes = Width * 4;
    for (int y = 0; y < Height; ++y) {
        std::memcpy(Shadow.data() + static_cast<size_t>(y) * rowBytes,
                    src + static_cast<size_t>(y) * std::max(pitch, rowBytes),
                    static_cast<size_t>(rowBytes));
    }
    Backend->UnlockTarget(TargetHandle);
    ShadowValid = true;
    return true;
}

void BackendTexture2D::CreateTextureResourceIfNeeded() {
    if (TextureHandle || TargetMode) {
        return;
    }
    if (!ResolveBackend()) {
        return;
    }
    TextureHandle = Backend->CreateTexture(Width, Height);
    if (TextureHandle) {
        TextureDirty = true;
    }
}

void BackendTexture2D::UploadShadowToTexture() {
    if (!TextureHandle || !ResolveBackend()) {
        return;
    }
    EnsureShadowStorage();
    if (!Backend->UpdateTexture(TextureHandle, Shadow.data(), Width, Height, Width * 4))
        return;
    TextureDirty = false;
}

const void* BackendTexture2D::GetScanLineForRead(tjs_uint l) {
    if (!EnsureShadowValid())
        return nullptr;
    EnsureShadowStorage();
    if (static_cast<int>(l) < 0 || static_cast<int>(l) >= Height) {
        return Shadow.data();
    }
    return Shadow.data() + static_cast<size_t>(l) * Width * 4;
}

const void* BackendTexture2D::GetPixelData() {
    if (!EnsureShadowValid())
        return nullptr;
    EnsureShadowStorage();
    return Shadow.data();
}

void* BackendTexture2D::GetScanLineForWrite(tjs_uint l) {
    if (!EnsureShadowValid())
        return nullptr;
    EnsureShadowStorage();
    TextureDirty = true;
    if (static_cast<int>(l) < 0 || static_cast<int>(l) >= Height) {
        return Shadow.data();
    }
    return Shadow.data() + static_cast<size_t>(l) * Width * 4;
}

void BackendTexture2D::Update(const void* pixel,
                              TVPTextureFormat::e format,
                              int pitch,
                              const tTVPRect& rc) {
    const int x = rc.left;
    const int y = rc.top;
    const int w = rc.get_width();
    const int h = rc.get_height();
    if (!pixel || w <= 0 || h <= 0) {
        return;
    }
    if (TargetMode && !ShadowValid) {
        const bool fullOverwrite =
            x <= 0 && y <= 0 && x + w >= Width && y + h >= Height;
        if (!fullOverwrite && !EnsureShadowValid())
            return;
    }
    CopyPixelsIntoShadow(pixel, format, pitch, x, y, w, h);
    ShadowValid = true;
    TextureDirty = true;
}

uint32_t BackendTexture2D::GetPoint(int x, int y) {
    if (x < 0 || y < 0 || x >= Width || y >= Height) {
        return 0;
    }
    if (!EnsureShadowValid())
        return 0;
    EnsureShadowStorage();
    uint32_t value = 0;
    std::memcpy(&value,
                Shadow.data() + (static_cast<size_t>(y) * Width + x) * 4,
                sizeof(value));
    return value;
}

void BackendTexture2D::SetPoint(int x, int y, uint32_t clr) {
    if (x < 0 || y < 0 || x >= Width || y >= Height) {
        return;
    }
    if (!EnsureShadowValid())
        return;
    EnsureShadowStorage();
    std::memcpy(Shadow.data() + (static_cast<size_t>(y) * Width + x) * 4,
                &clr, sizeof(clr));
    TextureDirty = true;
}

bool BackendTexture2D::GetTextureData(void* picData, tjs_int& pic_pitch) {
    if (!EnsureShadowValid()) {
        if (picData)
            *static_cast<void**>(picData) = nullptr;
        pic_pitch = 0;
        return false;
    }
    EnsureShadowStorage();
    if (picData) {
        *static_cast<void**>(picData) = Shadow.data();
    }
    pic_pitch = Width * 4;
    return false;
}

void BackendTexture2D::SetSize(unsigned int w, unsigned int h) {
    if (ResolveBackend()) {
        if (TextureHandle) {
            Backend->DestroyTexture(TextureHandle);
            TextureHandle = nullptr;
        }
        if (TargetHandle) {
            if (OwnsTarget)
                Backend->DestroyTarget(TargetHandle);
            TargetHandle = nullptr;
        }
    }
    TargetSamplingHandle = nullptr;
    TargetMode = false;
    OwnsTarget = true;
    Width = static_cast<tjs_int>(w > 0 ? w : 1);
    Height = static_cast<tjs_int>(h > 0 ? h : 1);
    Shadow.assign(static_cast<size_t>(Width) * Height * 4u, 0);
    ShadowValid = true;
    TextureDirty = false;
}

void* BackendTexture2D::EnsureSamplingHandle() {
    if (!ResolveBackend()) {
        return nullptr;
    }
    if (TargetMode) {
        if (!PrepareTargetForDraw())
            return nullptr;
        if (!TargetSamplingHandle) {
            TargetSamplingHandle = Backend->GetTargetTexture(TargetHandle);
        }
        return TargetSamplingHandle;
    }
    CreateTextureResourceIfNeeded();
    if (!TextureHandle) {
        return nullptr;
    }
    if (TextureDirty) {
        UploadShadowToTexture();
        if (TextureDirty)
            return nullptr;
    }
    return TextureHandle;
}

void* BackendTexture2D::EnsureRenderTarget() {
    if (!ResolveBackend()) {
        return nullptr;
    }
    if (TargetMode) {
        if (!PrepareTargetForDraw())
            return nullptr;
        return TargetHandle;
    }
    if (!EnsureShadowValid())
        return nullptr;
    EnsureShadowStorage();
    void* target = Backend->CreateTarget(Width, Height);
    if (!target) {
        return nullptr;
    }
    if (!Backend->UpdateTargetTexture(target, Shadow.data(), Width, Height, Width * 4))
    {
        Backend->DestroyTarget(target);
        return nullptr;
    }
    if (TextureHandle) {
        Backend->DestroyTexture(TextureHandle);
        TextureHandle = nullptr;
    }
    TargetHandle = target;
    TargetSamplingHandle = Backend->GetTargetTexture(target);
    TargetMode = true;
    ShadowValid = true;
    TextureDirty = false;
    return TargetHandle;
}

bool BackendTexture2D::PrepareTargetForDraw() {
    if (!TargetMode || !TargetHandle || !ResolveBackend()) {
        return false;
    }
    if (TextureDirty) {
        if (!EnsureShadowValid())
            return false;
        if (!Backend->UpdateTargetTexture(TargetHandle, Shadow.data(), Width, Height,
                                         Width * 4))
            return false;
        TextureDirty = false;
        ShadowValid = true;
    }
    return true;
}

void BackendTexture2D::InvalidateShadowFromBackend() {
    if (TargetMode) {
        ShadowValid = false;
        TextureDirty = false;
    }
}

} // namespace motion
