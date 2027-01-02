#include "RenderCompat.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "BackendTexture2D.h"
#include "LayerBitmap.h"
#include "TVPCompositor.h"

// CPU type value referenced by MotionBezierPatch.h (the current core keeps its
// own copy internal to CpuInfo.cpp).
extern "C" tjs_uint32 TVPCPUType = 0;

// Referenced by PlayerResource.cpp atlas packing.  The current core has no
// equivalent global; use a conservative default matching mobile GPUs.
unsigned int TVPMaxTextureSize = 4096;

namespace motion {

namespace {
    constexpr int kParamColor = 0;
    constexpr int kParamAlphaThreshold = 1;
    constexpr int kParamOpacity = 2;
    constexpr int kParamThreshold = 3;
    constexpr int kParamStretchType = 4;

    bool EndsWith(const std::string& value, const char* suffix) {
        const size_t len = std::strlen(suffix);
        return value.size() >= len &&
            value.compare(value.size() - len, len, suffix) == 0;
    }

    int MapBlendName(const std::string& name) {
        // Reference GL method names.
        if (name == "AlphaBlend_color_a" ||
            name == "AlphaBlend_color_a_AlphaTest")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_ALPHA;
        if (name == "AlphaBlend_color" ||
            name == "AlphaBlend_color_AlphaTest")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_ALPHA_ADD;
        if (name == "PsAddBlend_color" ||
            name == "PsAddBlend_color_AlphaTest")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_PS_ADD;
        if (name == "PsSubBlend_color" ||
            name == "PsSubBlend_color_AlphaTest")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_PS_SUB;
        if (name == "PsMulBlend_color" ||
            name == "PsMulBlend_color_AlphaTest")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_PS_MUL;
        if (name == "PsScreenBlend_color" ||
            name == "PsScreenBlend_color_AlphaTest")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_PS_SCREEN;

        // Software-manager bitmap method names (3-arg GetRenderMethod cache).
        if (name == "PsAddBlend" || name == "AddBlend" ||
            name == "AdditiveAlphaBlend" || name == "AdditiveAlphaBlend_a")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_PS_ADD;
        if (name == "PsSubBlend" || name == "SubBlend")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_PS_SUB;
        if (name == "PsMulBlend" || name == "PsMulBlend_HDA" ||
            name == "MulBlend" || name == "MulBlend_HDA")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_PS_MUL;
        if (name == "PsScreenBlend" || name == "ScreenBlend")
            return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_PS_SCREEN;
        return krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_ALPHA;
    }

    bool IsMotionMethodName(const std::string& name) {
        return name.find("_color") != std::string::npos;
    }

    struct ClipVertex {
        double x = 0.0;
        double y = 0.0;
        double u = 0.0;
        double v = 0.0;
    };

    inline bool InsideEdge(const ClipVertex& p, int edge, double bound) {
        switch (edge) {
            case 0: return p.x >= bound;
            case 1: return p.x <= bound;
            case 2: return p.y >= bound;
            case 3: return p.y <= bound;
            default: return true;
        }
    }

    ClipVertex IntersectEdge(const ClipVertex& a,
                             const ClipVertex& b,
                             int edge,
                             double bound) {
        ClipVertex out;
        double t = 0.0;
        if (edge == 0 || edge == 1) {
            const double denom = b.x - a.x;
            t = std::fabs(denom) > 1e-12 ? (bound - a.x) / denom : 0.0;
        } else {
            const double denom = b.y - a.y;
            t = std::fabs(denom) > 1e-12 ? (bound - a.y) / denom : 0.0;
        }
        out.x = a.x + (b.x - a.x) * t;
        out.y = a.y + (b.y - a.y) * t;
        out.u = a.u + (b.u - a.u) * t;
        out.v = a.v + (b.v - a.v) * t;
        if (edge == 0 || edge == 1)
            out.x = bound;
        else
            out.y = bound;
        return out;
    }

