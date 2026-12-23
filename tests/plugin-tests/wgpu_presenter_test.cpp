#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "RenderManager.h"
#include "TVPCompositor.h"
#include "TVPEvent.h"
#include "TVPSettings.h"
#include "TransIntf.h"
#include "extrans/wave.h"
#include "TVPTimer.h"
#include "gl/tvpgl.h"
#include "krwg.h"
#include "wgpu/Output.h"

namespace
{
struct HeadlessWgpuScope
{
    std::string prevRenderer;
    HeadlessWgpuScope()
    {
        TVPInitTVPGL();
        prevRenderer = TVPSettings.renderer;
        TVPSettings.renderer = "wgpu";
        REQUIRE(krkrwgpu3::wg::InitHeadlessForTest());
        krkrwgpu3::TVPInitializeRenderBackend();
    }
    ~HeadlessWgpuScope()
    {
        krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
        krkrwgpu3::wg::SetFailNextTextureUploadForTest(0);
        krkrwgpu3::TVPSetUnderlayPresentHook(nullptr);
        TVPSetRenderManager(nullptr);
        krkrwgpu3::TVPShutdownRenderBackend();
        krkrwgpu3::wg::Close();
        TVPSettings.renderer = prevRenderer;
    }
};

std::vector<uint32_t> ReadResourceTopDown(uint64_t resource, int w, int h)
{
    std::vector<uint32_t> out(static_cast<size_t>(w) * h, 0);
    if (krkrwgpu3::wg::TargetReadTopDown(resource, reinterpret_cast<uint8_t*>(out.data()),
                                         out.size() * 4, static_cast<uint32_t>(w * 4)))
        return out;
    // Resource may be a non-target window texture; copy into a scratch target first.
    const uint64_t scratch = krkrwgpu3::wg::TargetCreate(static_cast<uint32_t>(w),
                                                         static_cast<uint32_t>(h));
    REQUIRE(scratch != 0);
    KrLayerOpCmd cmd{};
    cmd.dst = scratch;
    cmd.src = resource;
    cmd.dst_rect[2] = static_cast<uint32_t>(w);
    cmd.dst_rect[3] = static_cast<uint32_t>(h);
    cmd.src_rect[2] = static_cast<uint32_t>(w);
    cmd.src_rect[3] = static_cast<uint32_t>(h);
    cmd.mode = 0; // Copy
    cmd.opacity = 1.0f;
    REQUIRE(krkrwgpu3::wg::LayerOp(cmd));
    REQUIRE(krkrwgpu3::wg::TargetReadTopDown(scratch, reinterpret_cast<uint8_t*>(out.data()),
                                             out.size() * 4, static_cast<uint32_t>(w * 4)));
    krkrwgpu3::wg::TargetDestroy(scratch);
    return out;
}

void FillRectOp(iTVPRenderManager* mgr,
                iTVPTexture2D* tex,
                int x,
                int y,
                int w,
                int h,
                uint32_t rgba)
{
    iTVPRenderMethod* method = mgr->GetRenderMethod("FillARGB");
    REQUIRE(method != nullptr);
    const int colorId = method->EnumParameterID("color");
    REQUIRE(colorId >= 0);
    method->SetParameterColor4B(colorId, rgba);
    tRenderTexRectArray empty;
    mgr->OperateRect(method, tex, tex, tTVPRect(x, y, x + w, y + h), empty);
}

uint32_t PackRGBA(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(a) << 24);
}
} // namespace

TEST_CASE("wgpu presenter initializes mesh pipelines and exposes error details",
          "[wgpu]") {
    KrPresenter* presenter = krwg_presenter_create();
    char error[1024] = {};
    if (!presenter) {
        krwg_last_error(error, sizeof(error));
        std::fprintf(stderr, "wgpu presenter create failed: %s\n", error);
    }
    REQUIRE(presenter != nullptr);
    REQUIRE_FALSE(krwg_last_error(error, sizeof(error)));

    constexpr int w = 73, h = 37;
    const uint64_t target = krwg_target_create(presenter, w, h);
    REQUIRE(target != 0);
    std::vector<uint8_t> src(static_cast<size_t>(w) * h * 4);
    std::vector<uint8_t> out(src.size(), 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &src[(static_cast<size_t>(y) * w + x) * 4];
            p[0] = static_cast<uint8_t>(x * 3 + 7);
            p[1] = static_cast<uint8_t>(y * 5 + 11);
            p[2] = static_cast<uint8_t>((x + y) * 2);
            p[3] = 255;
        }
    }
    REQUIRE(krwg_target_upload(presenter, target, w, h, w * 4, src.data(), src.size()));
    REQUIRE(krwg_target_read(presenter, target, out.data(), out.size(), w * 4));
    REQUIRE(out == src);
    krwg_target_destroy(presenter, target);
    krwg_presenter_destroy(presenter);
}

TEST_CASE("TVPActivateWgpuRenderManager requires explicit -wgpulayer=yes", "[wgpu][layer]")
{
    HeadlessWgpuScope scope;
    TVPSetRenderManager(nullptr);
    tTJSVariant prevValue;
    const bool hadPrev = TVPGetCommandLine(TJS_N("-wgpulayer"), &prevValue);

    TVPSetCommandLine(TJS_N("-wgpulayer"), ttstr(TJS_N("")));
    TVPActivateWgpuRenderManager();
    REQUIRE(TVPIsSoftwareRenderManager());

    TVPSetCommandLine(TJS_N("-wgpulayer"), ttstr(TJS_N("no")));
    TVPActivateWgpuRenderManager();
    REQUIRE(TVPIsSoftwareRenderManager());

    TVPSetCommandLine(TJS_N("-wgpulayer"), ttstr(TJS_N("on")));
    TVPSetRenderManager(nullptr);
    TVPActivateWgpuRenderManager();
    REQUIRE_FALSE(TVPIsSoftwareRenderManager());

    TVPSetCommandLine(TJS_N("-wgpulayer"), ttstr(TJS_N("1")));
    TVPSetRenderManager(nullptr);
    TVPActivateWgpuRenderManager();
    REQUIRE_FALSE(TVPIsSoftwareRenderManager());

    TVPSetCommandLine(TJS_N("-wgpulayer"), ttstr(TJS_N("yes")));
    TVPSetRenderManager(nullptr);
    TVPActivateWgpuRenderManager();
    REQUIRE_FALSE(TVPIsSoftwareRenderManager());
    REQUIRE(std::string(TVPGetRenderManager()->GetName()) == "wgpu");

    if (hadPrev)
        TVPSetCommandLine(TJS_N("-wgpulayer"), ttstr(prevValue));
    else
        TVPSetCommandLine(TJS_N("-wgpulayer"), ttstr(TJS_N("")));
}

TEST_CASE("wgpu window alias survives TVP_COMPACT_LEVEL_MAX present and partial update",
          "[wgpu][layer][alias]")
{
    HeadlessWgpuScope scope;
    iTVPRenderManager* gpuMgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(gpuMgr != nullptr);
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    REQUIRE(backend != nullptr);
    REQUIRE(std::string(backend->GetName()) == "wgpu");

    constexpr int W = 64, H = 64;
    const uint32_t bg = PackRGBA(40, 50, 60, 255);
    const uint32_t cTL = PackRGBA(240, 20, 30, 255);
    const uint32_t cTR = PackRGBA(20, 230, 40, 255);
    const uint32_t cBL = PackRGBA(30, 50, 245, 255);
    const uint32_t cBR = PackRGBA(240, 220, 20, 255);
    const uint32_t cCenter = PackRGBA(220, 40, 210, 255);

    iTVPTexture2D* drawBuf = gpuMgr->CreateTexture2D(nullptr, 0, W, H, TVPTextureFormat::RGBA);
    REQUIRE(drawBuf != nullptr);

    // Paint static scene with 4 distinct corner markers on GPU.
    FillRectOp(gpuMgr, drawBuf, 0, 0, W, H, bg);
    FillRectOp(gpuMgr, drawBuf, 0, 0, 8, 8, cTL);
    FillRectOp(gpuMgr, drawBuf, W - 8, 0, 8, 8, cTR);
    FillRectOp(gpuMgr, drawBuf, 0, H - 8, 8, 8, cBL);
    FillRectOp(gpuMgr, drawBuf, W - 8, H - 8, 8, 8, cBR);

    TVPSprite sprite{};
    sprite.width = W;
    sprite.height = H;
    krkrwgpu3::TVPCreateTexture(sprite);
    REQUIRE(sprite.texture.swTexture != nullptr);

    // Phase 1: present via zero-readback GPU alias.
    const uint64_t aliasId = static_cast<uint64_t>(drawBuf->GetNativeHandle());
    REQUIRE(aliasId != 0);
    REQUIRE(krkrwgpu3::TVPCopyTexture(&sprite, aliasId, W, H, 0, 0, W, H));
    REQUIRE(krkrwgpu3::TVPIsWindowAliasedTarget(aliasId));

    backend->BeginFrame(W, H);
    backend->DrawWindowTexture(sprite.texture.swTexture, 0, 0, static_cast<float>(W),
                               static_cast<float>(H));
    REQUIRE(krkrwgpu3::wg::LastQueuedResourceForTest() == aliasId);
    auto phase1 = ReadResourceTopDown(aliasId, W, H);
    REQUIRE(phase1[2 * W + 2] == cTL);
    REQUIRE(phase1[2 * W + (W - 3)] == cTR);
    REQUIRE(phase1[(H - 3) * W + 2] == cBL);
    REQUIRE(phase1[(H - 3) * W + (W - 3)] == cBR);
    REQUIRE(phase1[32 * W + 32] == bg);

    // Phase 2: trigger TVP_COMPACT_LEVEL_MAX; without modifying any layer, present again.
    TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_MAX);
    REQUIRE_FALSE(krkrwgpu3::TVPIsWindowAliasedTarget(aliasId));

    backend->BeginFrame(W, H);
    backend->DrawWindowTexture(sprite.texture.swTexture, 0, 0, static_cast<float>(W),
                               static_cast<float>(H));
    const uint64_t fallbackRes = krkrwgpu3::wg::LastQueuedResourceForTest();
    REQUIRE(fallbackRes != 0);
    REQUIRE(fallbackRes != aliasId);
    auto phase2 = ReadResourceTopDown(fallbackRes, W, H);
    REQUIRE(phase2[2 * W + 2] == cTL);
    REQUIRE(phase2[2 * W + (W - 3)] == cTR);
    REQUIRE(phase2[(H - 3) * W + 2] == cBL);
    REQUIRE(phase2[(H - 3) * W + (W - 3)] == cBR);
    REQUIRE(phase2[32 * W + 32] == bg);

    // Phase 3: partially update only a small center rect and present again.
    FillRectOp(gpuMgr, drawBuf, 28, 28, 8, 8, cCenter);
    const uint64_t reboundId = static_cast<uint64_t>(drawBuf->GetNativeHandle());
    REQUIRE(reboundId != 0);
    REQUIRE(krkrwgpu3::TVPCopyTexture(&sprite, reboundId, W, H, 28, 28, 8, 8));

    backend->BeginFrame(W, H);
    backend->DrawWindowTexture(sprite.texture.swTexture, 0, 0, static_cast<float>(W),
                               static_cast<float>(H));
    REQUIRE(krkrwgpu3::wg::LastQueuedResourceForTest() == reboundId);
    auto phase3 = ReadResourceTopDown(reboundId, W, H);
    REQUIRE(phase3[2 * W + 2] == cTL);
    REQUIRE(phase3[2 * W + (W - 3)] == cTR);
    REQUIRE(phase3[(H - 3) * W + 2] == cBL);
    REQUIRE(phase3[(H - 3) * W + (W - 3)] == cBR);
    REQUIRE(phase3[32 * W + 32] == cCenter);
    REQUIRE(phase3[20 * W + 20] == bg);

    krkrwgpu3::TVPDestroyTexture(&sprite);
    drawBuf->Release();
}

