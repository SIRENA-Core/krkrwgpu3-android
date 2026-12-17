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
    using namespace krkrsdl3;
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
    backend->SetMask(nullptr);
    backend->DestroyTarget(mask);
    backend->SetTarget(nullptr);
    for (auto* target : targets)
        backend->DestroyTarget(target);
    backend->DestroyTexture(texture);
    TVPShutdownRenderBackend();
    std::puts("512 software mesh comparisons passed");
}