    void ClipPolygon(std::vector<ClipVertex>& poly, int edge, double bound) {
        if (poly.empty())
            return;
        std::vector<ClipVertex> out;
        out.reserve(poly.size() + 1);
        ClipVertex prev = poly.back();
        bool prevInside = InsideEdge(prev, edge, bound);
        for (const auto& cur : poly) {
            const bool curInside = InsideEdge(cur, edge, bound);
            if (curInside) {
                if (!prevInside)
                    out.push_back(IntersectEdge(prev, cur, edge, bound));
                out.push_back(cur);
            } else if (prevInside) {
                out.push_back(IntersectEdge(prev, cur, edge, bound));
            }
            prev = cur;
            prevInside = curInside;
        }
        poly.swap(out);
    }

} // namespace

// ---------------------------------------------------------------------------
// CompatRenderMethod
// ---------------------------------------------------------------------------

int CompatRenderMethod::EnumParameterID(const char* name) {
    if (!name)
        return -1;
    if (std::strcmp(name, "color") == 0)
        return kParamColor;
    if (std::strcmp(name, "alpha_threshold") == 0)
        return kParamAlphaThreshold;
    if (std::strcmp(name, "opacity") == 0)
        return kParamOpacity;
    if (std::strcmp(name, "threshold") == 0)
        return kParamThreshold;
    if (std::strcmp(name, "StretchType") == 0)
        return kParamStretchType;
    return -1;
}

void CompatRenderMethod::SetParameterUInt(int id, unsigned int Value) {
    if (id == kParamColor)
        PackedColor = Value;
}

void CompatRenderMethod::SetParameterInt(int id, int Value) {
    if (id == kParamStretchType)
        StretchTypeValue = Value;
    else if (id == kParamColor)
        PackedColor = static_cast<uint32_t>(Value);
}

void CompatRenderMethod::SetParameterPtr(int, const void*) {}

void CompatRenderMethod::SetParameterFloat(int, float) {}

void CompatRenderMethod::SetParameterColor4B(int id, unsigned int clr) {
    if (id == kParamColor || id < 0)
        PackedColor = clr;
}

void CompatRenderMethod::SetParameterOpa(int id, int Value) {
    if (id == kParamAlphaThreshold || id == kParamThreshold)
        AlphaThreshold = Value;
    else if (id == kParamOpacity)
        OpacityValue = Value;
}

void CompatRenderMethod::SetParameterFloatArray(int, float*, int) {}

iTVPRenderMethod* CompatRenderMethod::SetBlendFuncSeparate(int func,
                                                           int srcRGB,
                                                           int dstRGB,
                                                           int srcAlpha,
                                                           int dstAlpha) {
    BlendFuncs[0] = func;
    BlendFuncs[1] = srcRGB;
    BlendFuncs[2] = dstRGB;
    BlendFuncs[3] = srcAlpha;
    BlendFuncs[4] = dstAlpha;
    return this;
}

// ---------------------------------------------------------------------------
// CompatRenderManager
// ---------------------------------------------------------------------------

CompatRenderManager::CompatRenderManager() {
    // Builds the inherited tRenderMethodCache through our GetRenderMethod
    // override so the base 3-argument GetRenderMethod utility stays usable.
    Initialize();
}

iTVPTexture2D* CompatRenderManager::CreateTexture2D(const void* pixel,
                                                    int pitch,
                                                    unsigned int w,
                                                    unsigned int h,
                                                    TVPTextureFormat::e format,
                                                    int flags) {
    const bool staticTexture =
        pixel != nullptr || (flags & RENDER_CREATE_TEXTURE_FLAG_STATIC) != 0;
    return new BackendTexture2D(w, h, format, pixel, pitch, staticTexture);
}

iTVPTexture2D* CompatRenderManager::CreateTexture2D(tTVPBitmap* bmp) {
    if (!bmp)
        return nullptr;
    const TVPTextureFormat::e format = bmp->GetBPP() == 8
        ? TVPTextureFormat::Gray
        : TVPTextureFormat::RGBA;
    return new BackendTexture2D(bmp->GetWidth(), bmp->GetHeight(), format,
                                bmp->GetBits(), bmp->GetPitch(), true);
}

iTVPTexture2D* CompatRenderManager::CreateTexture2D(TJS::tTJSBinaryStream*) {
    return nullptr;
}

iTVPTexture2D* CompatRenderManager::CreateTexture2D(unsigned int neww,
                                                    unsigned int newh,
                                                    iTVPTexture2D* tex) {
    auto* result = new BackendTexture2D(neww, newh, TVPTextureFormat::RGBA,
                                        nullptr, 0, false);
    if (!tex)
        return result;
    const int copyW = std::min(static_cast<int>(neww), static_cast<int>(tex->GetWidth()));
    const int copyH = std::min(static_cast<int>(newh), static_cast<int>(tex->GetHeight()));
    if (copyW <= 0 || copyH <= 0)
        return result;
    const void* src = tex->GetScanLineForRead(0);
    if (!src)
        return result;
    const int srcPitch = tex->GetPitch();
    const int srcBpp = tex->GetFormat() == TVPTextureFormat::Gray ? 1 : 4;
    auto* shadow = static_cast<uint8_t*>(
        const_cast<void*>(result->GetScanLineForWrite(0)));
    const int dstPitch = result->GetPitch();
    for (int y = 0; y < copyH; ++y) {
        const uint8_t* srcRow = static_cast<const uint8_t*>(src) +
            static_cast<size_t>(y) * srcPitch;
        uint8_t* dstRow = shadow + static_cast<size_t>(y) * dstPitch;
        if (srcBpp == 1) {
            for (int x = 0; x < copyW; ++x) {
                dstRow[x * 4 + 0] = srcRow[x];
                dstRow[x * 4 + 1] = srcRow[x];
                dstRow[x * 4 + 2] = srcRow[x];
                dstRow[x * 4 + 3] = 255;
            }
        } else {
            std::memcpy(dstRow, srcRow, static_cast<size_t>(copyW) * 4);
        }
    }
    return result;
}

iTVPRenderMethod* CompatRenderManager::GetRenderMethod(const char* name,
                                                       uint32_t* hint) {
    (void)hint;
    return GetNamedMethod(name ? std::string(name) : std::string());
}

CompatRenderMethod* CompatRenderManager::GetNamedMethod(const std::string& name) {
    auto it = MethodTable.find(name);
    if (it != MethodTable.end())
        return it->second;

    auto* method = new CompatRenderMethod();
    method->MethodName = name;
    method->SetName(name);
    if (name == "FillARGB") {
        method->MethodKind = CompatRenderMethod::Kind::FillARGB;
        method->PackedColor = 0;
    } else if (IsMotionMethodName(name)) {
        method->MethodKind = CompatRenderMethod::Kind::MotionBlend;
        method->AlphaTestValue = EndsWith(name, "_AlphaTest");
        method->BlendModeValue = MapBlendName(name);
        method->AlphaThreshold = 64;
    } else {
        method->MethodKind = CompatRenderMethod::Kind::Bitmap;
        method->BlendModeValue = MapBlendName(name);
        method->OpacityValue = 255;
    }
    MethodTable.emplace(name, method);
    return method;
}

iTVPRenderMethod* CompatRenderManager::GetRenderMethodFromScript(const char* script,
                                                                 int nTex,
                                                                 unsigned int flags) {
    (void)script;
    (void)nTex;
    (void)flags;
    auto* method = new CompatRenderMethod();
    method->MethodKind = CompatRenderMethod::Kind::Script;
    method->BlendModeValue = krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_ALPHA;
    method->SetName("script");
    return method;
}

iTVPRenderMethod* CompatRenderManager::GetBitmapMethod(tjs_int opa,
                                                       bool hda,
                                                       int method) {
    return iTVPRenderManager::GetRenderMethod(opa, hda, method);
}

bool CompatRenderManager::GetRenderStat(unsigned int& drawCount,
                                        uint64_t& vmemsize) {
    drawCount = DrawCount;
    DrawCount = 0;
    vmemsize = 0;
    return true;
}

bool CompatRenderManager::GetTextureStat(iTVPTexture2D* texture,
                                         uint64_t& vmemsize) {
    if (!texture)
        return false;
    vmemsize = static_cast<uint64_t>(texture->GetWidth()) *
        static_cast<uint64_t>(texture->GetHeight()) * 4u;
    return true;
}

int CompatRenderManager::EnumParameterID(const char* name) {
    if (!name)
        return -1;
    if (std::strcmp(name, "StretchType") == 0)
        return kParamStretchType;
    return -1;
}

void CompatRenderManager::SetParameterUInt(int, unsigned int) {}
void CompatRenderManager::SetParameterPtr(int, const void*) {}
void CompatRenderManager::SetParameterFloat(int, float) {}

void CompatRenderManager::SetParameterInt(int id, int Value) {
    if (id == kParamStretchType)
        StretchType = Value;
}

void* CompatRenderManager::EnsureDummyTexture() {
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    if (!backend)
        return nullptr;
    if (!DummyTexture) {
        DummyTexture = backend->CreateTexture(1, 1);
        if (DummyTexture) {
            const uint8_t zero[4] = {0, 0, 0, 0};
            backend->UpdateTexture(DummyTexture, zero, 1, 1, 4);
        }
    }
    return DummyTexture;
}

namespace {
    // Stay well below the wgpu presenter's 512 resource cap while covering
    // the per-frame working set of separate-layer E-mote parts.
    constexpr size_t kMaxTargetProxies = 256;
    constexpr size_t kMaxSourceProxies = 128;

