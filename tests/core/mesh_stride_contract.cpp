// Standalone C++ -> Rust wgpu mesh stride smoke contract (C group only).
#include "tjsCommHead.h"

#include "LayerBitmap.h"
#include "RenderManager.h"
#include "TVPCompositor.h"
#include "TVPSettings.h"
#include "gl/tvpgl.h"
#include "wgpu/Output.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "MeshStrideContract failed: %s:%d: %s\n", file, line, expr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

constexpr uint8_t kBg[4] = {10, 20, 30, 255};
}

int main()
{
    TVPInitTVPGL();
    TVPSettings.renderer = "wgpu";
    CHECK(krkrwgpu3::wg::InitHeadlessForTest());
    krkrwgpu3::TVPInitializeRenderBackend();

    iTVPRenderManager* mgr = TVPGetRenderManager(TJS_N("wgpu"));
    CHECK(mgr != nullptr);
    CHECK(mgr->EnumParameterID("StretchType") >= 0);
    mgr->SetParameterInt(mgr->EnumParameterID("StretchType"), static_cast<int>(stFastLinear));

    constexpr int TW = 12, TH = 12;
    std::vector<uint32_t> targetPixels(TW * TH, 0);
    for (int i = 0; i < TW * TH; ++i)
    {
        unsigned char* p = reinterpret_cast<unsigned char*>(&targetPixels[i]);
        std::memcpy(p, kBg, 4);
    }
    iTVPTexture2D* target =
        mgr->CreateTexture2D(targetPixels.data(), TW * 4, TW, TH, TVPTextureFormat::RGBA);
    CHECK(target != nullptr);

    constexpr int SW = 4, SH = 4;
    std::vector<uint8_t> sourcePixels(SW * SH * 4);
    for (int y = 0; y < SH; ++y)
    {
        for (int x = 0; x < SW; ++x)
        {
            uint8_t* p = &sourcePixels[(y * SW + x) * 4];
            if (x < 2 && y < 2)
            {
                p[0] = 255; p[1] = 0; p[2] = 0; p[3] = 255;
            }
            else if (x >= 2 && y < 2)
            {
                p[0] = 0; p[1] = 255; p[2] = 0; p[3] = 255;
            }
            else if (x < 2)
            {
                p[0] = 0; p[1] = 0; p[2] = 255; p[3] = 255;
            }
            else
            {
                p[0] = 255; p[1] = 255; p[2] = 0; p[3] = 255;
            }
        }
    }
    iTVPTexture2D* source =
        mgr->CreateTexture2D(sourcePixels.data(), SW * 4, SW, SH, TVPTextureFormat::RGBA);
    CHECK(source != nullptr);

    // Non-axis-aligned parallelogram; the two affine triangles take the mesh
    // path rather than TryOperateRectQuad.
    const tTVPPointD dstVertices[6] = {
        {2.0, 0.0}, {10.0, 2.0}, {0.0, 8.0}, {10.0, 2.0}, {0.0, 8.0}, {8.0, 10.0}};
    const tTVPPointD srcVertices[6] = {
        {0.0, 0.0}, {4.0, 0.0}, {0.0, 4.0}, {4.0, 0.0}, {0.0, 4.0}, {4.0, 4.0}};
    iTVPRenderMethod* method = mgr->GetRenderMethod("Copy");
    CHECK(method != nullptr);
    tRenderTexQuadArray::Element elem[1] = {{source, srcVertices}};
    tRenderTexQuadArray textures(elem, 1);
    mgr->OperateTriangles(method, 2, target, target, tTVPRect(0, 0, TW, TH), dstVertices,
                          textures);

    // A successful GPU mesh submission leaves the wgpu target dirty; a CPU
    // fallback would have synchronized and updated the CPU shadow instead.
    CHECK(!target->IsCPUResident());

    int nonBackground = 0;
    std::vector<uint32_t> distinct;
    for (int y = 0; y < TH; ++y)
    {
        const uint8_t* row =
            static_cast<const uint8_t*>(target->GetScanLineForRead(static_cast<tjs_uint>(y)));
        CHECK(row != nullptr);
        for (int x = 0; x < TW; ++x)
        {
            uint32_t pixel = 0;
            std::memcpy(&pixel, row + x * 4, 4);
            if (std::memcmp(row + x * 4, kBg, 4) != 0)
            {
                ++nonBackground;
                if (std::find(distinct.begin(), distinct.end(), pixel) == distinct.end())
                    distinct.push_back(pixel);
            }
        }
    }
    CHECK(nonBackground > 20);
    CHECK(nonBackground < TW * TH);
    CHECK(distinct.size() > 1);

    const uint8_t* corner =
        static_cast<const uint8_t*>(target->GetScanLineForRead(0));
    CHECK(corner != nullptr);
    CHECK(std::memcmp(corner + 0 * 4, kBg, 4) == 0);
    const uint8_t* bottom =
        static_cast<const uint8_t*>(target->GetScanLineForRead(TH - 1));
    CHECK(bottom != nullptr);
    CHECK(std::memcmp(bottom + (TW - 1) * 4, kBg, 4) == 0);

    source->Release();
    target->Release();
    krkrwgpu3::TVPShutdownRenderBackend();
    krkrwgpu3::wg::Close();
    std::puts("MeshStrideContract passed");
    return 0;
}