TEST_CASE("wgpu texture SyncCPU failure preserves GPU content and recovers on retry",
          "[wgpu][layer][readback]")
{
    HeadlessWgpuScope scope;
    iTVPRenderManager* gpuMgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(gpuMgr != nullptr);

    constexpr int W = 16, H = 16;
    const uint32_t oldCpuColor = PackRGBA(0x33, 0x22, 0x11, 0xFF);
    const uint32_t gpuColor = PackRGBA(0xCC, 0xBB, 0xAA, 0xFF);
    const uint32_t patchColor = PackRGBA(0x10, 0xF0, 0x20, 0xFF);

    std::vector<uint32_t> init(W * H, oldCpuColor);
    iTVPTexture2D* tex =
        gpuMgr->CreateTexture2D(init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    REQUIRE(tex != nullptr);

    // Draw new color on GPU; CPU shadow still holds oldCpuColor.
    FillRectOp(gpuMgr, tex, 0, 0, W, H, gpuColor);
    REQUIRE_FALSE(tex->IsCPUResident());

    // Inject readback failures across all CPU read/write accessors.
    krkrwgpu3::wg::SetFailNextTargetReadForTest(16);

    REQUIRE(tex->GetScanLineForRead(0) == nullptr);
    REQUIRE_FALSE(tex->IsCPUResident());

    REQUIRE(tex->GetScanLineForWrite(4) == nullptr);
    REQUIRE_FALSE(tex->IsCPUResident());

    REQUIRE(tex->GetPoint(4, 4) != oldCpuColor);
    REQUIRE_FALSE(tex->IsCPUResident());

    tex->SetPoint(4, 4, patchColor);
    REQUIRE_FALSE(tex->IsCPUResident());

    std::vector<uint32_t> patch(4 * 4, patchColor);
    tex->Update(patch.data(), TVPTextureFormat::RGBA, 4 * 4, tTVPRect(2, 2, 6, 6));
    REQUIRE_FALSE(tex->IsCPUResident());

    void* picData = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
    tjs_int picPitch = 123;
    tex->GetTextureData(&picData, picPitch);
    REQUIRE(picData == nullptr);
    REQUIRE_FALSE(tex->IsCPUResident());

    // CPU-fallback method must abort cleanly without crashing or clobbering GPU state.
    iTVPRenderMethod* gray = gpuMgr->GetRenderMethod("DoGrayScale");
    REQUIRE(gray != nullptr);
    tRenderTexRectArray empty;
    gpuMgr->OperateRect(gray, tex, tex, tTVPRect(0, 0, W, H), empty);
    REQUIRE_FALSE(tex->IsCPUResident());

    // Clear failure injection and retry: prior GPU draw must be 100% intact.
    krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
    REQUIRE(tex->GetPoint(4, 4) == gpuColor);
    REQUIRE_FALSE(tex->IsCPUResident());
    REQUIRE(tex->GetScanLineForRead(0) != nullptr);
    REQUIRE(tex->IsCPUResident());
    for (int y = 0; y < H; ++y)
    {
        const auto* row = static_cast<const uint32_t*>(tex->GetScanLineForRead(y));
        REQUIRE(row != nullptr);
        for (int x = 0; x < W; ++x)
            REQUIRE(row[x] == gpuColor);
    }

    // Subsequent partial write and GPU copy must reflect both patchColor and intact gpuColor.
    tex->SetPoint(4, 4, patchColor);
    iTVPTexture2D* dst = gpuMgr->CreateTexture2D(nullptr, 0, W, H, TVPTextureFormat::RGBA);
    REQUIRE(dst != nullptr);
    iTVPRenderMethod* copy = gpuMgr->GetRenderMethod("Copy");
    REQUIRE(copy != nullptr);
    tRenderTexRectArray::Element srcElem[1] = {{tex, tTVPRect(0, 0, W, H)}};
    tRenderTexRectArray srcArr(srcElem, 1);
    gpuMgr->OperateRect(copy, dst, dst, tTVPRect(0, 0, W, H), srcArr);
    REQUIRE(dst->GetPoint(4, 4) == patchColor);
    REQUIRE(dst->GetPoint(0, 0) == gpuColor);

    dst->Release();
    tex->Release();
}

TEST_CASE("wgpu geometry fallback aborts safely when GPU readback fails",
          "[wgpu][layer][readback]")
{
    HeadlessWgpuScope scope;
    iTVPRenderManager* gpuMgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(gpuMgr != nullptr);
    constexpr int W = 8, H = 8;
    const uint32_t gpuColor = PackRGBA(0xCC, 0xBB, 0xAA, 0xFF);
    std::vector<uint32_t> init(W * H, PackRGBA(0x11, 0x22, 0x33, 0xFF));
    iTVPTexture2D* tex =
        gpuMgr->CreateTexture2D(init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    REQUIRE(tex != nullptr);
    FillRectOp(gpuMgr, tex, 0, 0, W, H, gpuColor);
    REQUIRE_FALSE(tex->IsCPUResident());

    iTVPRenderMethod* method = gpuMgr->GetRenderMethod("Copy");
    REQUIRE(method != nullptr);
    tRenderTexQuadArray::Element elems[1] = {{tex, nullptr}};
    tRenderTexQuadArray quads(elems, 1);
    tTVPPointD pts[6] = {};
    const tTVPRect clip(0, 0, W, H);

    krkrwgpu3::wg::SetFailNextTargetReadForTest(16);
    // Must abort cleanly instead of dereferencing null scanlines in the inherited
    // software geometry implementation.
    gpuMgr->OperateTriangles(method, 2, tex, tex, clip, pts, quads);
    gpuMgr->OperatePerspective(method, 1, tex, tex, clip, pts, quads);
    REQUIRE_FALSE(tex->IsCPUResident());

    krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
    REQUIRE(tex->GetPoint(2, 2) == gpuColor);
    tex->Release();
}

TEST_CASE("wgpu axis-aligned triangle geometry avoids CPU readback", "[wgpu][geometry]")
{
    HeadlessWgpuScope scope;
    auto* mgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(mgr != nullptr);
    constexpr int W = 8, H = 8;
    const uint32_t gpuColor = PackRGBA(0x33, 0x66, 0x99, 0xFF);
    auto* src = mgr->CreateTexture2D(nullptr, 0, W, H, TVPTextureFormat::RGBA);
    auto* dst = mgr->CreateTexture2D(nullptr, 0, W, H, TVPTextureFormat::RGBA);
    REQUIRE(src != nullptr);
    REQUIRE(dst != nullptr);
    FillRectOp(mgr, src, 0, 0, W, H, gpuColor);
    REQUIRE_FALSE(src->IsCPUResident());

    iTVPRenderMethod* method = mgr->GetRenderMethod("Copy");
    REQUIRE(method != nullptr);
    tTVPPointD srcPts[6] = {};
    tTVPPointD dstPts[6] = {};
    srcPts[0] = {0.0, 0.0};
    srcPts[1] = {(double)W, 0.0};
    srcPts[2] = {0.0, (double)H};
    srcPts[3] = {(double)W, (double)H};
    srcPts[5] = {(double)W, (double)H};
    dstPts[0] = {0.0, 0.0};
    dstPts[1] = {(double)W, 0.0};
    dstPts[2] = {0.0, (double)H};
    dstPts[3] = {(double)W, (double)H};
    dstPts[5] = {(double)W, (double)H};
    tRenderTexQuadArray::Element elems[1] = {{src, srcPts}};
    tRenderTexQuadArray quads(elems, 1);
    const tTVPRect clip(0, 0, W, H);

    // The axis-aligned rectangle path must go through GPU OperateRect and not
    // consume a GPU->CPU readback.
    krkrwgpu3::wg::SetFailNextTargetReadForTest(1);
    mgr->OperateTriangles(method, 2, dst, dst, clip, dstPts, quads);
    mgr->OperatePerspective(method, 1, dst, dst, clip, dstPts, quads);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
    CHECK_FALSE(src->IsCPUResident());
    CHECK_FALSE(dst->IsCPUResident());
    CHECK(dst->GetPoint(2, 2) == gpuColor);
    // Single-pixel GetPoint must not force a full-layer CPU sync.
    CHECK_FALSE(dst->IsCPUResident());
    dst->Release();
    src->Release();
}

TEST_CASE("wgpu window texture upload failure is propagated and recoverable",
          "[wgpu][layer][upload]")
{
    HeadlessWgpuScope scope;
    constexpr int W = 8, H = 8;
    std::vector<uint32_t> pixels(W * H, PackRGBA(10, 20, 30, 255));
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    REQUIRE(backend != nullptr);
    REQUIRE(std::string(backend->GetName()) == "wgpu");

    TVPSprite sprite{};
    sprite.width = W;
    sprite.height = H;
    krkrwgpu3::TVPCreateTexture(sprite);
    REQUIRE(sprite.texture.swTexture != nullptr);

    krkrwgpu3::wg::SetFailNextTextureUploadForTest(1);
    REQUIRE_FALSE(krkrwgpu3::TVPUpdateTexture(&sprite, reinterpret_cast<uint8_t*>(pixels.data()),
                                              W, H, W * 4));
    REQUIRE(krkrwgpu3::TVPUpdateTexture(&sprite, reinterpret_cast<uint8_t*>(pixels.data()), W,
                                        H, W * 4));
    krkrwgpu3::TVPDestroyTexture(&sprite);
}

TEST_CASE("wgpu 2D layer manager matches C++ software manager across all layer modes",
          "[wgpu][layer][modes]")
{
    HeadlessWgpuScope scope;
    iTVPRenderManager* swMgr = TVPGetSoftwareRenderManager();
    iTVPRenderManager* gpuMgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(swMgr != nullptr);
    REQUIRE(gpuMgr != nullptr);

    constexpr int W = 16, H = 8;
    std::vector<uint32_t> dstInit(W * H);
    std::vector<uint32_t> srcInit(W * H);
    std::vector<uint32_t> src2Init(W * H);
    const uint8_t alphas[8] = {0, 1, 64, 128, 180, 192, 254, 255};
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            const uint8_t dr = static_cast<uint8_t>((x * 17 + y * 29) & 255);
            const uint8_t dg = static_cast<uint8_t>((x * 31 + y * 13 + 70) & 255);
            const uint8_t db = static_cast<uint8_t>((x * 7 + y * 43 + 140) & 255);
            const uint8_t da = alphas[(x + y) & 7];
            dstInit[y * W + x] = PackRGBA(dr, dg, db, da);

            const uint8_t sr = static_cast<uint8_t>((255 - x * 15 + y * 19) & 255);
            const uint8_t sg = static_cast<uint8_t>((x * 23 + 200 - y * 25) & 255);
            const uint8_t sb = static_cast<uint8_t>((x * 41 + y * 11 + 33) & 255);
            const uint8_t sa = alphas[(x * 3 + y + 2) & 7];
            srcInit[y * W + x] = PackRGBA(sr, sg, sb, sa);

            const uint8_t s2r = static_cast<uint8_t>((x * 11 + y * 37 + 90) & 255);
            const uint8_t s2g = static_cast<uint8_t>((255 - x * 19 + y * 7) & 255);
            const uint8_t s2b = static_cast<uint8_t>((x * 29 + y * 17 + 15) & 255);
            const uint8_t s2a = alphas[(x * 5 + y + 5) & 7];
            src2Init[y * W + x] = PackRGBA(s2r, s2g, s2b, s2a);
        }
    }
    // Include extreme boundary pairs in row 0.
    dstInit[0] = PackRGBA(0, 0, 0, 0);
    srcInit[0] = PackRGBA(255, 255, 255, 255);
    dstInit[1] = PackRGBA(255, 128, 0, 255);
    srcInit[1] = PackRGBA(0, 128, 255, 128);
    dstInit[2] = PackRGBA(128, 254, 1, 128);
    srcInit[2] = PackRGBA(255, 1, 254, 255);
    dstInit[3] = PackRGBA(200, 100, 50, 0);
    srcInit[3] = PackRGBA(50, 150, 250, 0);

    struct ModeSpec
    {
        const char* name;
        int sources;
        bool hasColor;
        bool hasOpa;
        int maxTol;
    };
    const ModeSpec specs[] = {
        {"Copy", 1, false, false, 0},
        {"CopyOpaqueImage", 1, false, false, 0},
        {"CopyColor", 1, false, false, 0},
        {"CopyMask", 1, false, false, 0},
        {"FillARGB", 0, true, false, 0},
        {"FillColor", 0, true, false, 0},
        {"FillMask", 0, false, true, 0},
        {"RemoveConstOpacity", 0, false, true, 2},
        {"AlphaBlend", 1, false, true, 2},
        {"PsAlphaBlend", 1, false, true, 2},
        {"AdditiveAlphaBlend", 1, false, true, 3},
        {"ConstColorAlphaBlend", 0, true, true, 2},
        {"ConstAlphaBlend_HDA", 1, false, true, 2},
        {"ConstAlphaBlend_SD", 2, false, true, 2},
        {"AlphaBlend_SD", 1, false, true, 2},
        {"AddBlend", 1, false, true, 2},
        {"PsAddBlend", 1, false, true, 3},
        {"ConstColorAlphaBlend_a", 0, true, true, 3},
        {"ConstAlphaBlend", 1, false, true, 2},
        {"AlphaBlend_a", 1, false, true, 3},
        {"AdditiveAlphaBlend_a", 1, false, true, 3},
        {"ConstAlphaBlend_a", 1, false, true, 2},
        {"AlphaBlend_d", 1, false, true, 2},
        {"ConstAlphaBlend_d", 1, false, true, 2},
        {"ConstColorAlphaBlend_d", 0, true, true, 2},
        {"SubBlend", 1, false, true, 2},
        {"PsSubBlend", 1, false, true, 2},
        {"ColorDodgeBlend", 1, false, true, 3},
        {"PsColorDodgeBlend", 1, false, true, 3},
        {"PsColorDodge5Blend", 1, false, true, 3},
        {"ConstAlphaBlend_SD_a", 2, false, true, 2},
        {"ConstAlphaBlend_SD_d", 2, false, true, 2},
        {"DarkenBlend", 1, false, true, 2},
        {"PsDarkenBlend", 1, false, true, 2},
        {"LightenBlend", 1, false, true, 2},
        {"PsLightenBlend", 1, false, true, 2},
        {"PsOverlayBlend", 1, false, true, 3},
        {"PsHardLightBlend", 1, false, true, 3},
        {"PsSoftLightBlend", 1, false, true, 3},
        {"PsColorBurnBlend", 1, false, true, 3},
        {"PsDiffBlend", 1, false, true, 3},
        {"PsDiff5Blend", 1, false, true, 3},
        {"MulBlend", 1, false, true, 2},
        {"MulBlend_HDA", 1, false, true, 2},
        {"PsMulBlend", 1, false, true, 2},
        {"ScreenBlend", 1, false, true, 2},
        {"PsScreenBlend", 1, false, true, 2},
        {"PsExclusionBlend", 1, false, true, 3},
    };

    const int opacities[] = {0, 85, 128, 200, 255};
    const uint32_t fillColor = PackRGBA(210, 45, 165, 120);
    const tTVPRect fullRect(0, 0, W, H);

    iTVPTexture2D* swSrc = swMgr->CreateTexture2D(srcInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* swSrc2 = swMgr->CreateTexture2D(src2Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuSrc = gpuMgr->CreateTexture2D(srcInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuSrc2 = gpuMgr->CreateTexture2D(src2Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);

    for (const auto& spec : specs)
    {
        iTVPRenderMethod* swMethod = swMgr->GetRenderMethod(spec.name);
        iTVPRenderMethod* gpuMethod = gpuMgr->GetRenderMethod(spec.name);
        INFO("mode=" << spec.name);
        REQUIRE(swMethod != nullptr);
        REQUIRE(gpuMethod != nullptr);

        const int opaListCount = spec.hasOpa ? 5 : 1;
        for (int oi = 0; oi < opaListCount; ++oi)
        {
            const int opa = spec.hasOpa ? opacities[oi] : 255;
            if (spec.hasColor)
            {
                const int cidSw = swMethod->EnumParameterID("color");
                const int cidGpu = gpuMethod->EnumParameterID("color");
                REQUIRE(cidSw >= 0);
                REQUIRE(cidGpu >= 0);
                swMethod->SetParameterColor4B(cidSw, fillColor);
                gpuMethod->SetParameterColor4B(cidGpu, fillColor);
            }
            if (spec.hasOpa)
            {
                const int oidSw = swMethod->EnumParameterID("opacity");
                const int oidGpu = gpuMethod->EnumParameterID("opacity");
                REQUIRE(oidSw >= 0);
                REQUIRE(oidGpu >= 0);
                swMethod->SetParameterOpa(oidSw, opa);
                gpuMethod->SetParameterOpa(oidGpu, opa);
            }

            std::vector<uint32_t> swDstBuf = dstInit;
            iTVPTexture2D* swDst =
                swMgr->CreateTexture2D(swDstBuf.data(), W * 4, W, H, TVPTextureFormat::RGBA);
            iTVPTexture2D* gpuDst =
                gpuMgr->CreateTexture2D(dstInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);

            tRenderTexRectArray::Element swElems[2] = {{swSrc, fullRect}, {swSrc2, fullRect}};
            tRenderTexRectArray::Element gpuElems[2] = {{gpuSrc, fullRect}, {gpuSrc2, fullRect}};
            tRenderTexRectArray swArr(swElems, static_cast<size_t>(spec.sources));
            tRenderTexRectArray gpuArr(gpuElems, static_cast<size_t>(spec.sources));

            swMgr->OperateRect(swMethod, swDst, swDst, fullRect, swArr);
            gpuMgr->OperateRect(gpuMethod, gpuDst, gpuDst, fullRect, gpuArr);
            // All 45 table modes must be executed on the GPU path, not the CPU fallback.
            REQUIRE_FALSE(gpuDst->IsCPUResident());

            int maxDiff = 0;
            int worstX = -1, worstY = -1, worstCh = -1;
            int worstSw = 0, worstGpu = 0;
            uint32_t worstD = 0, worstS = 0, worstS2 = 0;
            for (int y = 0; y < H; ++y)
            {
                const auto* swRow = static_cast<const uint32_t*>(swDst->GetScanLineForRead(y));
                const auto* gpuRow = static_cast<const uint32_t*>(gpuDst->GetScanLineForRead(y));
                REQUIRE(swRow != nullptr);
                REQUIRE(gpuRow != nullptr);
                for (int x = 0; x < W; ++x)
                {
                    const uint32_t a = swRow[x];
                    const uint32_t b = gpuRow[x];
                    for (int ch = 0; ch < 4; ++ch)
                    {
                        const int va = static_cast<int>((a >> (ch * 8)) & 0xffu);
                        const int vb = static_cast<int>((b >> (ch * 8)) & 0xffu);
                        const int diff = std::abs(va - vb);
                        if (diff > maxDiff)
                        {
                            maxDiff = diff;
                            worstX = x;
                            worstY = y;
                            worstCh = ch;
                            worstSw = va;
                            worstGpu = vb;
                            worstD = dstInit[y * W + x];
                            worstS = srcInit[y * W + x];
                            worstS2 = src2Init[y * W + x];
                        }
                    }
                }
            }
            if (maxDiff > spec.maxTol)
            {
                std::fprintf(stderr,
                             "DIFF mode=%s opa=%d maxDiff=%d (tol=%d) at (%d,%d) ch=%d "
                             "sw=%d gpu=%d d=0x%08x s=0x%08x s2=0x%08x\n",
                             spec.name, opa, maxDiff, spec.maxTol, worstX, worstY, worstCh,
                             worstSw, worstGpu, worstD, worstS, worstS2);
            }
            CHECK(maxDiff <= spec.maxTol);

            swDst->Release();
            gpuDst->Release();
        }
    }

    // Multi-layer composition stack (semi-transparent + mixed modes).
    {
        std::vector<uint32_t> swDstBuf = dstInit;
        iTVPTexture2D* swDst =
            swMgr->CreateTexture2D(swDstBuf.data(), W * 4, W, H, TVPTextureFormat::RGBA);
        iTVPTexture2D* gpuDst =
            gpuMgr->CreateTexture2D(dstInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);
        const struct
        {
            const char* name;
            int opa;
            bool useSrc2;
        } stack[] = {
            {"AlphaBlend_d", 200, false},
            {"PsMulBlend", 150, true},
            {"AdditiveAlphaBlend", 180, false},
            {"PsScreenBlend", 128, true},
            {"AlphaBlend", 210, false},
        };
        for (const auto& step : stack)
        {
            auto* sm = swMgr->GetRenderMethod(step.name);
            auto* gm = gpuMgr->GetRenderMethod(step.name);
            sm->SetParameterOpa(sm->EnumParameterID("opacity"), step.opa);
            gm->SetParameterOpa(gm->EnumParameterID("opacity"), step.opa);
            tRenderTexRectArray::Element se[1] = {{step.useSrc2 ? swSrc2 : swSrc, fullRect}};
            tRenderTexRectArray::Element ge[1] = {{step.useSrc2 ? gpuSrc2 : gpuSrc, fullRect}};
            tRenderTexRectArray sa(se, 1);
            tRenderTexRectArray ga(ge, 1);
            swMgr->OperateRect(sm, swDst, swDst, fullRect, sa);
            gpuMgr->OperateRect(gm, gpuDst, gpuDst, fullRect, ga);
            REQUIRE_FALSE(gpuDst->IsCPUResident());
        }
        int maxDiff = 0;
        for (int y = 0; y < H; ++y)
        {
            const auto* swRow = static_cast<const uint32_t*>(swDst->GetScanLineForRead(y));
            const auto* gpuRow = static_cast<const uint32_t*>(gpuDst->GetScanLineForRead(y));
            for (int x = 0; x < W; ++x)
            {
                for (int ch = 0; ch < 4; ++ch)
                {
                    const int va = static_cast<int>((swRow[x] >> (ch * 8)) & 0xffu);
                    const int vb = static_cast<int>((gpuRow[x] >> (ch * 8)) & 0xffu);
                    maxDiff = std::max(maxDiff, std::abs(va - vb));
                }
            }
        }
        INFO("multi-layer stack maxDiff=" << maxDiff);
        CHECK(maxDiff <= 3);
        swDst->Release();
        gpuDst->Release();
    }

    swSrc->Release();
    swSrc2->Release();
    gpuSrc->Release();
    gpuSrc2->Release();
}

TEST_CASE("wgpu window probe covers late hook registration and static updates",
          "[wgpu][probe]")
{
    HeadlessWgpuScope scope;
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    TVPSprite sp{};
    sp.width = sp.height = 64;
    krkrwgpu3::TVPCreateTexture(sp);
    std::vector<uint32_t> pixels(4096, PackRGBA(170, 80, 80, 0));
    auto* data = reinterpret_cast<uint8_t*>(pixels.data());
    krkrwgpu3::TVPSetUnderlayPresentHook(nullptr);
    REQUIRE(krkrwgpu3::TVPUpdateTexture(&sp, data, 64, 64, 256));
    krkrwgpu3::TVPSetUnderlayPresentHook([](int, int, float, float, float, float) {});
    REQUIRE(krkrwgpu3::TVPUpdateTexture(&sp, data, 64, 64, 256, 0, 0, 4, 4));
    krkrwgpu3::TVPSceneProbeStats stats{};
    for (int i = 0; i < 15; ++i)
        backend->ProbeSceneTexture(sp.texture.swTexture, stats);
    CHECK(stats.clearRatio > 0.9f);
    REQUIRE(krkrwgpu3::TVPUpdateTexture(&sp, data, 64, 64, 256));
    backend->ProbeSceneTexture(sp.texture.swTexture, stats);
    CHECK(stats.clearRatio > 0.9f);
    std::fill(pixels.begin(), pixels.end(), PackRGBA(12, 12, 12, 255));
    REQUIRE(krkrwgpu3::TVPUpdateTexture(&sp, data, 64, 64, 256));
    for (int i = 0; i < 15; ++i)
        backend->ProbeSceneTexture(sp.texture.swTexture, stats);
    CHECK(stats.clearRatio == 0.0f);
    krkrwgpu3::TVPSetUnderlayPresentHook(nullptr);
    krkrwgpu3::TVPDestroyTexture(&sp);
}

TEST_CASE("wgpu resize readback failure returns null and preserves source", "[wgpu][readback]")
{
    HeadlessWgpuScope scope;
    auto* mgr = TVPGetRenderManager(TJS_N("wgpu"));
    auto* src = mgr->CreateTexture2D(nullptr, 0, 16, 16, TVPTextureFormat::RGBA);
    FillRectOp(mgr, src, 0, 0, 16, 16, 0xffabcdef);
    REQUIRE_FALSE(src->IsCPUResident());
    krkrwgpu3::wg::SetFailNextTargetReadForTest(1);
    auto* failed = mgr->CreateTexture2D(8193, 16, src);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
    CHECK(failed == nullptr);
    CHECK(src->GetPoint(0, 0) == 0xffabcdef);
    auto* dst = mgr->CreateTexture2D(8193, 16, src);
    REQUIRE(dst != nullptr);
    CHECK(dst->GetPoint(0, 0) == 0xffabcdef);
    dst->Release();
    src->Release();
}

TEST_CASE("wgpu affine and perspective quads render on GPU without readback",
          "[wgpu][geometry][mesh]")
{
    HeadlessWgpuScope scope;
    auto* mgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(mgr != nullptr);
    const uint32_t red = PackRGBA(255, 0, 0, 255);
    const uint32_t blue = PackRGBA(0, 0, 255, 255);
    auto* src = mgr->CreateTexture2D(nullptr, 0, 4, 4, TVPTextureFormat::RGBA);
    auto* dst = mgr->CreateTexture2D(nullptr, 0, 8, 8, TVPTextureFormat::RGBA);
    REQUIRE(src != nullptr);
    REQUIRE(dst != nullptr);
    FillRectOp(mgr, src, 0, 0, 4, 4, red);
    FillRectOp(mgr, dst, 0, 0, 8, 8, blue);

    tTVPPointD srcPts[6] = {{0, 0}, {4, 0}, {0, 4}, {4, 0}, {0, 4}, {4, 4}};
    // Diamond: LT(4,0), RT(8,4), LB(0,4), RB(4,8).
    tTVPPointD dstPts[6] = {{4, 0}, {8, 4}, {0, 4}, {8, 4}, {0, 4}, {4, 8}};
    tRenderTexQuadArray::Element elems[1] = {{src, srcPts}};
    tRenderTexQuadArray quads(elems, 1);
    const tTVPRect clip(0, 0, 8, 8);

    auto* copy = mgr->GetRenderMethod("Copy");
    REQUIRE(copy != nullptr);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(1);
    mgr->OperateTriangles(copy, 2, dst, dst, clip, dstPts, quads);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
    CHECK(dst->GetPoint(4, 4) == red);
    CHECK(dst->GetPoint(0, 0) == blue);

    // PerspectiveAlphaBlend_a over an opaque blue background.
    FillRectOp(mgr, dst, 0, 0, 8, 8, blue);
    auto* persp = mgr->GetRenderMethod("PerspectiveAlphaBlend_a");
    REQUIRE(persp != nullptr);
    const int opaId = persp->EnumParameterID("opacity");
    if (opaId >= 0)
        persp->SetParameterOpa(opaId, 255);
    tTVPPointD dstQuad[4] = {{4, 0}, {8, 4}, {0, 4}, {4, 8}};
    tTVPPointD srcQuad[4] = {{0, 0}, {4, 0}, {0, 4}, {4, 4}};
    tRenderTexQuadArray::Element quadElems[1] = {{src, srcQuad}};
    tRenderTexQuadArray quadArr(quadElems, 1);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(1);
    mgr->OperatePerspective(persp, 1, dst, nullptr, clip, dstQuad, quadArr);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
    CHECK(dst->GetPoint(4, 4) == red);
    CHECK(dst->GetPoint(0, 0) == blue);
    dst->Release();
    src->Release();
}

TEST_CASE("wgpu universal transition blend runs on GPU with gray rule", "[wgpu][layer]")
{
    HeadlessWgpuScope scope;
    auto* mgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(mgr != nullptr);
    const uint32_t red = PackRGBA(255, 0, 0, 255);
    const uint32_t green = PackRGBA(0, 255, 0, 255);
    const uint32_t blue = PackRGBA(0, 0, 255, 255);
    auto* s1 = mgr->CreateTexture2D(nullptr, 0, 8, 8, TVPTextureFormat::RGBA);
    auto* s2 = mgr->CreateTexture2D(nullptr, 0, 8, 8, TVPTextureFormat::RGBA);
    auto* rule = mgr->CreateTexture2D(nullptr, 0, 8, 8, TVPTextureFormat::Gray);
    auto* dst = mgr->CreateTexture2D(nullptr, 0, 8, 8, TVPTextureFormat::RGBA);
    REQUIRE(s1 && s2 && rule && dst);
    FillRectOp(mgr, s1, 0, 0, 8, 8, red);
    FillRectOp(mgr, s2, 0, 0, 8, 8, green);
    std::vector<uint8_t> gray(64, 128);
    rule->Update(gray.data(), TVPTextureFormat::Gray, 8, tTVPRect(0, 0, 8, 8));
    FillRectOp(mgr, dst, 0, 0, 8, 8, blue);

    auto* method = mgr->GetRenderMethod("UnivTransBlend_a");
    REQUIRE(method != nullptr);
    const int phaseId = method->EnumParameterID("phase");
    const int vagueId = method->EnumParameterID("vague");
    REQUIRE(phaseId >= 0);
    REQUIRE(vagueId >= 0);
    method->SetParameterInt(vagueId, 64);
    method->SetParameterInt(phaseId, 255);
    tRenderTexRectArray::Element elems[3] = {
        {s1, tTVPRect(0, 0, 8, 8)},
        {s2, tTVPRect(0, 0, 8, 8)},
        {rule, tTVPRect(0, 0, 8, 8)},
    };
    tRenderTexRectArray srcs(elems, 3);
    const tTVPRect rc(0, 0, 8, 8);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(1);
    mgr->OperateRect(method, dst, nullptr, rc, srcs);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
    CHECK(dst->GetPoint(4, 4) == green);

    // With phase 128, rule=128 selects source 1.
    method->SetParameterInt(phaseId, 128);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(1);
    mgr->OperateRect(method, dst, nullptr, rc, srcs);
    krkrwgpu3::wg::SetFailNextTargetReadForTest(0);
    CHECK(dst->GetPoint(4, 4) == red);
    dst->Release();
    rule->Release();
    s2->Release();
    s1->Release();
}

TEST_CASE("wgpu universal transition modes match software across phase and vague",
          "[wgpu][layer][modes][univ]")
{
    HeadlessWgpuScope scope;
    iTVPRenderManager* swMgr = TVPGetSoftwareRenderManager();
    iTVPRenderManager* gpuMgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(swMgr != nullptr);
    REQUIRE(gpuMgr != nullptr);

    constexpr int W = 16, H = 8;
    std::vector<uint32_t> dstInit(W * H), src1Init(W * H), src2Init(W * H);
    std::vector<uint8_t> ruleInit(W * H);
    const uint8_t alphas[8] = {0, 1, 64, 128, 180, 192, 254, 255};
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            const int i = y * W + x;
            dstInit[i] = PackRGBA((x * 17 + y * 29) & 255, (x * 31 + y * 13 + 70) & 255,
                                  (x * 7 + y * 43 + 140) & 255, alphas[(x + y) & 7]);
            src1Init[i] = PackRGBA((255 - x * 15 + y * 19) & 255, (x * 23 + 200 - y * 25) & 255,
                                   (x * 41 + y * 11 + 33) & 255, alphas[(x * 3 + y + 2) & 7]);
            src2Init[i] = PackRGBA((x * 11 + y * 37 + 90) & 255, (255 - x * 19 + y * 7) & 255,
                                   (x * 29 + y * 17 + 15) & 255, alphas[(x * 5 + y + 5) & 7]);
            ruleInit[i] = static_cast<uint8_t>((x * 13 + y * 31 + 7) & 255);
        }
    }
    const tTVPRect fullRect(0, 0, W, H);
    iTVPTexture2D* swSrc1 =
        swMgr->CreateTexture2D(src1Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* swSrc2 =
        swMgr->CreateTexture2D(src2Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* swRule =
        swMgr->CreateTexture2D(ruleInit.data(), W, W, H, TVPTextureFormat::Gray);
    iTVPTexture2D* gpuSrc1 =
        gpuMgr->CreateTexture2D(src1Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuSrc2 =
        gpuMgr->CreateTexture2D(src2Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuRule =
        gpuMgr->CreateTexture2D(ruleInit.data(), W, W, H, TVPTextureFormat::Gray);

    const char* names[] = {"UnivTransBlend", "UnivTransBlend_a", "UnivTransBlend_d"};
    const int phases[] = {0, 64, 128, 200, 255, 320};
    const int vagues[] = {0, 1, 32, 64, 128, 511, 512, 600};
    for (const char* name : names)
    {
        iTVPRenderMethod* swMethod = swMgr->GetRenderMethod(name);
        iTVPRenderMethod* gpuMethod = gpuMgr->GetRenderMethod(name);
        REQUIRE(swMethod != nullptr);
        REQUIRE(gpuMethod != nullptr);
        const int swPhase = swMethod->EnumParameterID("phase");
        const int swVague = swMethod->EnumParameterID("vague");
        const int gpuPhase = gpuMethod->EnumParameterID("phase");
        const int gpuVague = gpuMethod->EnumParameterID("vague");
        REQUIRE(swPhase >= 0);
        REQUIRE(swVague >= 0);
        REQUIRE(gpuPhase >= 0);
        REQUIRE(gpuVague >= 0);
        for (int vague : vagues)
        {
            swMethod->SetParameterInt(swVague, vague);
            gpuMethod->SetParameterInt(gpuVague, vague);
            for (int phase : phases)
            {
                swMethod->SetParameterInt(swPhase, phase);
                gpuMethod->SetParameterInt(gpuPhase, phase);
                iTVPTexture2D* swDst =
                    swMgr->CreateTexture2D(dstInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);
                iTVPTexture2D* gpuDst =
                    gpuMgr->CreateTexture2D(dstInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);
                tRenderTexRectArray::Element swElems[3] = {
                    {swSrc1, fullRect}, {swSrc2, fullRect}, {swRule, fullRect}};
                tRenderTexRectArray::Element gpuElems[3] = {
                    {gpuSrc1, fullRect}, {gpuSrc2, fullRect}, {gpuRule, fullRect}};
                tRenderTexRectArray swArr(swElems, 3);
                tRenderTexRectArray gpuArr(gpuElems, 3);
                swMgr->OperateRect(swMethod, swDst, swDst, fullRect, swArr);
                gpuMgr->OperateRect(gpuMethod, gpuDst, gpuDst, fullRect, gpuArr);
                INFO("mode=" << name << " phase=" << phase << " vague=" << vague);
                REQUIRE_FALSE(gpuDst->IsCPUResident());
                int maxDiff = 0;
                for (int y = 0; y < H; ++y)
                {
                    const auto* swRow = static_cast<const uint32_t*>(swDst->GetScanLineForRead(y));
                    const auto* gpuRow = static_cast<const uint32_t*>(gpuDst->GetScanLineForRead(y));
                    for (int x = 0; x < W; ++x)
                    {
                        for (int ch = 0; ch < 4; ++ch)
                        {
                            const int va = static_cast<int>((swRow[x] >> (ch * 8)) & 0xffu);
                            const int vb = static_cast<int>((gpuRow[x] >> (ch * 8)) & 0xffu);
                            maxDiff = std::max(maxDiff, std::abs(va - vb));
                        }
                    }
                }
                if (maxDiff > 3)
                    std::fprintf(stderr, "UNIV DIFF mode=%s phase=%d vague=%d maxDiff=%d\n",
                                 name, phase, vague, maxDiff);
                CHECK(maxDiff <= 3);
                swDst->Release();
                gpuDst->Release();
            }
        }
    }
    swRule->Release();
    swSrc2->Release();
    swSrc1->Release();
    gpuRule->Release();
    gpuSrc2->Release();
    gpuSrc1->Release();
}

TEST_CASE("wgpu non-axis mesh paths match software blends and honor scissor",
          "[wgpu][geometry][mesh][modes]")
{
    HeadlessWgpuScope scope;
    iTVPRenderManager* swMgr = TVPGetSoftwareRenderManager();
    iTVPRenderManager* gpuMgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(swMgr != nullptr);
    REQUIRE(gpuMgr != nullptr);

    constexpr int TW = 16, TH = 16, SW = 8, SH = 8;
    const uint32_t dstColor = PackRGBA(40, 80, 120, 200);
    const uint32_t srcColor = PackRGBA(210, 130, 60, 150);
    std::vector<uint32_t> dstInit(TW * TH, dstColor);
    std::vector<uint32_t> srcInit(SW * SH, srcColor);
    iTVPTexture2D* swSrc =
        swMgr->CreateTexture2D(srcInit.data(), SW * 4, SW, SH, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuSrc =
        gpuMgr->CreateTexture2D(srcInit.data(), SW * 4, SW, SH, TVPTextureFormat::RGBA);
    REQUIRE(swSrc != nullptr);
    REQUIRE(gpuSrc != nullptr);

    const tTVPRect clip(0, 0, TW, TH);
    const tTVPPointD dstTri[6] = {{8, 1}, {15, 8}, {1, 8}, {15, 8}, {1, 8}, {8, 15}};
    const tTVPPointD srcTri[6] = {{0, 0}, {SW, 0}, {0, SH}, {SW, 0}, {0, SH}, {SW, SH}};
    const tTVPPointD dstQuad[4] = {{8, 1}, {15, 8}, {1, 8}, {8, 15}};
    const tTVPPointD srcQuad[4] = {{0, 0}, {SW, 0}, {0, SH}, {SW, SH}};

    const char* names[] = {
        "Copy", "CopyOpaqueImage", "CopyColor",
        "AlphaBlend", "PsAlphaBlend", "AlphaBlend_d",
        "ConstAlphaBlend", "ConstAlphaBlend_HDA", "ConstAlphaBlend_d", "ConstAlphaBlend_a",
        "AddBlend", "AdditiveAlphaBlend", "AdditiveAlphaBlend_a",
        "AlphaBlend_a", "PerspectiveAlphaBlend_a",
    };
    const int testPoints[][2] = {{8, 8}, {7, 8}, {8, 7}, {9, 8}};
    for (const char* name : names)
    {
        iTVPRenderMethod* swMethod = swMgr->GetRenderMethod(name);
        iTVPRenderMethod* gpuMethod = gpuMgr->GetRenderMethod(name);
        INFO("method=" << name);
        REQUIRE(swMethod != nullptr);
        REQUIRE(gpuMethod != nullptr);
        const int swOpaId = swMethod->EnumParameterID("opacity");
        const int gpuOpaId = gpuMethod->EnumParameterID("opacity");
        const int opacities[] = {255, 128, 0};
        const int opaCount = (swOpaId >= 0 && gpuOpaId >= 0) ? 3 : 1;
        for (int oi = 0; oi < opaCount; ++oi)
        {
            const int opa = opaCount == 1 ? 255 : opacities[oi];
            if (opaCount > 1)
            {
                swMethod->SetParameterOpa(swOpaId, opa);
                gpuMethod->SetParameterOpa(gpuOpaId, opa);
            }
            INFO("opa=" << opa);
            for (int perspective = 0; perspective < 2; ++perspective)
            {
                INFO("perspective=" << perspective);
                std::vector<uint32_t> swDstBuf = dstInit;
                iTVPTexture2D* swDst =
                    swMgr->CreateTexture2D(swDstBuf.data(), TW * 4, TW, TH, TVPTextureFormat::RGBA);
                iTVPTexture2D* gpuDst =
                    gpuMgr->CreateTexture2D(dstInit.data(), TW * 4, TW, TH, TVPTextureFormat::RGBA);
                REQUIRE(swDst != nullptr);
                REQUIRE(gpuDst != nullptr);
                if (perspective)
                {
                    tRenderTexQuadArray::Element swElems[1] = {{swSrc, srcQuad}};
                    tRenderTexQuadArray::Element gpuElems[1] = {{gpuSrc, srcQuad}};
                    swMgr->OperatePerspective(swMethod, 1, swDst, swDst, clip, dstQuad,
                                              tRenderTexQuadArray(swElems, 1));
                    gpuMgr->OperatePerspective(gpuMethod, 1, gpuDst, gpuDst, clip, dstQuad,
                                               tRenderTexQuadArray(gpuElems, 1));
                }
                else
                {
                    tRenderTexQuadArray::Element swElems[1] = {{swSrc, srcTri}};
                    tRenderTexQuadArray::Element gpuElems[1] = {{gpuSrc, srcTri}};
                    swMgr->OperateTriangles(swMethod, 2, swDst, swDst, clip, dstTri,
                                            tRenderTexQuadArray(swElems, 1));
                    gpuMgr->OperateTriangles(gpuMethod, 2, gpuDst, gpuDst, clip, dstTri,
                                             tRenderTexQuadArray(gpuElems, 1));
                }
                REQUIRE_FALSE(gpuDst->IsCPUResident());
                for (const auto& pt : testPoints)
                {
                    const int x = pt[0], y = pt[1];
                    const uint32_t swPx =
                        static_cast<const uint32_t*>(swDst->GetScanLineForRead(y))[x];
                    const uint32_t gpuPx =
                        static_cast<const uint32_t*>(gpuDst->GetScanLineForRead(y))[x];
                    INFO("pixel=(" << x << "," << y << ") sw=0x" << std::hex << swPx
                                   << " gpu=0x" << gpuPx << std::dec);
                    for (int ch = 0; ch < 4; ++ch)
                    {
                        const int va = static_cast<int>((swPx >> (ch * 8)) & 0xffu);
                        const int vb = static_cast<int>((gpuPx >> (ch * 8)) & 0xffu);
                        CHECK(std::abs(va - vb) <= 3);
                    }
                }
                swDst->Release();
                gpuDst->Release();
            }
        }
    }

    // Non-axis-aligned Copy with a sub-rect clip must not touch pixels outside it.
    {
        iTVPRenderMethod* swCopy = swMgr->GetRenderMethod("Copy");
        iTVPRenderMethod* gpuCopy = gpuMgr->GetRenderMethod("Copy");
        REQUIRE(swCopy != nullptr);
        REQUIRE(gpuCopy != nullptr);
        const tTVPRect subClip(6, 6, 11, 11);
        const tTVPPointD bigDst[6] = {{-2, 0}, {18, 2}, {-1, 18}, {18, 2}, {-1, 18}, {19, 20}};
        const tTVPPointD bigSrc[6] = {{0, 0}, {SW, 0}, {0, SH}, {SW, 0}, {0, SH}, {SW, SH}};
        std::vector<uint32_t> swDstBuf = dstInit;
        iTVPTexture2D* swDst =
            swMgr->CreateTexture2D(swDstBuf.data(), TW * 4, TW, TH, TVPTextureFormat::RGBA);
        iTVPTexture2D* gpuDst =
            gpuMgr->CreateTexture2D(dstInit.data(), TW * 4, TW, TH, TVPTextureFormat::RGBA);
        tRenderTexQuadArray::Element swElems[1] = {{swSrc, bigSrc}};
        tRenderTexQuadArray::Element gpuElems[1] = {{gpuSrc, bigSrc}};
        swMgr->OperateTriangles(swCopy, 2, swDst, swDst, subClip, bigDst,
                                tRenderTexQuadArray(swElems, 1));
        gpuMgr->OperateTriangles(gpuCopy, 2, gpuDst, gpuDst, subClip, bigDst,
                                 tRenderTexQuadArray(gpuElems, 1));
        REQUIRE_FALSE(gpuDst->IsCPUResident());
        auto px = [](iTVPTexture2D* tex, int x, int y) {
            return static_cast<const uint32_t*>(tex->GetScanLineForRead(y))[x];
        };
        CHECK(px(gpuDst, 8, 8) == srcColor);
        CHECK(px(gpuDst, 2, 2) == dstColor);
        CHECK(px(gpuDst, 13, 13) == dstColor);
        CHECK(px(gpuDst, 5, 8) == dstColor);
        CHECK(px(gpuDst, 11, 8) == dstColor);
        CHECK(px(swDst, 8, 8) == srcColor);
        CHECK(px(swDst, 2, 2) == dstColor);
        CHECK(px(swDst, 13, 13) == dstColor);
        swDst->Release();
        gpuDst->Release();
    }

    gpuSrc->Release();
    swSrc->Release();
}

TEST_CASE("wgpu partial GPU draw syncs only its dirty rectangle", "[wgpu][readback][dirty]")
{
    HeadlessWgpuScope scope;
    auto* mgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(mgr != nullptr);
    constexpr int W = 16, H = 16;
    const uint32_t base = PackRGBA(10, 20, 30, 200);
    const uint32_t red = PackRGBA(250, 5, 15, 255);
    const uint32_t blue = PackRGBA(5, 15, 250, 255);
    std::vector<uint32_t> init(W * H, base);
    auto* tex = mgr->CreateTexture2D(init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    REQUIRE(tex != nullptr);
    FillRectOp(mgr, tex, 2, 3, 4, 5, red);
    REQUIRE(tex->GetScanLineForRead(0) != nullptr);
    uint32_t rw = 99, rh = 99;
    krkrwgpu3::wg::GetLastTargetReadExtentForTest(rw, rh);
    CHECK(rw == 4);
    CHECK(rh == 5);
    CHECK(tex->GetPoint(3, 4) == red);
    CHECK(tex->GetPoint(1, 1) == base);
    CHECK(tex->GetPoint(10, 10) == base);

    FillRectOp(mgr, tex, 0, 0, W, H, blue);
    REQUIRE(tex->GetScanLineForRead(0) != nullptr);
    krkrwgpu3::wg::GetLastTargetReadExtentForTest(rw, rh);
    CHECK(rw == 0);
    CHECK(rh == 0);
    CHECK(tex->GetPoint(8, 8) == blue);
    tex->Release();
}

namespace
{
struct TimerProbe
{
    int fires = 0;
    void OnTimer() { ++fires; }
};
} // namespace

TEST_CASE("TVPTimer reschedules after a long stall without unbounded catch-up", "[timer]")
{
    TimerProbe probe;
    TVPTimer timer;
    timer.SetInterval(10);
    timer.SetOnTimerHandler(&probe, &TimerProbe::OnTimer);
    timer.SetEnabled(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    TVPTimer::ProgressAllTimer();
    CHECK(probe.fires == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    TVPTimer::ProgressAllTimer();
    CHECK(probe.fires >= 1);
    CHECK(probe.fires <= 4);
    timer.SetEnabled(false);
}

TEST_CASE("wgpu universal transition supports RGBA rule textures on CPU and GPU",
          "[wgpu][layer][modes][univ]")
{
    HeadlessWgpuScope scope;
    iTVPRenderManager* swMgr = TVPGetSoftwareRenderManager();
    iTVPRenderManager* gpuMgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(swMgr != nullptr);
    REQUIRE(gpuMgr != nullptr);
    constexpr int W = 16, H = 8;
    std::vector<uint32_t> dstInit(W * H), src1Init(W * H), src2Init(W * H);
    std::vector<uint32_t> ruleInit(W * H);
    const uint8_t alphas[8] = {0, 1, 64, 128, 180, 192, 254, 255};
    for (int y = 0; y < H; ++y)
    {
        for (int x = 0; x < W; ++x)
        {
            const int i = y * W + x;
            dstInit[i] = PackRGBA((x * 17 + y * 29) & 255, (x * 31 + y * 13 + 70) & 255,
                                  (x * 7 + y * 43 + 140) & 255, alphas[(x + y) & 7]);
            src1Init[i] = PackRGBA((255 - x * 15 + y * 19) & 255, (x * 23 + 200 - y * 25) & 255,
                                   (x * 41 + y * 11 + 33) & 255, alphas[(x * 3 + y + 2) & 7]);
            src2Init[i] = PackRGBA((x * 11 + y * 37 + 90) & 255, (255 - x * 19 + y * 7) & 255,
                                   (x * 29 + y * 17 + 15) & 255, alphas[(x * 5 + y + 5) & 7]);
            const uint8_t g = static_cast<uint8_t>((x * 13 + y * 31 + 7) & 255);
            ruleInit[i] = PackRGBA(g, g, g, 255);
        }
    }
    const tTVPRect fullRect(0, 0, W, H);
    iTVPTexture2D* swSrc1 =
        swMgr->CreateTexture2D(src1Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* swSrc2 =
        swMgr->CreateTexture2D(src2Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* swRule =
        swMgr->CreateTexture2D(ruleInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuSrc1 =
        gpuMgr->CreateTexture2D(src1Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuSrc2 =
        gpuMgr->CreateTexture2D(src2Init.data(), W * 4, W, H, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuRule =
        gpuMgr->CreateTexture2D(ruleInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);

    const char* names[] = {"UnivTransBlend", "UnivTransBlend_a", "UnivTransBlend_d"};
    const int phases[] = {100, 200};
    const int vagues[] = {64, 512};
    for (const char* name : names)
    {
        iTVPRenderMethod* swMethod = swMgr->GetRenderMethod(name);
        iTVPRenderMethod* gpuMethod = gpuMgr->GetRenderMethod(name);
        REQUIRE(swMethod != nullptr);
        REQUIRE(gpuMethod != nullptr);
        const int swPhase = swMethod->EnumParameterID("phase");
        const int swVague = swMethod->EnumParameterID("vague");
        const int gpuPhase = gpuMethod->EnumParameterID("phase");
        const int gpuVague = gpuMethod->EnumParameterID("vague");
        for (int vague : vagues)
        {
            swMethod->SetParameterInt(swVague, vague);
            gpuMethod->SetParameterInt(gpuVague, vague);
            for (int phase : phases)
            {
                swMethod->SetParameterInt(swPhase, phase);
                gpuMethod->SetParameterInt(gpuPhase, phase);
                std::vector<uint32_t> swDstBuf = dstInit;
                iTVPTexture2D* swDst =
                    swMgr->CreateTexture2D(swDstBuf.data(), W * 4, W, H, TVPTextureFormat::RGBA);
                iTVPTexture2D* gpuDst =
                    gpuMgr->CreateTexture2D(dstInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);
                tRenderTexRectArray::Element swElems[3] = {
                    {swSrc1, fullRect}, {swSrc2, fullRect}, {swRule, fullRect}};
                tRenderTexRectArray::Element gpuElems[3] = {
                    {gpuSrc1, fullRect}, {gpuSrc2, fullRect}, {gpuRule, fullRect}};
                swMgr->OperateRect(swMethod, swDst, swDst, fullRect, tRenderTexRectArray(swElems, 3));
                gpuMgr->OperateRect(gpuMethod, gpuDst, gpuDst, fullRect, tRenderTexRectArray(gpuElems, 3));
                INFO("mode=" << name << " phase=" << phase << " vague=" << vague);
                REQUIRE_FALSE(gpuDst->IsCPUResident());
                int maxDiff = 0;
                for (int y = 0; y < H; ++y)
                {
                    const auto* swRow = static_cast<const uint32_t*>(swDst->GetScanLineForRead(y));
                    const auto* gpuRow = static_cast<const uint32_t*>(gpuDst->GetScanLineForRead(y));
                    for (int x = 0; x < W; ++x)
                    {
                        for (int ch = 0; ch < 4; ++ch)
                        {
                            const int va = static_cast<int>((swRow[x] >> (ch * 8)) & 0xffu);
                            const int vb = static_cast<int>((gpuRow[x] >> (ch * 8)) & 0xffu);
                            maxDiff = std::max(maxDiff, std::abs(va - vb));
                        }
                    }
                }
                CHECK(maxDiff <= 3);
                swDst->Release();
                gpuDst->Release();
            }
        }
    }
    gpuRule->Release();
    gpuSrc2->Release();
    gpuSrc1->Release();
    swRule->Release();
    swSrc2->Release();
    swSrc1->Release();
}

TEST_CASE("wgpu universal transition supports distinct source2 and rule rects",
          "[wgpu][layer][modes][univ]")
{
    HeadlessWgpuScope scope;
    iTVPRenderManager* swMgr = TVPGetSoftwareRenderManager();
    iTVPRenderManager* gpuMgr = TVPGetRenderManager(TJS_N("wgpu"));
    REQUIRE(swMgr != nullptr);
    REQUIRE(gpuMgr != nullptr);
    constexpr int W = 16, H = 8;
    constexpr int SW = 24, SH = 16;
    std::vector<uint32_t> dstInit(W * H);
    std::vector<uint32_t> src1Init(SW * SH), src2Init(SW * SH);
    std::vector<uint8_t> ruleInit(SW * SH);
    const uint8_t alphas[8] = {0, 1, 64, 128, 180, 192, 254, 255};
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            dstInit[y * W + x] = PackRGBA((x * 17 + y * 29) & 255, (x * 31 + y * 13 + 70) & 255,
                                          (x * 7 + y * 43 + 140) & 255, alphas[(x + y) & 7]);
    for (int y = 0; y < SH; ++y)
    {
        for (int x = 0; x < SW; ++x)
        {
            const int i = y * SW + x;
            src1Init[i] = PackRGBA((x * 13 + y * 17) & 255, (x * 29 + y * 7 + 30) & 255,
                                   (x * 11 + y * 37 + 90) & 255, alphas[(x * 3 + y + 1) & 7]);
            src2Init[i] = PackRGBA((255 - x * 17 + y * 11) & 255, (x * 19 + y * 23 + 50) & 255,
                                   (x * 31 + y * 5 + 20) & 255, alphas[(x * 5 + y + 3) & 7]);
            ruleInit[i] = static_cast<uint8_t>((x * 13 + y * 31 + 7) & 255);
        }
    }
    const tTVPRect dstRect(0, 0, W, H);
    const tTVPRect src1Rect(2, 1, 2 + W, 1 + H);
    const tTVPRect src2Rect(5, 4, 5 + W, 4 + H);
    const tTVPRect ruleRect(3, 2, 3 + W, 2 + H);
    iTVPTexture2D* swSrc1 = swMgr->CreateTexture2D(src1Init.data(), SW * 4, SW, SH, TVPTextureFormat::RGBA);
    iTVPTexture2D* swSrc2 = swMgr->CreateTexture2D(src2Init.data(), SW * 4, SW, SH, TVPTextureFormat::RGBA);
    iTVPTexture2D* swRule = swMgr->CreateTexture2D(ruleInit.data(), SW, SW, SH, TVPTextureFormat::Gray);
    iTVPTexture2D* gpuSrc1 = gpuMgr->CreateTexture2D(src1Init.data(), SW * 4, SW, SH, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuSrc2 = gpuMgr->CreateTexture2D(src2Init.data(), SW * 4, SW, SH, TVPTextureFormat::RGBA);
    iTVPTexture2D* gpuRule = gpuMgr->CreateTexture2D(ruleInit.data(), SW, SW, SH, TVPTextureFormat::Gray);
    const char* names[] = {"UnivTransBlend", "UnivTransBlend_a", "UnivTransBlend_d"};
    const int phases[] = {180, 220};
    const int vagues[] = {64, 512};
    for (const char* name : names)
    {
        iTVPRenderMethod* swMethod = swMgr->GetRenderMethod(name);
        iTVPRenderMethod* gpuMethod = gpuMgr->GetRenderMethod(name);
        REQUIRE(swMethod != nullptr);
        REQUIRE(gpuMethod != nullptr);
        const int swPhase = swMethod->EnumParameterID("phase");
        const int swVague = swMethod->EnumParameterID("vague");
        const int gpuPhase = gpuMethod->EnumParameterID("phase");
        const int gpuVague = gpuMethod->EnumParameterID("vague");
        for (int vague : vagues)
        {
            swMethod->SetParameterInt(swVague, vague);
            gpuMethod->SetParameterInt(gpuVague, vague);
            for (int phase : phases)
            {
                swMethod->SetParameterInt(swPhase, phase);
                gpuMethod->SetParameterInt(gpuPhase, phase);
                std::vector<uint32_t> swDstBuf = dstInit;
                iTVPTexture2D* swDst = swMgr->CreateTexture2D(swDstBuf.data(), W * 4, W, H, TVPTextureFormat::RGBA);
                iTVPTexture2D* gpuDst = gpuMgr->CreateTexture2D(dstInit.data(), W * 4, W, H, TVPTextureFormat::RGBA);
                tRenderTexRectArray::Element swElems[3] = {
                    {swSrc1, src1Rect}, {swSrc2, src2Rect}, {swRule, ruleRect}};
                tRenderTexRectArray::Element gpuElems[3] = {
                    {gpuSrc1, src1Rect}, {gpuSrc2, src2Rect}, {gpuRule, ruleRect}};
                swMgr->OperateRect(swMethod, swDst, swDst, dstRect, tRenderTexRectArray(swElems, 3));
                gpuMgr->OperateRect(gpuMethod, gpuDst, gpuDst, dstRect, tRenderTexRectArray(gpuElems, 3));
                INFO("mode=" << name << " phase=" << phase << " vague=" << vague);
                REQUIRE_FALSE(gpuDst->IsCPUResident());
                int maxDiff = 0;
                for (int y = 0; y < H; ++y)
                {
                    const auto* swRow = static_cast<const uint32_t*>(swDst->GetScanLineForRead(y));
                    const auto* gpuRow = static_cast<const uint32_t*>(gpuDst->GetScanLineForRead(y));
                    for (int x = 0; x < W; ++x)
                        for (int ch = 0; ch < 4; ++ch)
                        {
                            const int va = static_cast<int>((swRow[x] >> (ch * 8)) & 0xffu);
                            const int vb = static_cast<int>((gpuRow[x] >> (ch * 8)) & 0xffu);
                            maxDiff = std::max(maxDiff, std::abs(va - vb));
                        }
                }
                if (maxDiff > 3)
                    std::fprintf(stderr, "UNIV RECT DIFF mode=%s phase=%d vague=%d maxDiff=%d\n",
                                 name, phase, vague, maxDiff);
                CHECK(maxDiff <= 3);
                swDst->Release();
                gpuDst->Release();
            }
        }
    }
    gpuRule->Release(); gpuSrc2->Release(); gpuSrc1->Release();
    swRule->Release(); swSrc2->Release(); swSrc1->Release();
}

TEST_CASE("wgpu partial wave transition preserves untouched pixels", "[wgpu][transition]")
{
    HeadlessWgpuScope scope;
    auto* mgr = TVPGetRenderManager(TJS_N("wgpu"));
    TVPSetRenderManager(mgr);
    tTVPBaseTexture dst(16, 16), a(16, 16), b(16, 16);
    FillRectOp(mgr, dst.GetTexture(), 0, 0, 16, 16, 0xffabcdef);
    FillRectOp(mgr, a.GetTexture(), 0, 0, 16, 16, 0xff001122);
    FillRectOp(mgr, b.GetTexture(), 0, 0, 16, 16, 0xff334455);
    REQUIRE_FALSE(dst.GetTexture()->IsCPUResident());
    tTVPScanLineProviderForBaseBitmap d(&dst), x(&a), y(&b);
    struct Options : iTVPSimpleOptionProvider
    {
        tjs_error AddRef() override { return TJS_S_OK; }
        tjs_error Release() override { return TJS_S_OK; }
        tjs_error GetAsNumber(const tjs_char*, tjs_int64*) override { return TJS_E_FAIL; }
        tjs_error GetAsString(const tjs_char*, const tjs_char**) override { return TJS_E_FAIL; }
        tjs_error Reserved2() override { return TJS_E_FAIL; }
        tjs_error GetDispatchObject(iTJSDispatch2**) override { return TJS_E_FAIL; }
        tjs_error GetValue(const tjs_char* key, tTJSVariant* value) override
        {
            if (ttstr(key) != TJS_N("time"))
                return TJS_E_FAIL;
            *value = 1000;
            return TJS_S_OK;
        }
    } options;
    RegisterWaveTransHandlerProvider();
    auto* provider = TVPFindTransHandlerProvider(TJS_N("wave"));
    REQUIRE(provider != nullptr);
    const tjs_char* providerName = nullptr;
    REQUIRE(provider->GetName(&providerName) == TJS_S_OK);
    REQUIRE(providerName != nullptr);
    CHECK(ttstr(providerName) == TJS_N("wave"));
    iTVPBaseTransHandler* handler = nullptr;
    REQUIRE(provider->StartTransition(&options, nullptr, ltOpaque, 16, 16, 16, 16,
                                      nullptr, nullptr, &handler) == TJS_S_OK);
    auto* wave = static_cast<iTVPDivisibleTransHandler*>(handler);
    tTVPDivisibleData rect{};
    rect.Dest = &d;
    rect.Src1 = &x;
    rect.Src2 = &y;
    rect.Width = rect.Height = 4;
    wave->StartProcess(100);
    REQUIRE(wave->Process(&rect) == TJS_S_OK);
    wave->EndProcess();
    handler->Release();
    provider->Release();
    UnregisterWaveTransHandlerProvider();
    CHECK(dst.GetPoint(12, 12) == 0xffabcdef);
    CHECK(dst.GetPoint(1, 1) != 0xffabcdef);
}

TEST_CASE("wgpu scene probe survives alias compact", "[wgpu][probe]")
{
    HeadlessWgpuScope scope;
    auto* mgr = TVPGetRenderManager(TJS_N("wgpu"));
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    TVPSprite sp{};
    sp.width = sp.height = 64;
    krkrwgpu3::TVPCreateTexture(sp);
    auto* buf = mgr->CreateTexture2D(nullptr, 0, 64, 64, TVPTextureFormat::RGBA);
    FillRectOp(mgr, buf, 0, 0, 64, 64, PackRGBA(170, 80, 80, 0));
    krkrwgpu3::TVPSetUnderlayPresentHook([](int, int, float, float, float, float) {});
    REQUIRE(krkrwgpu3::TVPCopyTexture(&sp, buf->GetNativeHandle(), 64, 64, 0, 0, 64, 64));
    krkrwgpu3::TVPSceneProbeStats stats{};
    backend->ProbeSceneTexture(sp.texture.swTexture, stats);
    REQUIRE(stats.clearRatio == 1.0f);
    TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_MAX);
    backend->ProbeSceneTexture(sp.texture.swTexture, stats);
    CHECK(stats.clearRatio == 1.0f);
    // A partial update after compact invalidates the mirror and must exercise
    // the fallback window-texture readback path.
    std::vector<uint32_t> pixels(64 * 64, PackRGBA(170, 80, 80, 0));
    REQUIRE(krkrwgpu3::TVPUpdateTexture(&sp, reinterpret_cast<uint8_t*>(pixels.data()),
                                        64, 64, 256, 0, 0, 4, 4));
    backend->ProbeSceneTexture(sp.texture.swTexture, stats);
    CHECK(stats.clearRatio == 1.0f);
    krkrwgpu3::TVPSetUnderlayPresentHook(nullptr);
    krkrwgpu3::TVPDestroyTexture(&sp);
    buf->Release();
}

TEST_CASE("wgpu perspective trapezoid matches software at interior", "[wgpu][geometry][mesh]")
{
    HeadlessWgpuScope scope;
    auto* sw = TVPGetSoftwareRenderManager();
    auto* gpu = TVPGetRenderManager(TJS_N("wgpu"));
    constexpr int W = 64;
    std::vector<uint32_t> pattern(W * W);
    for (int y = 0; y < W; ++y)
        for (int x = 0; x < W; ++x)
            pattern[y * W + x] = PackRGBA(x * 4, y * 4, 0, 255);
    auto sample = [&](iTVPRenderManager* mgr) {
        auto* src = mgr->CreateTexture2D(pattern.data(), W * 4, W, W, TVPTextureFormat::RGBA);
        auto* dst = mgr->CreateTexture2D(nullptr, 0, W, W, TVPTextureFormat::RGBA);
        FillRectOp(mgr, dst, 0, 0, W, W, 0xff000000);
        auto* method = mgr->GetRenderMethod("PerspectiveAlphaBlend_a");
        method->SetParameterOpa(method->EnumParameterID("opacity"), 255);
        tTVPPointD from[4] = {{0, 0}, {63, 0}, {0, 63}, {63, 63}};
        tTVPPointD to[4] = {{24, 0}, {40, 0}, {0, 64}, {64, 64}};
        tRenderTexQuadArray::Element elems[1] = {{src, from}};
        mgr->OperatePerspective(method, 1, dst, nullptr, tTVPRect(0, 0, W, W), to,
                                tRenderTexQuadArray(elems, 1));
        const int green = (dst->GetPoint(32, 32) >> 8) & 255;
        src->Release();
        dst->Release();
        return green;
    };
    const int a = sample(sw);
    const int b = sample(gpu);
    CHECK(std::abs(a - b) <= 8);
}

TEST_CASE("wgpu axis-aligned perspective quad draws and matches software",
          "[wgpu][geometry][mesh]")
{
    HeadlessWgpuScope scope;
    auto* sw = TVPGetSoftwareRenderManager();
    auto* gpu = TVPGetRenderManager(TJS_N("wgpu"));
    constexpr int W = 16, H = 16;
    std::vector<uint32_t> pattern(W * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            pattern[y * W + x] = PackRGBA((x * 13 + 7) & 255, (y * 17 + 11) & 255,
                                          ((x + y) * 9) & 255, 255);
    auto sample = [&](iTVPRenderManager* mgr) {
        auto* src = mgr->CreateTexture2D(pattern.data(), W * 4, W, H, TVPTextureFormat::RGBA);
        auto* dst = mgr->CreateTexture2D(nullptr, 0, W, H, TVPTextureFormat::RGBA);
        FillRectOp(mgr, dst, 0, 0, W, H, PackRGBA(0, 0, 0, 255));
        auto* method = mgr->GetRenderMethod("PerspectiveAlphaBlend_a");
        method->SetParameterOpa(method->EnumParameterID("opacity"), 255);
        tTVPPointD from[4] = {{0, 0}, {W, 0}, {0, H}, {W, H}};
        tTVPPointD to[4] = {{2, 2}, {14, 2}, {2, 14}, {14, 14}};
        tRenderTexQuadArray::Element elems[1] = {{src, from}};
        mgr->OperatePerspective(method, 1, dst, nullptr, tTVPRect(0, 0, W, H), to,
                                tRenderTexQuadArray(elems, 1));
        const bool cpuResident = dst->IsCPUResident();
        const uint32_t center = dst->GetPoint(8, 8);
        const uint32_t corner = dst->GetPoint(1, 1);
        src->Release();
        dst->Release();
        return std::pair<uint32_t, std::pair<bool, uint32_t>>{center, {cpuResident, corner}};
    };
    auto swRes = sample(sw);
    auto gpuRes = sample(gpu);
    CHECK_FALSE(gpuRes.second.first);
    CHECK(gpuRes.first != PackRGBA(0, 0, 0, 255));
    CHECK(gpuRes.second.second == PackRGBA(0, 0, 0, 255));
    for (int ch = 0; ch < 4; ++ch)
    {
        const int a = (swRes.first >> (ch * 8)) & 255;
        const int b = (gpuRes.first >> (ch * 8)) & 255;
        CHECK(std::abs(a - b) <= 3);
    }
}

TEST_CASE("wgpu backend CPU-uploaded mask aligns with GPU target", "[wgpu][probe][mesh]")
{
    HeadlessWgpuScope scope;
    auto* backend = krkrwgpu3::TVPGetRenderBackend();
    REQUIRE(backend != nullptr);
    void* target = backend->CreateTarget(4, 4);
    void* source = backend->CreateTexture(1, 1);
    void* mask = backend->CreateTarget(4, 4);
    REQUIRE(target != nullptr);
    REQUIRE(source != nullptr);
    REQUIRE(mask != nullptr);
    const uint32_t white = PackRGBA(255, 255, 255, 255);
    backend->UpdateTexture(source, reinterpret_cast<const uint8_t*>(&white), 1, 1, 4);
    std::vector<uint32_t> maskPixels(16, PackRGBA(255, 255, 255, 0));
    for (int x = 0; x < 4; ++x)
    {
        maskPixels[0 * 4 + x] = PackRGBA(255, 255, 255, 255);
        maskPixels[1 * 4 + x] = PackRGBA(255, 255, 255, 255);
    }
    backend->UpdateTargetTexture(mask, reinterpret_cast<const uint8_t*>(maskPixels.data()), 4, 4,
                                 16);
    const float verts[16] = {-1, 1, 0, 0, 1, 1, 1, 0, -1, -1, 0, 1, 1, -1, 1, 1};
    const uint16_t indices[6] = {0, 1, 2, 1, 3, 2};
    auto run = [&](bool inverted) {
        backend->SetTarget(target);
        backend->ClearTarget(true);
        backend->SetBlendMode(0);
        backend->SetMask(mask);
        backend->SetMaskInverted(inverted);
        backend->DrawMesh(verts, 4, indices, 6, source, 1.0f, nullptr);
        int pitch = 0;
        uint8_t* out = backend->LockTarget(target, pitch);
        REQUIRE(out != nullptr);
        auto alpha = [&](int x, int y) {
            return (reinterpret_cast<const uint32_t*>(out + y * pitch)[x] >> 24) & 255;
        };
        const int top = alpha(0, 0);
        const int bottom = alpha(0, 3);
        backend->UnlockTarget(target);
        return std::pair<int, int>{top, bottom};
    };
    auto normal = run(false);
    CHECK(normal.first == 255);
    CHECK(normal.second == 0);
    auto inverted = run(true);
    CHECK(inverted.first == 0);
    CHECK(inverted.second == 255);
    backend->SetMask(nullptr);
    backend->SetTarget(nullptr);
    backend->DestroyTarget(mask);
    backend->DestroyTarget(target);
    backend->DestroyTexture(source);
}