    uint64_t TargetProxyKey(int width, int height) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(width)) << 32) |
            static_cast<uint32_t>(height);
    }
}

void CompatRenderManager::EvictLeastRecentTargetProxy() {
    auto victim = TargetProxyTable.end();
    for (auto it = TargetProxyTable.begin(); it != TargetProxyTable.end(); ++it) {
        if (victim == TargetProxyTable.end() ||
            it->second.LastUse < victim->second.LastUse)
            victim = it;
    }
    if (victim != TargetProxyTable.end()) {
        delete victim->second.Wrapper;
        TargetProxyTable.erase(victim);
    }
}

void CompatRenderManager::EvictLeastRecentSourceProxy() {
    auto victim = SourceProxyTable.end();
    for (auto it = SourceProxyTable.begin(); it != SourceProxyTable.end(); ++it) {
        if (victim == SourceProxyTable.end() ||
            it->second.LastUse < victim->second.LastUse)
            victim = it;
    }
    if (victim != SourceProxyTable.end()) {
        delete victim->second.Wrapper;
        SourceProxyTable.erase(victim);
    }
}

void* CompatRenderManager::EnsureTargetHandle(iTVPTexture2D* target,
                                              bool reloadProxy) {
    if (!target)
        return nullptr;
    if (auto* backendTexture = dynamic_cast<BackendTexture2D*>(target)) {
        return backendTexture->EnsureRenderTarget();
    }
    const int w = static_cast<int>(target->GetWidth());
    const int h = static_cast<int>(target->GetHeight());
    if (w <= 0 || h <= 0)
        return nullptr;
    const uint64_t key = TargetProxyKey(w, h);
    auto it = TargetProxyTable.find(key);
    bool created = false;
    if (it == TargetProxyTable.end()) {
        if (TargetProxyTable.size() >= kMaxTargetProxies)
            EvictLeastRecentTargetProxy();
        auto* wrapper = new BackendTexture2D(static_cast<tjs_uint>(w),
                                             static_cast<tjs_uint>(h),
                                             TVPTextureFormat::RGBA, nullptr, 0,
                                             false);
        ProxyEntry fresh;
        fresh.Wrapper = wrapper;
        fresh.Width = w;
        fresh.Height = h;
        fresh.LastUse = ++ProxyUseClock;
        auto inserted = TargetProxyTable.emplace(key, fresh);
        it = inserted.first;
        created = true;
    } else {
        it->second.LastUse = ++ProxyUseClock;
    }
    ProxyEntry* entry = &it->second;
    if (!entry->Wrapper)
        return nullptr;
    if (created || reloadProxy) {
        const void* src = target->GetScanLineForRead(0);
        if (src) {
            const int srcBpp = target->GetFormat() == TVPTextureFormat::Gray ? 1 : 4;
            const int pitch = target->GetPitch();
            if (srcBpp == 1) {
                const int dstPitch = w * 4;
                std::vector<uint8_t> expanded(static_cast<size_t>(dstPitch) * h, 0);
                const auto* srcBase = static_cast<const uint8_t*>(src);
                for (int y = 0; y < h; ++y) {
                    const uint8_t* srow = srcBase + static_cast<size_t>(y) * pitch;
                    uint8_t* drow = expanded.data() + static_cast<size_t>(y) * dstPitch;
                    for (int x = 0; x < w; ++x) {
                        drow[x * 4 + 0] = srow[x];
                        drow[x * 4 + 1] = srow[x];
                        drow[x * 4 + 2] = srow[x];
                        drow[x * 4 + 3] = 255;
                    }
                }
                entry->Wrapper->Update(expanded.data(), TVPTextureFormat::RGBA,
                                       dstPitch, tTVPRect(0, 0, w, h));
            } else {
                entry->Wrapper->Update(src, TVPTextureFormat::RGBA, pitch,
                                       tTVPRect(0, 0, w, h));
            }
        }
    }
    return entry->Wrapper->EnsureRenderTarget();
}

