#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "RenderManager.h"
#include "TVPCompositor.h"
#include "TVPEvent.h"
#include "TVPSettings.h"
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

TEST_CASE("wgpu 2D layer manager matches C++ software manager across all 45 modes",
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
