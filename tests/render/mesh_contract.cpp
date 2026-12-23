// Compare the software span path with the scalar path on identical RGBA inputs.
#include "tjsCommHead.h"
#include "TVPSettings.h"
#include "TVPCompositor.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <random>

int main()
{
    using namespace krkrwgpu3;
    TVPSettings.renderer = "software";
    TVPInitializeRenderBackend();
    auto* backend = TVPGetRenderBackend();
    constexpr int w = 137, h = 79;
    std::mt19937 rng(319);
    std::vector<uint8_t> pixels(w * h * 4);
    for (size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = rng();
    for (size_t i = 3; i < pixels.size(); i += 12)
    {
        pixels[i] = 0;
        if (i + 4 < pixels.size())
            pixels[i + 4] = 255;
    }

    void* texture = backend->CreateTexture(w, h);
    backend->UpdateTexture(texture, pixels.data(), w, h, w * 4);
    void* targets[] = {backend->CreateTarget(w, h), backend->CreateTarget(w, h)};
    const uint16_t forward[] = {0, 1, 2, 2, 3, 0};
    const uint16_t reverse[] = {2, 1, 0, 0, 3, 2};
    // Just below 1 disables the fast path but rounds to the same byte for all 256 values.
    const float scalar[] = {0.99999f, 1, 1, 1};
    auto* mask = backend->CreateTarget(w, h);
    backend->UpdateTargetTexture(mask, pixels.data(), w, h, w * 4);
    const int modes[] = {0, 1, 3, 4, 21, 30, 31, 32};
    const float uniform[] = {0.9f, 0.6f, 0.3f, 0.8f};
    int changed = 0;
    for (int i = 0; i < 512; ++i)
    {
        auto jitter = [&]() { return (int(rng() % 129) - 64) / 128.f; };
        float l = -1 + jitter(), t = -1 + jitter(), r = 1 + jitter(), b = 1 + jitter();
        float u = (i & 2) ? 1 : 0, v = (i & 4) ? 1 : 0;
        if (i % 8 == 0)
            l = r; // degenerate
        if (i % 8 == 1)
            u = -0.25f; // clamp outside the texture
        float vertices[] = {l, t, u, v, r, t, 1 - u, v, r, b, 1 - u, 1 - v, l, b, u, 1 - v};
        // Also exercise fallback with rotated UVs, masking, opacity and non-normal blends.
        const int variant = i / 64;
        if (variant == 4)
            vertices[3] += 0.2f;
        backend->SetMask(variant == 5 ? mask : nullptr);
        backend->SetMaskInverted(i & 1);
        backend->SetBlendMode(variant == 6 ? modes[i % 8] : 0, uniform);
        for (int j = 0; j < 2; ++j)
        {
            backend->UpdateTargetTexture(targets[j], pixels.data(), w, h, w * 4);
            backend->SetTarget(targets[j]);
            backend->DrawMesh(vertices, 4, (i & 1) ? reverse : forward, 6, texture,
                              variant == 7 ? 0.7f : 1.0f, j ? scalar : nullptr);
        }
        int pitch0 = 0, pitch1 = 0;
        auto* a = backend->LockTarget(targets[0], pitch0);
        auto* bData = backend->LockTarget(targets[1], pitch1);
        assert(a && bData && pitch0 == w * 4 && pitch1 == pitch0);
        assert(!std::memcmp(a, bData, pixels.size()));
        changed += std::memcmp(a, pixels.data(), pixels.size()) != 0;
        backend->UnlockTarget(targets[0]);
        backend->UnlockTarget(targets[1]);
    }
    assert(changed == 448);

    // Motion alpha paths use integer fast math; verify the separable and
    // non-separable branches against the reference float formula. A 1x1
    // texture makes sampling independent of UV interpolation while still
    // exercising both raster branches.
    struct RefPixel
    {
        uint8_t r, g, b, a;
    };
    auto round8 = [](float v) -> uint8_t
    {
        if (v <= 0)
            return 0;
        if (v >= 255)
            return 255;
        return (uint8_t)(v + 0.5f);
    };
    auto refBlend = [&](RefPixel src, RefPixel dst, int mode) -> RefPixel
    {
        const float sa = src.a / 255.0f;
        if (sa <= 0.0f)
            return dst;
        const float sr = src.r / 255.0f, sg = src.g / 255.0f, sb = src.b / 255.0f;
        const float dr = dst.r / 255.0f, dg = dst.g / 255.0f, db = dst.b / 255.0f;
        const float outR = sr * sa + dr * (1.0f - sa);
        const float outG = sg * sa + dg * (1.0f - sa);
        const float outB = sb * sa + db * (1.0f - sa);
        const float outA = mode == 0 ? sa + (dst.a / 255.0f) * (1.0f - sa)
                                     : dst.a / 255.0f;
        return {round8(outR * 255.0f), round8(outG * 255.0f), round8(outB * 255.0f),
                round8(outA * 255.0f)};
    };
    const uint8_t constantPixel[4] = {90, 200, 40, 128};
    void* motionTexture = backend->CreateTexture(1, 1);
    backend->UpdateTexture(motionTexture, constantPixel, 1, 1, 4);
    const float separableVertices[] = {-1, -1, 0, 0, 1, -1, 1, 0,
                                       1, 1, 1, 1, -1, 1, 0, 1};
    const float skewedVertices[] = {-1, -1, 0, 0, 1, -1, 0.7f, 0.2f,
                                    1, 1, 0.1f, 0.8f, -1, 1, 1, 0.1f};
    const int motionModes[] = {
        krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_ALPHA,
        krkrwgpu3::iTVPRenderBackend::MOTION_BLEND_ALPHA_ADD,
    };
    for (int mode : motionModes)
    {
        for (const float* verts : {separableVertices, skewedVertices})
        {
            backend->SetMask(nullptr);
            backend->SetBlendMode(0, nullptr);
            backend->UpdateTargetTexture(targets[0], pixels.data(), w, h, w * 4);
            backend->SetMotionBlend(mode);
            backend->SetTarget(targets[0]);
            backend->DrawMesh(verts, 4, forward, 6, motionTexture, 1.0f, nullptr);
            int outPitch = 0;
            auto* out = backend->LockTarget(targets[0], outPitch);
            assert(out && outPitch == w * 4);
            auto edge = [](float ax, float ay, float bx, float by, float px, float py)
            {
                return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
            };
            auto insideTri = [&](float px, float py, float ax, float ay, float bx, float by,
                                 float cx, float cy)
            {
                const float area = edge(ax, ay, bx, by, cx, cy);
                if (area == 0.0f)
                    return false;
                const float s1 = edge(ax, ay, bx, by, px, py);
                const float s2 = edge(bx, by, cx, cy, px, py);
                const float s3 = edge(cx, cy, ax, ay, px, py);
                return area > 0.0f ? (s1 >= 0.0f && s2 >= 0.0f && s3 >= 0.0f)
                                   : (s1 <= 0.0f && s2 <= 0.0f && s3 <= 0.0f);
            };
            for (int y = 0; y < h; ++y)
            {
                for (int x = 0; x < w; ++x)
                {
                    const int i = y * w + x;
                    const auto* dst = pixels.data() + i * 4;
                    const auto* got = out + i * 4;
                    RefPixel expected{dst[0], dst[1], dst[2], dst[3]};
                    const RefPixel srcPixel{constantPixel[0], constantPixel[1],
                                            constantPixel[2], constantPixel[3]};
                    // Shared quad edges are rasterized by both triangles; apply
                    // the blend once per covering triangle.
                    const float fx = static_cast<float>(x);
                    const float fy = static_cast<float>(y);
                    int cover = 0;
                    if (insideTri(fx, fy, 0.0f, 0.0f, w, 0.0f, w, h))
                        ++cover;
                    if (insideTri(fx, fy, w, h, 0.0f, h, 0.0f, 0.0f))
                        ++cover;
                    for (int c = 0; c < cover; ++c)
                        expected = refBlend(srcPixel, expected, mode);
                    if (!(got[0] == expected.r && got[1] == expected.g &&
                          got[2] == expected.b && got[3] == expected.a))
                    {
                        std::fprintf(stderr,
                                     "motion mismatch mode=%d verts=%s i=%d (%d,%d) got=%u,%u,%u,%u exp=%u,%u,%u,%u cover=%d\n",
                                     mode, verts == separableVertices ? "sep" : "skew",
                                     i, x, y, got[0], got[1], got[2], got[3],
                                     expected.r, expected.g, expected.b, expected.a, cover);
                        assert(false);
                    }
                }
            }
            backend->UnlockTarget(targets[0]);
        }
    }
    // Cross-check the non-separable motion scanner against the generic mesh
    // path on a multi-texel texture with skewed UVs. A modulation just below
    // one disables the fast path while rounding each channel to the same byte.
    {
        constexpr int tw = 17, th = 11;
        std::vector<uint8_t> texPixels(tw * th * 4);
        for (auto& v : texPixels)
            v = rng();
        void* uvTexture = backend->CreateTexture(tw, th);
        backend->UpdateTexture(uvTexture, texPixels.data(), tw, th, tw * 4);
        const float skewedUVTexture[] = {-1, -1, 0, 0, 1, -1, 0.83f, 0.17f,
                                         1, 1, 0.11f, 0.91f, -1, 1, 1, 0.13f};
        for (int mode : motionModes)
        {
            for (int j = 0; j < 2; ++j)
                backend->UpdateTargetTexture(targets[j], pixels.data(), w, h, w * 4);
            backend->SetMotionBlend(mode);
            backend->SetTarget(targets[0]);
            backend->DrawMesh(skewedUVTexture, 4, forward, 6, uvTexture, 1.0f, nullptr);
            backend->SetTarget(targets[1]);
            backend->DrawMesh(skewedUVTexture, 4, forward, 6, uvTexture, 1.0f, scalar);
            int pitch0 = 0, pitch1 = 0;
            auto* a = backend->LockTarget(targets[0], pitch0);
            auto* b = backend->LockTarget(targets[1], pitch1);
            assert(a && b && pitch0 == w * 4 && pitch1 == pitch0);
            int differing = 0;
            for (int i = 0; i < w * h; ++i)
            {
                if (std::memcmp(a + i * 4, b + i * 4, 4) != 0)
                {
                    if (differing < 8)
                        std::fprintf(stderr, "motion uv mismatch mode=%d i=%d a=%u,%u,%u,%u b=%u,%u,%u,%u\n",
                                     mode, i, a[i*4], a[i*4+1], a[i*4+2], a[i*4+3],
                                     b[i*4], b[i*4+1], b[i*4+2], b[i*4+3]);
                    ++differing;
                }
            }
            if (differing != 0)
                std::fprintf(stderr, "motion uv differing=%d\n", differing);
            assert(differing == 0);
            backend->UnlockTarget(targets[0]);
            backend->UnlockTarget(targets[1]);
        }
        backend->SetMotionBlend(-1);
        backend->DestroyTexture(uvTexture);
    }
    backend->SetMotionBlend(-1);
    backend->DestroyTexture(motionTexture);
    backend->SetMask(nullptr);
    backend->DestroyTarget(mask);
    backend->SetTarget(nullptr);
    for (auto* target : targets)
        backend->DestroyTarget(target);
    backend->DestroyTexture(texture);
    TVPShutdownRenderBackend();
    std::puts("512 software mesh comparisons passed");
}