bool CompatRenderManager::EnsureSourceHandle(iTVPTexture2D* source,
                                             void*& handle,
                                             int& width,
                                             int& height) {
    handle = nullptr;
    if (!source)
        return false;
    width = static_cast<int>(source->GetWidth());
    height = static_cast<int>(source->GetHeight());
    if (width <= 0 || height <= 0)
        return false;
    if (auto* backendTexture = dynamic_cast<BackendTexture2D*>(source)) {
        handle = backendTexture->EnsureSamplingHandle();
        return handle != nullptr;
    }
    auto it = SourceProxyTable.find(source);
    if (it != SourceProxyTable.end() &&
        (it->second.Width != width || it->second.Height != height)) {
        delete it->second.Wrapper;
        SourceProxyTable.erase(it);
        it = SourceProxyTable.end();
    }
    if (it == SourceProxyTable.end()) {
        if (SourceProxyTable.size() >= kMaxSourceProxies)
            EvictLeastRecentSourceProxy();
        auto* wrapper = new BackendTexture2D(static_cast<tjs_uint>(width),
                                             static_cast<tjs_uint>(height),
                                             TVPTextureFormat::RGBA, nullptr, 0,
                                             false);
        ProxyEntry fresh;
        fresh.Wrapper = wrapper;
        fresh.Width = width;
        fresh.Height = height;
        fresh.LastUse = ++ProxyUseClock;
        auto inserted = SourceProxyTable.emplace(source, fresh);
        it = inserted.first;
    } else {
        it->second.LastUse = ++ProxyUseClock;
    }
    ProxyEntry* entry = &it->second;
    if (!entry->Wrapper)
        return false;
    const void* src = source->GetScanLineForRead(0);
    if (!src)
        return false;
    const int pitch = source->GetPitch();
    if (source->GetFormat() == TVPTextureFormat::Gray) {
        const int dstPitch = width * 4;
        std::vector<uint8_t> expanded(static_cast<size_t>(dstPitch) * height, 0);
        const auto* srcBase = static_cast<const uint8_t*>(src);
        for (int y = 0; y < height; ++y) {
            const uint8_t* srow = srcBase + static_cast<size_t>(y) * pitch;
            uint8_t* drow = expanded.data() + static_cast<size_t>(y) * dstPitch;
            for (int x = 0; x < width; ++x) {
                drow[x * 4 + 0] = srow[x];
                drow[x * 4 + 1] = srow[x];
                drow[x * 4 + 2] = srow[x];
                drow[x * 4 + 3] = 255;
            }
        }
        entry->Wrapper->Update(expanded.data(), TVPTextureFormat::RGBA, dstPitch,
                               tTVPRect(0, 0, width, height));
    } else {
        entry->Wrapper->Update(src, TVPTextureFormat::RGBA, pitch,
                               tTVPRect(0, 0, width, height));
    }
    handle = entry->Wrapper->EnsureSamplingHandle();
    return handle != nullptr;
}

void CompatRenderManager::FlushProxyBackToOriginal(iTVPTexture2D* original,
                                                   BackendTexture2D* proxy) {
    if (!original || !proxy)
        return;
    const int w = static_cast<int>(proxy->GetWidth());
    const int h = static_cast<int>(proxy->GetHeight());
    const void* pixels = proxy->GetScanLineForRead(0);
    if (!pixels)
        return;
    const int pitch = proxy->GetPitch();
    original->Update(pixels, TVPTextureFormat::RGBA, pitch, tTVPRect(0, 0, w, h));
}

void CompatRenderManager::NotifyTargetDrawn(iTVPTexture2D* target) {
    if (!target)
        return;
    if (auto* backendTexture = dynamic_cast<BackendTexture2D*>(target)) {
        backendTexture->InvalidateShadowFromBackend();
        return;
    }
    const int w = static_cast<int>(target->GetWidth());
    const int h = static_cast<int>(target->GetHeight());
    if (w <= 0 || h <= 0)
        return;
    auto it = TargetProxyTable.find(TargetProxyKey(w, h));
    if (it != TargetProxyTable.end() && it->second.Wrapper) {
        it->second.Wrapper->InvalidateShadowFromBackend();
        FlushProxyBackToOriginal(target, it->second.Wrapper);
    }
}

void CompatRenderManager::SetRenderTarget(iTVPTexture2D* target) {
    SelectedTarget = target;
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    if (!backend)
        return;
    if (!target) {
        backend->SetTarget(nullptr);
        return;
    }
    void* handle = EnsureTargetHandle(target, true);
    backend->SetTarget(handle);
}

void CompatRenderManager::BeginStencil(iTVPTexture2D* reftex) {
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    if (!backend)
        return;
    StencilTarget = reftex;
    if (reftex) {
        void* handle = EnsureTargetHandle(reftex, true);
        backend->SetTarget(handle);
        backend->BeginStencil(handle);
    } else {
        backend->BeginStencil(nullptr);
    }
}

void CompatRenderManager::EndStencil() {
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    if (backend)
        backend->EndStencil();
    StencilTarget = nullptr;
}

void CompatRenderManager::applyStencilState(unsigned char maskRef,
                                            unsigned char writeRef) {
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    if (backend)
        backend->SetStencil(maskRef, writeRef);
}

void CompatRenderManager::OperateRect(iTVPRenderMethod* method,
                                      iTVPTexture2D* tar,
                                      iTVPTexture2D* reftar,
                                      const tTVPRect& rctar,
                                      const tRenderTexRectArray& textures) {
    (void)reftar;
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    if (!backend || !tar)
        return;
    auto* compatMethod = static_cast<CompatRenderMethod*>(method);
    void* targetHandle = EnsureTargetHandle(tar, true);
    if (!targetHandle)
        return;
    backend->SetTarget(targetHandle);
    backend->SetMask(nullptr);

    if (compatMethod &&
        compatMethod->MethodKind == CompatRenderMethod::Kind::FillARGB) {
        void* dummy = EnsureDummyTexture();
        if (dummy) {
            const uint32_t p = compatMethod->PackedColor;
            const float rgba[4] = {
                static_cast<float>(p & 0xFFu) / 255.0f,
                static_cast<float>((p >> 8) & 0xFFu) / 255.0f,
                static_cast<float>((p >> 16) & 0xFFu) / 255.0f,
                static_cast<float>((p >> 24) & 0xFFu) / 255.0f,
            };
            backend->LayerSetBlend(krkrwgpu3::iTVPRenderBackend::LBM_FILL, 1.0f, rgba);
            backend->LayerDrawRect(dummy,
                                   static_cast<float>(rctar.left),
                                   static_cast<float>(rctar.top),
                                   static_cast<float>(rctar.get_width()),
                                   static_cast<float>(rctar.get_height()));
        }
        ++DrawCount;
        NotifyTargetDrawn(tar);
        return;
    }

    if (textures.size() == 0 || !textures[0].first) {
        NotifyTargetDrawn(tar);
        return;
    }
    void* sourceHandle = nullptr;
    int sourceW = 0;
    int sourceH = 0;
    if (!EnsureSourceHandle(textures[0].first, sourceHandle, sourceW, sourceH)) {
        NotifyTargetDrawn(tar);
        return;
    }
    const tTVPRect& srcRect = textures[0].second;
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
    if (srcRect.get_width() > 0 && srcRect.get_height() > 0) {
        u0 = static_cast<float>(srcRect.left) / static_cast<float>(sourceW);
        u1 = static_cast<float>(srcRect.right) / static_cast<float>(sourceW);
        v0 = static_cast<float>(srcRect.top) / static_cast<float>(sourceH);
        v1 = static_cast<float>(srcRect.bottom) / static_cast<float>(sourceH);
    }
    const float tw = static_cast<float>(tar->GetWidth());
    const float th = static_cast<float>(tar->GetHeight());
    if (tw <= 0.0f || th <= 0.0f) {
        NotifyTargetDrawn(tar);
        return;
    }
    const float x0 = static_cast<float>(rctar.left) / tw * 2.0f - 1.0f;
    const float x1 = static_cast<float>(rctar.right) / tw * 2.0f - 1.0f;
    const bool yUp = backend->Capabilities().meshNDCYUp;
    const float y0 = yUp
        ? 1.0f - static_cast<float>(rctar.top) / th * 2.0f
        : static_cast<float>(rctar.top) / th * 2.0f - 1.0f;
    const float y1 = yUp
        ? 1.0f - static_cast<float>(rctar.bottom) / th * 2.0f
        : static_cast<float>(rctar.bottom) / th * 2.0f - 1.0f;
    const float vertices[16] = {
        x0, y0, u0, v0,
        x1, y0, u1, v0,
        x0, y1, u0, v1,
        x1, y1, u1, v1,
    };
    const uint16_t indices[6] = {0, 1, 2, 1, 3, 2};
    float modulation[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float opacity = 1.0f;
    int blend = krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_ALPHA;
    if (compatMethod) {
        blend = compatMethod->BlendModeValue;
        if (compatMethod->MethodKind == CompatRenderMethod::Kind::Bitmap) {
            opacity = static_cast<float>(std::max(0, std::min(255,
                compatMethod->OpacityValue))) / 255.0f;
        } else {
            const uint32_t p = compatMethod->PackedColor;
            modulation[0] = static_cast<float>(p & 0xFFu) / 255.0f;
            modulation[1] = static_cast<float>((p >> 8) & 0xFFu) / 255.0f;
            modulation[2] = static_cast<float>((p >> 16) & 0xFFu) / 255.0f;
            modulation[3] = static_cast<float>((p >> 24) & 0xFFu) / 255.0f;
        }
    }
    backend->SetMotionBlend(blend);
    backend->SetAlphaTest(0);
    backend->DrawMesh(vertices, 4, indices, 6, sourceHandle, opacity, modulation);
    backend->SetMotionBlend(-1);
    ++DrawCount;
    NotifyTargetDrawn(tar);
}

void CompatRenderManager::OperateTriangles(iTVPRenderMethod* method,
                                           int nTriangles,
                                           iTVPTexture2D* target,
                                           iTVPTexture2D* reftar,
                                           const tTVPRect& rcclip,
                                           const tTVPPointD* pttar,
                                           const tRenderTexQuadArray& textures,
                                           bool affineBlt) {
    (void)affineBlt;
    (void)reftar;
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    if (!backend || !target || nTriangles <= 0 || !pttar || textures.size() == 0 ||
        !textures[0].first || !textures[0].second) {
        return;
    }
    auto* compatMethod = static_cast<CompatRenderMethod*>(method);
    if (!compatMethod)
        return;
    iTVPTexture2D* sourceTexture = textures[0].first;
    const tTVPPointD* sourceVertices = textures[0].second;

    void* targetHandle = EnsureTargetHandle(target, true);
    if (!targetHandle)
        return;
    const int targetW = static_cast<int>(target->GetWidth());
    const int targetH = static_cast<int>(target->GetHeight());
    if (targetW <= 0 || targetH <= 0)
        return;

    void* sourceHandle = nullptr;
    int sourceW = 0;
    int sourceH = 0;
    if (!EnsureSourceHandle(sourceTexture, sourceHandle, sourceW, sourceH))
        return;

    // If source == target, wgpu rejects sampling/rendering the same resource.
    // Copy the source into a temporary backend texture for this draw.
    void* temporarySource = nullptr;
    if (sourceHandle == targetHandle) {
        temporarySource = backend->CreateTexture(sourceW, sourceH);
        if (!temporarySource)
            return;
        const void* pixels = sourceTexture->GetScanLineForRead(0);
        if (!pixels) {
            backend->DestroyTexture(temporarySource);
            return;
        }
        if (!backend->UpdateTexture(temporarySource, static_cast<const uint8_t*>(pixels),
                                    sourceW, sourceH, sourceTexture->GetPitch()))
        {
            backend->DestroyTexture(temporarySource);
            return;
        }
        sourceHandle = temporarySource;
    }

    // Reference GL uses glViewport(rcclip) which clips rasterization to rcclip.
    tTVPRect clip;
    clip.left = std::max(rcclip.left, 0);
    clip.top = std::max(rcclip.top, 0);
    clip.right = std::min(rcclip.right, targetW);
    clip.bottom = std::min(rcclip.bottom, targetH);
    if (clip.left >= clip.right || clip.top >= clip.bottom) {
        if (temporarySource)
            backend->DestroyTexture(temporarySource);
        return;
    }

    backend->SetTarget(targetHandle);
    backend->SetMask(nullptr);
    const int blend = compatMethod->BlendModeValue;
    backend->SetMotionBlend(blend);
    const bool alphaTest = compatMethod->AlphaTestValue &&
        compatMethod->MethodKind == CompatRenderMethod::Kind::MotionBlend;
    backend->SetAlphaTest(alphaTest ? compatMethod->AlphaThreshold : 0);

    float modulation[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float opacity = 1.0f;
    if (compatMethod->MethodKind == CompatRenderMethod::Kind::Bitmap) {
        opacity = static_cast<float>(std::max(0, std::min(255,
            compatMethod->OpacityValue))) / 255.0f;
    } else if (compatMethod->MethodKind != CompatRenderMethod::Kind::FillARGB) {
        const uint32_t p = compatMethod->PackedColor;
        modulation[0] = static_cast<float>(p & 0xFFu) / 255.0f;
        modulation[1] = static_cast<float>((p >> 8) & 0xFFu) / 255.0f;
        modulation[2] = static_cast<float>((p >> 16) & 0xFFu) / 255.0f;
        modulation[3] = static_cast<float>((p >> 24) & 0xFFu) / 255.0f;
    }

    std::vector<float>& vertices = TriangleVerticesScratch;
    std::vector<uint16_t>& indices = TriangleIndicesScratch;
    vertices.clear();
    indices.clear();
    if (vertices.capacity() < 1024 * 4)
        vertices.reserve(1024 * 4);
    if (indices.capacity() < 1024 * 6)
        indices.reserve(1024 * 6);

    auto flushBatch = [&]() {
        if (indices.empty())
            return;
        backend->DrawMesh(vertices.data(),
                          static_cast<int>(vertices.size() / 4u),
                          indices.data(),
                          static_cast<int>(indices.size()),
                          sourceHandle, opacity, modulation);
        vertices.clear();
        indices.clear();
    };

    const bool yUp = backend->Capabilities().meshNDCYUp;
    auto pushVertex = [&](const ClipVertex& v) {
        if (vertices.size() / 4u >= 60000u) {
            flushBatch();
        }
        const float nx = static_cast<float>(v.x) / static_cast<float>(targetW) * 2.0f - 1.0f;
        const float ny = yUp
            ? 1.0f - static_cast<float>(v.y) / static_cast<float>(targetH) * 2.0f
            : static_cast<float>(v.y) / static_cast<float>(targetH) * 2.0f - 1.0f;
        vertices.push_back(nx);
        vertices.push_back(ny);
        vertices.push_back(static_cast<float>(v.u));
        vertices.push_back(static_cast<float>(v.v));
        return static_cast<uint16_t>(vertices.size() / 4u - 1u);
    };

    const int vertexCount = nTriangles * 3;
    for (int tri = 0; tri < nTriangles; ++tri) {
        ClipVertex triVerts[3];
        for (int k = 0; k < 3; ++k) {
            const tTVPPointD& d = pttar[tri * 3 + k];
            const tTVPPointD& s = sourceVertices[tri * 3 + k];
            if (!std::isfinite(d.x) || !std::isfinite(d.y) ||
                !std::isfinite(s.x) || !std::isfinite(s.y))
                continue;
            triVerts[k].x = d.x;
            triVerts[k].y = d.y;
            triVerts[k].u = s.x / static_cast<double>(sourceW);
            triVerts[k].v = s.y / static_cast<double>(sourceH);
        }
        bool allInside = true;
        for (int k = 0; k < 3; ++k) {
            if (triVerts[k].x < clip.left || triVerts[k].x > clip.right ||
                triVerts[k].y < clip.top || triVerts[k].y > clip.bottom) {
                allInside = false;
                break;
            }
        }
        if (allInside) {
            const uint16_t i0 = pushVertex(triVerts[0]);
            const uint16_t i1 = pushVertex(triVerts[1]);
            const uint16_t i2 = pushVertex(triVerts[2]);
            indices.push_back(i0);
            indices.push_back(i1);
            indices.push_back(i2);
            continue;
        }
        std::vector<ClipVertex> poly(triVerts, triVerts + 3);
        ClipPolygon(poly, 0, clip.left);
        ClipPolygon(poly, 1, clip.right);
        ClipPolygon(poly, 2, clip.top);
        ClipPolygon(poly, 3, clip.bottom);
        if (poly.size() < 3)
            continue;
        const uint16_t base = pushVertex(poly[0]);
        uint16_t prev = pushVertex(poly[1]);
        for (size_t i = 2; i < poly.size(); ++i) {
            const uint16_t cur = pushVertex(poly[i]);
            indices.push_back(base);
            indices.push_back(prev);
            indices.push_back(cur);
            prev = cur;
        }
    }
    flushBatch();

    backend->SetAlphaTest(0);
    backend->SetMotionBlend(-1);
    ++DrawCount;
    if (temporarySource)
        backend->DestroyTexture(temporarySource);
    NotifyTargetDrawn(target);
}

void CompatRenderManager::OperatePerspective(iTVPRenderMethod* method,
                                             int nQuads,
                                             iTVPTexture2D* target,
                                             iTVPTexture2D* reftar,
                                             const tTVPRect& rcclip,
                                             const tTVPPointD* pttar,
                                             const tRenderTexQuadArray& textures) {
    (void)method;
    (void)nQuads;
    (void)target;
    (void)reftar;
    (void)rcclip;
    (void)pttar;
    (void)textures;
    // Not used by motionplayer; reference GL implements it through the
    // perspective shader path.
}

namespace render_backend_guess {
    namespace {
        iTVPRenderManager* g_testOverride = nullptr;
    }

    iTVPRenderManager* getCompatRenderManager_guess() {
        if (g_testOverride)
            return g_testOverride;
        static CompatRenderManager* manager = new CompatRenderManager();
        return manager;
    }

    bool isCompatSoftware_guess() {
        iTVPRenderManager* manager = getCompatRenderManager_guess();
        return manager ? manager->IsSoftware() : true;
    }

    void compatApplyStencilState(unsigned char maskRef,
                                 unsigned char writeRef) {
        if (auto* manager = dynamic_cast<CompatRenderManager*>(
                getCompatRenderManager_guess())) {
            manager->applyStencilState(maskRef, writeRef);
            return;
        }
        if (auto* backend = krkrwgpu3::TVPGetRenderBackend())
            backend->SetStencil(maskRef, writeRef);
    }
} // namespace render_backend_guess

} // namespace motion
