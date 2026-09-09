// krkrlive2d.cpp
// Phase 0 兼容层：注册 krkrlive2d.dll 的 Live2DModel / Live2DDevice / Live2DMatrix
// 类（no-op），使依赖 Live2D 的游戏脚本（如 yanyun6krkr 动态CG）能成功实例化、
// 查询与走完流程而不抛异常；真实 Cubism 渲染在后续 Phase 接入。
// 方法面与 AetherKiri krkrlive2d_stub.cpp 一致（对齐 PC 版 DLL 的 ncbind RTTI 表）。
#include "ncbind/ncbind.hpp"
#include "tjsCommHead.h"
#include "TVPDebug.h"   // TVPAddLog / TVPConsoleLog
#include "TVPSystem.h"  // TVPAddLog
#include "TVPScript.h"  // TVPExecuteExpression
#include "TVPStorage.h" // TVPCreateStream
#include "TVPCompositor.h" // krkrsdl3::iTVPRenderBackend / TVPGetRenderBackend
#include "PlatformView.h"  // TVPSprite（窗口贴图，Phase 5 合成目标）
#include "live2d/l2d_container.h"
#include "live2d/live2d_core.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>
#include <zlib.h>

#ifdef __ANDROID__
#include <android/log.h>
#define LIVE2D_LOG(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "krkrsdl3-live2d", fmt, ##__VA_ARGS__)
#else
#define LIVE2D_LOG(fmt, ...) TVPConsoleLog(fmt, ##__VA_ARGS__)
#endif

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_N("krkrlive2d.dll")

static int NextLive2DModelId()
{
    static int nextId = 0;
    return ++nextId;
}

static std::string ToLowerAscii(std::string s)
{
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + ('a' - 'A'));
    return s;
}

// ---- Phase 3 调试渲染：把当前模型 drawable 渲染到离屏 target 并存 PNG ----
// （先绕开 KAG 图层集成验证渲染管线；Phase 5 再对接图层显示）
namespace
{
// ---- ETC2 RGB（GL_COMPRESSED_RGB8_ETC2, 0x8e8c）软件解码 ----
static inline int ETC2Extend4(int v) { return (v << 4) | v; }
static inline int ETC2Extend5(int v) { return (v << 3) | (v >> 2); }
static inline int ETC2Extend6(int v) { return (v << 2) | (v >> 4); }
static inline int ETC2Extend7(int v) { return (v << 1) | (v >> 6); }
static inline int ETC2Clamp(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }
static const int ETC2StssTables[8][4] = {
    {-8, -2, 2, 8},   {-17, -5, 5, 17}, {-29, -9, 9, 29},  {-42, -13, 13, 42},
    {-60, -24, 24, 60}, {-80, -34, 34, 80}, {-106, -47, 47, 106}, {-183, -81, 81, 183}};
static const int ETC2DistanceTable[8] = {3, 6, 11, 16, 23, 32, 41, 64};

static void ETC2DecodeBlock(const uint8_t* blk, uint8_t* px)
{
    const uint64_t v = ((uint64_t)blk[0] << 56) | ((uint64_t)blk[1] << 48) |
                       ((uint64_t)blk[2] << 40) | ((uint64_t)blk[3] << 32) |
                       ((uint64_t)blk[4] << 24) | ((uint64_t)blk[5] << 16) |
                       ((uint64_t)blk[6] << 8) | (uint64_t)blk[7];
    const auto pixIndex = [&](int pix) {
        return (int)((((v >> (16 + pix)) & 1) << 1) | ((v >> pix) & 1));
    };
    const int diff = (int)((v >> 63) & 1);
    if (!diff)
    {
        // individual 模式：两个 4bit 基色 + 2 张表 + flip
        const int R = ETC2Extend4((int)((v >> 60) & 15));
        const int G = ETC2Extend4((int)((v >> 52) & 15));
        const int B = ETC2Extend4((int)((v >> 44) & 15));
        const int R2 = ETC2Extend4((int)((v >> 56) & 15));
        const int G2 = ETC2Extend4((int)((v >> 48) & 15));
        const int B2 = ETC2Extend4((int)((v >> 40) & 15));
        const int t1 = (int)((v >> 37) & 7);
        const int t2 = (int)((v >> 34) & 7);
        const int flip = (int)((v >> 32) & 1);
        const int* m1 = ETC2StssTables[t1];
        const int* m2 = ETC2StssTables[t2];
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
            {
                const int pix = y * 4 + x;
                const int idx = pixIndex(pix);
                const int sub = flip ? (y > 1) : (x > 1);
                const int* m = sub ? m2 : m1;
                const int r = sub ? R2 : R, g = sub ? G2 : G, b = sub ? B2 : B;
                uint8_t* o = px + pix * 4;
                o[0] = (uint8_t)ETC2Clamp(r + m[idx]);
                o[1] = (uint8_t)ETC2Clamp(g + m[idx]);
                o[2] = (uint8_t)ETC2Clamp(b + m[idx]);
                o[3] = 255;
            }
        return;
    }
    const int R5 = (int)((v >> 58) & 31);
    int Rd = (int)((v >> 55) & 7);
    if (Rd > 3) Rd -= 8;
    const int G5 = (int)((v >> 50) & 31);
    int Gd = (int)((v >> 47) & 7);
    if (Gd > 3) Gd -= 8;
    const int B5 = (int)((v >> 42) & 31);
    int Bd = (int)((v >> 39) & 7);
    if (Bd > 3) Bd -= 8;
    const int R1 = R5 + Rd, G1 = G5 + Gd, B1 = B5 + Bd;
    const bool okR = (R1 >= 0 && R1 <= 31);
    const bool okG = (G1 >= 0 && G1 <= 31);
    const bool okB = (B1 >= 0 && B1 <= 31);
    if (okR && okG && okB)
    {
        // differential 模式：5bit 基色 + 3bit 差分
        const int R = ETC2Extend5(R5), G = ETC2Extend5(G5), B = ETC2Extend5(B5);
        const int R2 = ETC2Extend5(R1), G2 = ETC2Extend5(G1), B2 = ETC2Extend5(B1);
        const int t1 = (int)((v >> 36) & 7);
        const int t2 = (int)((v >> 33) & 7);
        const int flip = (int)((v >> 32) & 1);
        const int* m1 = ETC2StssTables[t1];
        const int* m2 = ETC2StssTables[t2];
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
            {
                const int pix = y * 4 + x;
                const int idx = pixIndex(pix);
                const int sub = flip ? (y > 1) : (x > 1);
                const int* m = sub ? m2 : m1;
                const int r = sub ? R2 : R, g = sub ? G2 : G, b = sub ? B2 : B;
                uint8_t* o = px + pix * 4;
                o[0] = (uint8_t)ETC2Clamp(r + m[idx]);
                o[1] = (uint8_t)ETC2Clamp(g + m[idx]);
                o[2] = (uint8_t)ETC2Clamp(b + m[idx]);
                o[3] = 255;
            }
        return;
    }
    if (!okR)
    {
        // T 模式
        const int R = ETC2Extend4(((int)((v >> 60) & 3) << 2) | (int)((v >> 56) & 3));
        const int G = ETC2Extend4((int)((v >> 52) & 15));
        const int B = ETC2Extend4((int)((v >> 48) & 15));
        const int R2 = ETC2Extend4((int)((v >> 44) & 15));
        const int G2 = ETC2Extend4((int)((v >> 40) & 15));
        const int B2 = ETC2Extend4((int)((v >> 36) & 15));
        const int d = ETC2DistanceTable[(int)(((v >> 34) & 3) << 1 | ((v >> 32) & 1))];
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
            {
                const int pix = y * 4 + x;
                const int idx = pixIndex(pix);
                uint8_t* o = px + pix * 4;
                if (idx == 0)
                {
                    o[0] = (uint8_t)R; o[1] = (uint8_t)G; o[2] = (uint8_t)B;
                }
                else
                {
                    o[0] = (uint8_t)ETC2Clamp(R2 + (idx == 1 ? d : (idx == 2 ? 0 : -d)));
                    o[1] = (uint8_t)ETC2Clamp(G2 + (idx == 1 ? d : (idx == 2 ? 0 : -d)));
                    o[2] = (uint8_t)ETC2Clamp(B2 + (idx == 1 ? d : (idx == 2 ? 0 : -d)));
                }
                o[3] = 255;
            }
        return;
    }
    if (!okG)
    {
        // H 模式
        const int R = ETC2Extend4((int)((v >> 59) & 15));
        const int G = ETC2Extend4(((int)((v >> 55) & 7) << 1) | (int)((v >> 53) & 1));
        const int B = ETC2Extend4(((int)((v >> 52) & 1) << 3) | (int)((v >> 46) & 7));
        const int R2 = ETC2Extend4((int)((v >> 42) & 15));
        const int G2 = ETC2Extend4((int)((v >> 38) & 15));
        const int B2 = ETC2Extend4((int)((v >> 34) & 15));
        const int c1 = (R << 16) | (G << 8) | B;
        const int c2 = (R2 << 16) | (G2 << 8) | B2;
        const int d = ETC2DistanceTable[(int)(((v >> 33) & 1) << 2 | ((v >> 32) & 1) << 1 |
                                             ((c1 >= c2) ? 1 : 0))];
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
            {
                const int pix = y * 4 + x;
                const int idx = pixIndex(pix);
                const int baseR = (idx < 2) ? R : R2;
                const int baseG = (idx < 2) ? G : G2;
                const int baseB = (idx < 2) ? B : B2;
                const int s = ((idx & 1) == 0) ? d : -d;
                uint8_t* o = px + pix * 4;
                o[0] = (uint8_t)ETC2Clamp(baseR + s);
                o[1] = (uint8_t)ETC2Clamp(baseG + s);
                o[2] = (uint8_t)ETC2Clamp(baseB + s);
                o[3] = 255;
            }
        return;
    }
    // planar 模式（6-7-6 三基色，双线性插值）
    const int R = ETC2Extend6((int)((v >> 57) & 63));
    const int G = ETC2Extend7(((int)((v >> 56) & 1) << 6) | (int)((v >> 49) & 63));
    const int B = ETC2Extend6(((int)((v >> 48) & 1) << 6) | (int)((v >> 43) & 3) << 4 |
                              (int)((v >> 37) & 7));
    const int Rh = ETC2Extend6((int)((v >> 31) & 63));
    const int Gh = ETC2Extend7((int)((v >> 24) & 127));
    const int Bh = ETC2Extend6((int)((v >> 18) & 63));
    const int Rv = ETC2Extend6((int)((v >> 12) & 63));
    const int Gv = ETC2Extend7((int)((v >> 5) & 127));
    const int Bv = ETC2Extend6((int)(v & 63));
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
        {
            uint8_t* o = px + (y * 4 + x) * 4;
            o[0] = (uint8_t)ETC2Clamp((x * (Rh - R) + y * (Rv - R) + 4 * R + 2) >> 2);
            o[1] = (uint8_t)ETC2Clamp((x * (Gh - G) + y * (Gv - G) + 4 * G + 2) >> 2);
            o[2] = (uint8_t)ETC2Clamp((x * (Bh - B) + y * (Bv - B) + 4 * B + 2) >> 2);
            o[3] = 255;
        }
}

void PngChunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t size)
{
    const uint32_t len = (uint32_t)size;
    out.push_back((uint8_t)(len >> 24));
    out.push_back((uint8_t)(len >> 16));
    out.push_back((uint8_t)(len >> 8));
    out.push_back((uint8_t)len);
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data, data + size);
    const uint32_t crc = crc32(0, (const Bytef*)type, 4);
    const uint32_t crc2 = crc32(crc, (const Bytef*)data, (uInt)size);
    out.push_back((uint8_t)(crc2 >> 24));
    out.push_back((uint8_t)(crc2 >> 16));
    out.push_back((uint8_t)(crc2 >> 8));
    out.push_back((uint8_t)crc2);
}

void SaveRGBA_Png(const char* path, int pitch, int width, int height, const uint8_t* rgba)
{
    // 组装 RGBA scanlines（每行前置 filter=0）
    std::vector<uint8_t> raw((size_t)width * height * 4 + height);
    size_t o = 0;
    for (int y = 0; y < height; ++y)
    {
        raw[o++] = 0;
        std::memcpy(&raw[o], rgba + (size_t)y * pitch, (size_t)width * 4);
        o += (size_t)width * 4;
    }
    uLongf compLen = compressBound((uLong)raw.size());
    std::vector<uint8_t> comp(compLen);
    if (compress2(comp.data(), &compLen, raw.data(), (uLong)raw.size(), Z_BEST_SPEED) != Z_OK)
        return;
    comp.resize(compLen);

    std::vector<uint8_t> png;
    static const uint8_t sig[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    png.insert(png.end(), sig, sig + 8);
    uint8_t ihdr[13];
    ihdr[0] = (uint8_t)(width >> 24);
    ihdr[1] = (uint8_t)(width >> 16);
    ihdr[2] = (uint8_t)(width >> 8);
    ihdr[3] = (uint8_t)width;
    ihdr[4] = (uint8_t)(height >> 24);
    ihdr[5] = (uint8_t)(height >> 16);
    ihdr[6] = (uint8_t)(height >> 8);
    ihdr[7] = (uint8_t)height;
    ihdr[8] = 8;  // bit depth
    ihdr[9] = 6;  // RGBA
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    PngChunk(png, "IHDR", ihdr, 13);
    PngChunk(png, "IDAT", comp.data(), comp.size());
    PngChunk(png, "IEND", nullptr, 0);
    FILE* f = std::fopen(path, "wb");
    if (f)
    {
        std::fwrite(png.data(), 1, png.size(), f);
        std::fclose(f);
    }
}
} // namespace

static bool LoadStorageBytes(const ttstr& storage, std::vector<unsigned char>& out)
{
    out.clear();
    try
    {
        tTJSBinaryStream* stream = TVPCreateStream(storage, TJS_BS_READ);
        if (!stream)
            return false;
        const tjs_uint64 size = stream->GetSize();
        if (size > static_cast<tjs_uint64>(std::numeric_limits<int>::max()))
        {
            delete stream;
            return false;
        }
        out.resize(static_cast<size_t>(size));
        if (size > 0)
            stream->ReadBuffer(out.data(), static_cast<tjs_uint>(size));
        delete stream;
        return true;
    }
    catch (...)
    {
        return false;
    }
}

static void SetIntResult(tTJSVariant* result, tjs_int value = 0)
{
    if (result)
        *result = value;
}
static void SetBoolResult(tTJSVariant* result, bool value = false)
{
    if (result)
        *result = static_cast<tjs_int>(value ? 1 : 0);
}
static void SetStringResult(tTJSVariant* result, const tjs_char* value = TJS_N(""))
{
    if (result)
        *result = value;
}
static void SetArrayResult(tTJSVariant* result)
{
    if (!result)
        return;
    iTJSDispatch2* array = TJSCreateArrayObject();
    *result = tTJSVariant(array, array);
    array->Release();
}

static tjs_error CreateLive2DObject(tTJSVariant* result, const tjs_char* expr)
{
    if (!result)
        return TJS_S_OK;
    try
    {
        TVPExecuteExpression(expr, result);
    }
    catch (...)
    {
        result->Clear();
    }
    return TJS_S_OK;
}

class Live2DMatrix
{
public:
    Live2DMatrix() = default;
    static tjs_error setMatrixCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DMatrix*)
    {
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
};

// Phase 5：每帧把当前 Live2D 合成进窗口画面（定义见文件后部）
namespace krkrsdl3
{
bool Live2DCompositeToScreen();
}

class Live2DDevice
{
public:
    Live2DDevice() = default;
    void beginScene() {}
    void endScene() {}
    void onBeginScene() {}
    void onEndScene() {}

    static tjs_error renderCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DDevice*)
    {
        // Phase 5：每帧把当前 Live2D 合成进窗口画面（游戏调用 device.render 的时机）
        krkrsdl3::Live2DCompositeToScreen();
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
};

// 最近成功加载的模型（Phase 5 每帧显示用；类后定义，此处前置声明供析构清空）
struct Live2DModel;
Live2DModel* g_activeLive2D = nullptr;
// 最近一次合成的完整帧（RGBA，1920×1080 canvas 尺寸）——不依赖模型对象存活，
// 模型被 GC 回收后仍可把缓存帧推上屏（PC 行为：图层显示的是渲染出的图像）
std::vector<uint8_t> g_lastFrame;
int g_lastFrameW = 0, g_lastFrameH = 0;
// Phase 5：全局合成目标/缓存贴图/被替换的 sprite 句柄
static void* g_screenTarget = nullptr;
static int g_screenTargetW = 0, g_screenTargetH = 0;
static void* g_cachedTex = nullptr; // g_lastFrame 的 GPU 纹理（缓存帧路径用）
static TVPSprite* g_hookedSprite = nullptr;         // 被我们交换过贴图句柄的 sprite
static void* g_originalSpriteTexture = nullptr;     // 交换前 sprite 的原始贴图句柄
static int g_originalSpriteW = 0, g_originalSpriteH = 0; // 交换前 sprite 尺寸（恢复用）

class Live2DModel
{
public:
    Live2DModel() : modelId_(NextLive2DModelId()) {}

    static tjs_error okCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel*)
    {
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
    static tjs_error zeroCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel*)
    {
        SetIntResult(result, 0);
        return TJS_S_OK;
    }
    static tjs_error falseCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel*)
    {
        SetBoolResult(result, false);
        return TJS_S_OK;
    }
    static tjs_error emptyStringCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel*)
    {
        SetStringResult(result);
        return TJS_S_OK;
    }
    static tjs_error emptyArrayCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel*)
    {
        SetArrayResult(result);
        return TJS_S_OK;
    }
#if defined(__aarch64__)
    // Phase 3：把模型 drawable 渲染到离屏 target 并存 PNG（验证渲染管线）
    static void DebugRenderPng(Live2DModel* self)
    {
        if (!self)
            return;
        self->core_.Update(); // 先按当前参数重算（opacity/顶点）；缺失则不画
        krkrsdl3::iTVPRenderBackend* rb = krkrsdl3::TVPGetRenderBackend();
        if (!rb)
            return;
        const int w = (int)self->core_.GetCanvasWidth();
        const int h = (int)self->core_.GetCanvasHeight();
        if (w <= 0 || h <= 0 || self->core_.GetDrawableCount() <= 0)
            return;

        auto CountPixels = [](const uint8_t* px, int pw, int ph, size_t& opaque, size_t& lit,
                              int& maxA) {
            opaque = 0;
            lit = 0;
            maxA = 0;
            for (size_t i = 0; i < (size_t)pw * ph; ++i)
            {
                const uint8_t* c = px + i * 4;
                if (c[3] > (uint8_t)maxA)
                    maxA = c[3];
                if (c[3] > 0)
                {
                    ++opaque;
                    if (c[0] | c[1] | c[2])
                        ++lit;
                }
            }
        };

        // 1) 纹理：ETC2 KTX 软件解码 → RGBA（GL 上下文不支持压缩上传，见 err=0x501）
        std::vector<void*> textures;
        for (const auto& ktx : self->ktxTextures_)
        {
            krkrsdl3::Live2DContainer::KTXInfo ki;
            void* t = nullptr;
            if (krkrsdl3::Live2DContainer::ParseKTX1(ktx.data(), ktx.size(), ki))
            {
                const int tw = (int)ki.pixelWidth, th = (int)ki.pixelHeight;
                std::vector<uint8_t> rgba((size_t)tw * th * 4, 0);
                const uint8_t* body = ktx.data() + ki.texBodyOffset;
                const uint8_t* p = body;
                for (int by = 0; by < th / 4; ++by)
                    for (int bx = 0; bx < tw / 4; ++bx)
                    {
                        ETC2DecodeBlock(p, rgba.data() + ((size_t)by * 4 * tw + bx * 4) * 4);
                        p += 8;
                    }
                t = rb->CreateTexture(tw, th);
                if (t)
                    rb->UpdateTexture(t, rgba.data(), tw, th, tw * 4);
            }
            textures.push_back(t);
        }

        // 2) 离屏目标
        void* target = rb->CreateTarget(w, h);
        if (!target)
        {
            for (auto t : textures)
                if (t)
                    rb->DestroyTexture(t);
            return;
        }
        rb->SetTarget(target);

        // 3) 包围盒居中 + 等比放大（Cubism 顶点为归一化小坐标，实测 ev_cg041_01 跨度仅
        //    0.8x0.6，直接当像素会小于 1px 导致无光栅化）
        float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
        const int dc = self->core_.GetDrawableCount();
        for (int d = 0; d < dc; ++d)
        {
            const float* v = self->core_.GetDrawableVertexPositions(d);
            const int vc = self->core_.GetDrawableVertexCount(d);
            for (int i = 0; i < vc; ++i)
            {
                const float x = v[i * 2], y = v[i * 2 + 1];
                minx = std::min(minx, x);
                miny = std::min(miny, y);
                maxx = std::max(maxx, x);
                maxy = std::max(maxy, y);
            }
        }
        const float cx = (minx + maxx) * 0.5f;
        const float cy = (miny + maxy) * 0.5f;
        const float spanx = maxx - minx;
        const float spany = maxy - miny;
        const float scale =
            (spanx > 1e-6f && spany > 1e-6f) ? std::min(w / spanx, h / spany) : 1.0f;
        LIVE2D_LOG("  bbox raw: x=[%.3f,%.3f] y=[%.3f,%.3f] span=%.3fx%.3f scale=%.1f pxSpan=%.0fx%.0f",
                   minx, maxx, miny, maxy, spanx, spany, scale, spanx * scale, spany * scale);

        // 3a) 全屏探针：白色 2x2 纹理整幅四边形（NDC[-1,1]），验证离屏 DrawMesh 管线本身
        {
            uint8_t white[16];
            std::memset(white, 255, sizeof(white));
            void* probeTex = rb->CreateTexture(2, 2);
            if (probeTex)
            {
                rb->UpdateTexture(probeTex, white, 2, 2, 8);
                const float probeVerts[16] = {-1, -1, 0, 0, 1, -1, 1, 0,
                                              1,  1,  1, 1, -1, 1,  0, 1};
                const uint16_t probeIdx[6] = {0, 1, 2, 2, 3, 0};
                rb->SetBlendMode(0);
                rb->DrawMesh(probeVerts, 4, probeIdx, 6, probeTex, 1.0f);
                rb->DestroyTexture(probeTex);
            }
            int pitch = 0;
            if (uint8_t* px = rb->LockTarget(target, pitch))
            {
                size_t opaque = 0, lit = 0;
                int maxA = 0;
                CountPixels(px, w, h, opaque, lit, maxA);
                LIVE2D_LOG("  probe: opaque=%zu lit=%zu maxAlpha=%d", opaque, lit, maxA);
                rb->UnlockTarget(target);
            }
        }
        rb->ClearTarget(true);

        // 4) 按 renderOrder 排序绘制
        std::vector<int> order(dc);
        for (int i = 0; i < dc; ++i)
            order[i] = i;
        const int* ro = self->core_.GetDrawableRenderOrders();
        std::stable_sort(order.begin(), order.end(),
                         [&](int a, int b) { return ro[a] < ro[b]; });
        std::vector<float> inter;
        size_t drew = 0;
        for (int d : order)
        {
            const float op = self->core_.GetDrawableOpacity(d);
            const int vc = self->core_.GetDrawableVertexCount(d);
            const int ic = self->core_.GetDrawableIndexCount(d);
            if (op <= 0.001f || vc < 3 || ic < 3)
                continue;
            const int ti = self->core_.GetDrawableTextureIndex(d);
            if (ti < 0 || ti >= (int)textures.size() || !textures[ti])
                continue;
            ++drew;
            const float* v = self->core_.GetDrawableVertexPositions(d);
            const float* uv = self->core_.GetDrawableVertexUvs(d);
            inter.clear();
            for (int i = 0; i < vc; ++i)
            {
                // 模型空间(y 向上)→ 画布像素(y 向下)：中心缩放后翻转 y，再映射 NDC
                const float px = (v[i * 2] - cx) * scale + w * 0.5f;
                const float py = (cy - v[i * 2 + 1]) * scale + h * 0.5f;
                inter.push_back(px / w * 2.f - 1.f);
                inter.push_back(1.f - py / h * 2.f);
                inter.push_back(uv[i * 2]);
                inter.push_back(uv[i * 2 + 1]);
            }
            // Core blend: 0=Normal 1=Add 2=Mul 3=Screen
            // DrawMesh 路径混合码（GL 后端约定）：0/3=alpha，1/4=乘性，21=uniform color
            const int bm = self->core_.GetDrawableBlendMode(d);
            const int gm = (bm == 2) ? 1   // Mul → 乘性
                                     : 0;  // Normal/Add/Screen 先用 alpha（Add/Screen 后续细化）
            rb->SetBlendMode(gm);
            float mod[4] = {1, 1, 1, 1};
            if (const float* mc = self->core_.GetDrawableMultiplyColors(d))
            {
                memcpy(mod, mc, sizeof(mod));
            }
            rb->DrawMesh(inter.data(), vc,
                         (const uint16_t*)self->core_.GetDrawableIndices(d), ic,
                         textures[ti], op, mod);
        }

        // 5) 回读 → PNG
        int pitch = 0;
        if (uint8_t* px = rb->LockTarget(target, pitch))
        {
            size_t opaque = 0, lit = 0;
            int maxA = 0;
            CountPixels(px, w, h, opaque, lit, maxA);
            LIVE2D_LOG("  pixels: opaque=%zu lit=%zu maxAlpha=%d drew=%zu/%d", opaque, lit,
                       maxA, drew, dc);
            SaveRGBA_Png("/storage/emulated/0/galgame/yanyun6krkr/savedata/live2d_dbg.png",
                         pitch, w, h, px);
            // 缓存合成帧（模型被 GC 后仍可推上屏）
            g_lastFrame.assign(px, px + (size_t)pitch * h);
            g_lastFrameW = w;
            g_lastFrameH = h;
            rb->UnlockTarget(target);
            LIVE2D_LOG("Live2DModel.debugRender id=%d saved %dx%d image", self->modelId_, w, h);
        }
        for (auto t : textures)
            if (t)
                rb->DestroyTexture(t);
        rb->DestroyTarget(target);
    }
    static tjs_error paramCountCb(tTJSVariant* r, tjs_int, tTJSVariant**, Live2DModel* s)
    {
        SetIntResult(r, s ? s->core_.GetParameterCount() : 0);
        return TJS_S_OK;
    }
    // ---- fix8：motion 分组真实查询 + 播放状态（让游戏初始化分支拿到真实值） ----
    static int MotionGroupIndex(Live2DModel* s, const std::string& name)
    {
        if (!s)
            return -1;
        for (size_t i = 0; i < s->motions_.size(); ++i)
            if (s->motions_[i].first == name)
                return (int)i;
        return -1;
    }
    static std::string MotionBaseName(const std::string& ref)
    {
        std::string n = ref;
        const size_t slash = n.find_last_of("/\\");
        if (slash != std::string::npos)
            n = n.substr(slash + 1);
        static const char kExt[] = ".motion3.json";
        const size_t el = sizeof(kExt) - 1;
        if (n.size() >= el && n.compare(n.size() - el, el, kExt) == 0)
            n.resize(n.size() - el);
        return n;
    }
    static void SetStringVariant(tTJSVariant* r, const std::string& s)
    {
        if (!r)
            return;
        ttstr t(s);
        *r = t;
    }
    static tjs_error motionGroupCountCb(tTJSVariant* r, tjs_int, tTJSVariant**, Live2DModel* s)
    {
        SetIntResult(r, s ? (tjs_int)s->motions_.size() : 0);
        return TJS_S_OK;
    }
    static tjs_error motionGroupNameCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (!s)
        {
            SetStringVariant(r, "");
            return TJS_S_OK;
        }
        const tjs_int idx = (n > 0 && p && p[0]) ? (tjs_int)p[0]->AsInteger() : 0;
        if (idx >= 0 && idx < (tjs_int)s->motions_.size())
            SetStringVariant(r, s->motions_[idx].first);
        else
            SetStringVariant(r, "");
        return TJS_S_OK;
    }
    static tjs_error motionCountCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (!s)
        {
            SetIntResult(r, 0);
            return TJS_S_OK;
        }
        const std::string group = (n > 0 && p && p[0])
                                      ? ttstr(p[0]->AsStringNoAddRef()).AsStdString()
                                      : "";
        const int gi = MotionGroupIndex(s, group);
        SetIntResult(r, gi >= 0 ? (tjs_int)s->motions_[gi].second.size() : 0);
        return TJS_S_OK;
    }
    static tjs_error motionNameCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (!s)
        {
            SetStringVariant(r, "");
            return TJS_S_OK;
        }
        const std::string group = (n > 0 && p && p[0])
                                      ? ttstr(p[0]->AsStringNoAddRef()).AsStdString()
                                      : "";
        const tjs_int idx = (n > 1 && p && p[1]) ? (tjs_int)p[1]->AsInteger() : 0;
        const int gi = MotionGroupIndex(s, group);
        if (gi >= 0 && idx >= 0 && idx < (tjs_int)s->motions_[gi].second.size())
            SetStringVariant(r, MotionBaseName(s->motions_[gi].second[idx]));
        else
            SetStringVariant(r, "");
        return TJS_S_OK;
    }
    static tjs_error startMotionCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (s)
        {
            LIVE2D_LOG("Live2DModel.startMotion id=%d n=%d", s->modelId_, (int)n);
            for (tjs_int i = 0; i < n && i < 6; ++i)
                if (p && p[i] && p[i]->Type() != tvtVoid)
                    LIVE2D_LOG("   p[%d] type=%d", (int)i, p[i]->Type());
            int gi = -1, mi = -1;
            if (n > 0 && p && p[0])
            {
                if (p[0]->Type() == tvtString)
                {
                    gi = MotionGroupIndex(s, ttstr(p[0]->AsStringNoAddRef()).AsStdString());
                    mi = (n > 1 && p[1]) ? (tjs_int)p[1]->AsInteger() : 0;
                }
                else if (p[0]->Type() == tvtInteger && !s->motions_.empty())
                {
                    gi = 0;
                    mi = (tjs_int)p[0]->AsInteger();
                }
            }
            if (gi >= 0 && gi < (tjs_int)s->motions_.size() && mi >= 0 &&
                mi < (tjs_int)s->motions_[gi].second.size())
            {
                s->playingGroup_ = gi;
                s->playingMotion_ = mi;
                LIVE2D_LOG("  -> playing group=%d motion=%d name=%s", gi, mi,
                           MotionBaseName(s->motions_[gi].second[mi]).c_str());
            }
            else
            {
                s->playingGroup_ = -1;
                s->playingMotion_ = -1;
                LIVE2D_LOG("  -> (unresolved, arg0 must be group name or int index)");
            }
        }
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    static tjs_error stopMotionCb(tTJSVariant* r, tjs_int, tTJSVariant**, Live2DModel* s)
    {
        if (s)
        {
            s->playingGroup_ = -1;
            s->playingMotion_ = -1;
            LIVE2D_LOG("Live2DModel.stopMotion id=%d", s->modelId_);
        }
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    static tjs_error isPlayingCb(tTJSVariant* r, tjs_int, tTJSVariant**, Live2DModel* s)
    {
        SetBoolResult(r, s && s->playingGroup_ >= 0 && s->playingMotion_ >= 0);
        return TJS_S_OK;
    }
    static tjs_error currentMotionsCb(tTJSVariant* r, tjs_int, tTJSVariant**, Live2DModel* s)
    {
        SetArrayResult(r);
        if (s && s->playingGroup_ >= 0 && s->playingMotion_ >= 0 &&
            s->playingGroup_ < (tjs_int)s->motions_.size() &&
            s->playingMotion_ < (tjs_int)s->motions_[s->playingGroup_].second.size())
        {
            LIVE2D_LOG("Live2DModel.getCurrentMotions id=%d motion=%s", s->modelId_,
                       MotionBaseName(s->motions_[s->playingGroup_].second[s->playingMotion_]).c_str());
        }
        return TJS_S_OK;
    }
    static tjs_error partCountCb(tTJSVariant* r, tjs_int, tTJSVariant**, Live2DModel* s)
    {
        SetIntResult(r, s ? s->core_.GetPartCount() : 0);
        return TJS_S_OK;
    }
    static tjs_error paramValueCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (r)
            *r = (s && n > 0 && p && p[0]) ? (tjs_real)s->core_.GetParameterValue((tjs_int)p[0]->AsInteger())
                                           : (tjs_real)0;
        return TJS_S_OK;
    }
    static tjs_error setParamValueCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (s && n > 1 && p && p[0] && p[1])
            s->core_.SetParameterValue((tjs_int)p[0]->AsInteger(), (float)p[1]->AsReal());
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    static tjs_error paramInfoCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        // PC 版 getParameterInfo 返回 {id:..., name:...} 字典（游戏脚本访问 .id/.name）
        if (!r)
            return TJS_S_OK;
        iTJSDispatch2* obj = TJSCreateDictionaryObject();
        tTJSVariant vobj(obj, obj);
        const char* id = (s && n > 0 && p && p[0])
                             ? s->core_.GetParameterId((tjs_int)p[0]->AsInteger())
                             : "";
        ttstr sid(std::string(id));
        tTJSVariant vid(sid);
        obj->PropSet(TJS_MEMBERENSURE, TJS_N("id"), nullptr, &vid, obj);
        tTJSVariant vname(sid);
        obj->PropSet(TJS_MEMBERENSURE, TJS_N("name"), nullptr, &vname, obj);
        *r = vobj;
        obj->Release();
        return TJS_S_OK;
    }
    static tjs_error partInfoCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (!r)
            return TJS_S_OK;
        iTJSDispatch2* obj = TJSCreateDictionaryObject();
        tTJSVariant vobj(obj, obj);
        const char* id = (s && n > 0 && p && p[0])
                             ? s->core_.GetPartId((tjs_int)p[0]->AsInteger())
                             : "";
        ttstr sid(std::string(id));
        tTJSVariant vid(sid);
        obj->PropSet(TJS_MEMBERENSURE, TJS_N("id"), nullptr, &vid, obj);
        tTJSVariant vname(sid);
        obj->PropSet(TJS_MEMBERENSURE, TJS_N("name"), nullptr, &vname, obj);
        *r = vobj;
        obj->Release();
        return TJS_S_OK;
    }
#endif
    static tjs_error cloneCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel*)
    {
        return CreateLive2DObject(result, TJS_N("new Live2DModel()"));
    }
    static tjs_error getDeviceCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel*)
    {
        return CreateLive2DObject(result, TJS_N("new Live2DDevice()"));
    }
    static tjs_error setDeviceCb(tTJSVariant*, tjs_int, tTJSVariant**, Live2DModel*)
    {
        return TJS_S_OK;
    }
    static tjs_error renderCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel* self)
    {
        if (self)
            LIVE2D_LOG("Live2DModel.render id=%d (Phase0 no-op)", self->modelId_);
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
    static tjs_error showCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel* self)
    {
        if (self)
            LIVE2D_LOG("Live2DModel.show id=%d", self->modelId_);
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
    static tjs_error hideCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel* self)
    {
        if (self)
            LIVE2D_LOG("Live2DModel.hide id=%d", self->modelId_);
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
    static tjs_error progressCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel* self)
    {
        if (self)
        {
#if defined(__aarch64__)
            self->core_.Update(); // 每帧按当前参数重算几何（Phase 3 渲染的数据源）
            ++self->updateCount_;
            if (self->updateCount_ == 30 && self->ktxTextures_.size() > 0)
            {
                DebugRenderPng(self); // 第 30 帧渲染一次并落盘 PNG（管线验证）
            }
            if (self->updateCount_ % 300 == 0)
            {
                LIVE2D_LOG("Live2DModel.progress id=%d frame=%d", self->modelId_,
                           (int)self->updateCount_);
            }
#else
            LIVE2D_LOG("Live2DModel.progress id=%d", self->modelId_);
#endif
        }
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
    static tjs_error loadCb(tTJSVariant* result, tjs_int numparams, tTJSVariant** param, Live2DModel* self)
    {
        ttstr storage = TJS_N("(unknown)");
        if (numparams > 0 && param && param[0])
            storage = param[0]->AsStringNoAddRef();
        std::vector<unsigned char> bytes;
        if (self && LoadStorageBytes(storage, bytes))
        {
            LIVE2D_LOG("Live2DModel.load id=%d storage=%s bytes=%zu",
                       self->modelId_, storage.AsStdString().c_str(), bytes.size());
            // Phase 2 容器验证：解析 .l2d（zip）并输出内容摘要（Core 接入前即可真机验证）
            krkrsdl3::Live2DContainer c;
            if (c.Load(bytes.data(), bytes.size()))
            {
                int moc = 0, ktx = 0, mtn = 0;
                for (const auto& kv : c.entries)
                {
                    const std::string& n = kv.first;
                    if (n.size() >= 5 && n.compare(n.size() - 5, 5, ".moc3") == 0)
                        moc++;
                    else if (n.size() >= 4 && n.compare(n.size() - 4, 4, ".ktx") == 0)
                        ktx++;
                    else if (n.size() >= 13 && n.compare(n.size() - 13, 13, ".motion3.json") == 0)
                        mtn++;
                }
                LIVE2D_LOG("Live2DModel.container id=%d entries=%zu moc3=%d ktx=%d motion3=%d",
                           self->modelId_, c.entries.size(), moc, ktx, mtn);
                // 第一个 KTX 的格式
                for (const auto& kv : c.entries)
                {
                    if (kv.first.size() >= 4 && kv.first.compare(kv.first.size() - 4, 4, ".ktx") == 0)
                    {
                        krkrsdl3::Live2DContainer::KTXInfo ki;
                        if (krkrsdl3::Live2DContainer::ParseKTX1(kv.second.data(), kv.second.size(), ki))
                        {
                            LIVE2D_LOG("  ktx %s internalFormat=0x%x %ux%u mips=%u",
                                       kv.first.c_str(), ki.internalFormat, ki.pixelWidth,
                                       ki.pixelHeight, ki.mipLevels);
                        }
                        break;
                    }
                }
                // model3.json 结构解析（纹理 png→ktx 映射 + 动作分组）
                for (const auto& kv : c.entries)
                {
                    const std::string& n = kv.first;
                    if (n.size() >= 12 && n.compare(n.size() - 12, 12, ".model3.json") == 0)
                    {
                        krkrsdl3::Live2DContainer::ModelSetting ms;
                        if (krkrsdl3::Live2DContainer::ParseModel3Json(
                                (const char*)kv.second.data(), kv.second.size(), ms))
                        {
                            LIVE2D_LOG("  model3 moc=%s textures=%zu motions=%zu",
                                       ms.mocFile.c_str(), ms.textures.size(), ms.motions.size());
                            for (size_t ti = 0; ti < ms.textures.size(); ++ti)
                            {
                                const size_t pos = ms.textures[ti].rfind(".png");
                                const std::string mapped =
                                    krkrsdl3::Live2DContainer::MapTextureRef(ms.textures[ti], pos);
                                const bool has = c.Entry(ToLowerAscii(mapped)) != nullptr;
                                LIVE2D_LOG("    tex[%zu] %s -> %s %s", ti,
                                           ms.textures[ti].c_str(), mapped.c_str(),
                                           has ? "OK" : "MISSING");
                                // 收集按 model3 顺序的 KTX 数据（Phase 3 渲染用）
#if defined(__aarch64__)
                                if (has)
                                {
                                    if (const auto* e = c.Entry(ToLowerAscii(mapped)))
                                    {
                                        self->ktxTextures_.push_back(*e);
                                    }
                                }
                                else
                                {
                                    self->ktxTextures_.emplace_back(); // 占位（缺失纹理）
                                }
#endif
                            }
#if defined(__aarch64__)
                            // 缓存 model3 动作分组（fix8：真实查询值，避免游戏初始化因计数为 0 放弃 Live2D 分支）
                            self->motions_ = ms.motions;
                            LIVE2D_LOG("  motionGroups=%zu", self->motions_.size());
                            for (size_t mi = 0; mi < self->motions_.size(); ++mi)
                                LIVE2D_LOG("    group[%zu]=\"%s\" count=%zu", mi,
                                           self->motions_[mi].first.c_str(),
                                           self->motions_[mi].second.size());
#endif
                        }
                        else
                        {
                            LIVE2D_LOG("  model3 parse FAILED (%zu bytes)", kv.second.size());
                        }
                        break;
                    }
                }
#if defined(__aarch64__)
                // 加载 moc3 到 Cubism Core 并输出统计（Phase 2c 验证点）
                {
                    const auto* moc = self ? c.FindMoc3() : nullptr;
                    if (moc != nullptr)
                    {
                        if (self->core_.Load(moc->data(), moc->size()))
                        {
                            LIVE2D_LOG("Live2DModel.core id=%d params=%d parts=%d drawables=%d canvas=%.0fx%.0f ppu=%g",
                                       self->modelId_, self->core_.GetParameterCount(),
                                       self->core_.GetPartCount(), self->core_.GetDrawableCount(),
                                       (double)self->core_.GetCanvasWidth(),
                                       (double)self->core_.GetCanvasHeight(),
                                       (double)self->core_.GetPixelsPerUnit());
                            g_activeLive2D = self; // 记录为当前显示模型（Phase 5）
                        }
                        else
                        {
                            LIVE2D_LOG("Live2DModel.core FAILED id=%d", self->modelId_);
                        }
                    }
                }
                // Phase 3：加载即渲染一次并落盘 PNG（不依赖游戏的逐帧 progress 调用）
                if (!self->ktxTextures_.empty() && self->core_.GetDrawableCount() > 0)
                {
                    DebugRenderPng(self);
                }
#endif
            }
            else
            {
                LIVE2D_LOG("Live2DModel.container parse FAILED for %s", storage.AsStdString().c_str());
            }
        }
        else
        {
            LIVE2D_LOG("Live2DModel.load FAILED: %s", storage.AsStdString().c_str());
        }
        SetIntResult(result, 1);
        return TJS_S_OK;
    }

private:
    int modelId_ = 0;
#if defined(__aarch64__)
    krkrsdl3::Live2DModelCore core_; // 模型实例（arm64 构建）
    int updateCount_ = 0;            // progress() 驱动帧计数
    std::vector<std::vector<uint8_t>> ktxTextures_; // model3 纹理顺序的 KTX 原始数据
    // fix8：model3.json 动作分组（分组名 → 文件引用列表）+ 当前播放状态
    std::vector<std::pair<std::string, std::vector<std::string>>> motions_;
    int playingGroup_ = -1; // 当前播放 group 索引（-1=无）
    int playingMotion_ = -1; // 当前播放 motion 索引

    // Phase 5：缓存 GPU 纹理与屏幕合成目标（避免每帧重复解码 4096² ETC2）
    std::vector<void*> gpuTextures_;
    void* screenTarget_ = nullptr;
    int screenTargetW_ = 0, screenTargetH_ = 0;
#endif

public:
    ~Live2DModel()
    {
#if defined(__aarch64__)
        if (g_activeLive2D == this)
            g_activeLive2D = nullptr;
        // 恢复被交换的 sprite 贴图句柄（避免引擎误销毁我们的合成目标纹理）
        if (g_hookedSprite)
        {
            g_hookedSprite->texture.swTexture = g_originalSpriteTexture;
            g_hookedSprite->width = g_originalSpriteW;
            g_hookedSprite->height = g_originalSpriteH;
            g_hookedSprite = nullptr;
            g_originalSpriteTexture = nullptr;
        }
        if (krkrsdl3::iTVPRenderBackend* rb = krkrsdl3::TVPGetRenderBackend())
        {
            for (void* t : gpuTextures_)
                if (t)
                    rb->DestroyTexture(t);
            gpuTextures_.clear();
            if (screenTarget_)
            {
                rb->DestroyTarget(screenTarget_);
                screenTarget_ = nullptr;
            }
        }
#endif
    }

#if defined(__aarch64__)
    // 一次性把 KTX(mip0) 软件解码上传为 GPU 纹理并缓存
    void EnsureGpuTextures()
    {
        krkrsdl3::iTVPRenderBackend* rb = krkrsdl3::TVPGetRenderBackend();
        if (!rb || !gpuTextures_.empty())
            return;
        for (const auto& ktx : ktxTextures_)
        {
            void* t = nullptr;
            krkrsdl3::Live2DContainer::KTXInfo ki;
            if (krkrsdl3::Live2DContainer::ParseKTX1(ktx.data(), ktx.size(), ki))
            {
                const int tw = (int)ki.pixelWidth, th = (int)ki.pixelHeight;
                std::vector<uint8_t> rgba((size_t)tw * th * 4, 0);
                const uint8_t* p = ktx.data() + ki.texBodyOffset;
                for (int by = 0; by < th / 4; ++by)
                    for (int bx = 0; bx < tw / 4; ++bx)
                    {
                        ETC2DecodeBlock(p, rgba.data() + ((size_t)by * 4 * tw + bx * 4) * 4);
                        p += 8;
                    }
                t = rb->CreateTexture(tw, th);
                if (t)
                    rb->UpdateTexture(t, rgba.data(), tw, th, tw * 4);
            }
            gpuTextures_.push_back(t);
        }
    }

    // 把模型 drawable 画进给定 target；返回实际绘制数
    int DrawMeshesInto(krkrsdl3::iTVPRenderBackend* rb, void* target, int w, int h)
    {
        if (!rb || !target || w <= 0 || h <= 0)
            return 0;
        EnsureGpuTextures();
        if (gpuTextures_.empty())
            return 0;
        const int dc = core_.GetDrawableCount();
        if (dc <= 0)
            return 0;

        float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
        for (int d = 0; d < dc; ++d)
        {
            const float* v = core_.GetDrawableVertexPositions(d);
            const int vc = core_.GetDrawableVertexCount(d);
            for (int i = 0; i < vc; ++i)
            {
                const float x = v[i * 2], y = v[i * 2 + 1];
                minx = std::min(minx, x);
                miny = std::min(miny, y);
                maxx = std::max(maxx, x);
                maxy = std::max(maxy, y);
            }
        }
        const float cx = (minx + maxx) * 0.5f;
        const float cy = (miny + maxy) * 0.5f;
        const float spanx = maxx - minx;
        const float spany = maxy - miny;
        const float scale =
            (spanx > 1e-6f && spany > 1e-6f) ? std::min(w / spanx, h / spany) : 1.0f;

        std::vector<int> order(dc);
        for (int i = 0; i < dc; ++i)
            order[i] = i;
        const int* ro = core_.GetDrawableRenderOrders();
        std::stable_sort(order.begin(), order.end(),
                         [&](int a, int b) { return ro[a] < ro[b]; });

        std::vector<float> inter;
        size_t drew = 0;
        rb->SetTarget(target);
        for (int d : order)
        {
            const float op = core_.GetDrawableOpacity(d);
            const int vc = core_.GetDrawableVertexCount(d);
            const int ic = core_.GetDrawableIndexCount(d);
            if (op <= 0.001f || vc < 3 || ic < 3)
                continue;
            const int ti = core_.GetDrawableTextureIndex(d);
            if (ti < 0 || ti >= (int)gpuTextures_.size() || !gpuTextures_[ti])
                continue;
            ++drew;
            const float* v = core_.GetDrawableVertexPositions(d);
            const float* uv = core_.GetDrawableVertexUvs(d);
            inter.clear();
            for (int i = 0; i < vc; ++i)
            {
                const float px = (v[i * 2] - cx) * scale + w * 0.5f;
                const float py = (cy - v[i * 2 + 1]) * scale + h * 0.5f;
                inter.push_back(px / w * 2.f - 1.f);
                inter.push_back(1.f - py / h * 2.f);
                inter.push_back(uv[i * 2]);
                inter.push_back(uv[i * 2 + 1]);
            }
            const int bm = core_.GetDrawableBlendMode(d);
            const int gm = (bm == 2) ? 1 : 0; // Mul→乘性(1)，其余→alpha(0)（DrawMesh 混合码约定）
            rb->SetBlendMode(gm);
            float mod[4] = {1, 1, 1, 1};
            if (const float* mc = core_.GetDrawableMultiplyColors(d))
                memcpy(mod, mc, sizeof(mod));
            rb->DrawMesh(inter.data(), vc,
                         (const uint16_t*)core_.GetDrawableIndices(d), ic,
                         gpuTextures_[ti], op, mod);
        }
        return (int)drew;
    }

    // 把 g_lastFrame 上传为 GPU 纹理（缓存，供缓存帧路径全屏绘制）
    static void* EnsureCachedTex(krkrsdl3::iTVPRenderBackend* rb)
    {
        if (!rb || g_lastFrame.empty() || g_lastFrameW <= 0 || g_lastFrameH <= 0)
            return nullptr;
        if (!g_cachedTex)
        {
            g_cachedTex = rb->CreateTexture(g_lastFrameW, g_lastFrameH);
            if (g_cachedTex)
                rb->UpdateTexture(g_cachedTex, g_lastFrame.data(), g_lastFrameW, g_lastFrameH,
                                  g_lastFrameW * 4);
        }
        return g_cachedTex;
    }

    // Phase 5：把模型/缓存帧合成进当前窗口 sprite（零拷贝：句柄指向合成目标纹理）
    static void CompositeToScreen(Live2DModel* self)
    {
        krkrsdl3::iTVPRenderBackend* rb = krkrsdl3::TVPGetRenderBackend();
        if (!rb)
            return;
        TVPSprite* spr = krkrsdl3::KRKR_Get_Current_Sprite();
        if (!spr)
            return;

        int w = 0, h = 0;
        if (self)
        {
            w = (int)self->core_.GetCanvasWidth();
            h = (int)self->core_.GetCanvasHeight();
            if (w <= 0 || h <= 0 || self->core_.GetDrawableCount() <= 0)
                return;
            self->core_.Update();
        }
        else if (!g_lastFrame.empty())
        {
            w = g_lastFrameW;
            h = g_lastFrameH;
        }
        else
        {
            return;
        }

        if (!g_screenTarget || g_screenTargetW != w || g_screenTargetH != h)
        {
            if (g_screenTarget)
                rb->DestroyTarget(g_screenTarget);
            g_screenTarget = rb->CreateTarget(w, h);
            g_screenTargetW = w;
            g_screenTargetH = h;
        }
        if (!g_screenTarget)
            return;

        // 合成器每帧把场景写进 spr->texture.swTexture。让它的目标就是我们的
        // target 颜色纹理：场景天然在 target 里，我们只需在其上叠加模型
        // （ClearTarget(false)=只清深度保留颜色，避免反馈/回读/二次绘制）。
        void* ourTex = rb->GetTargetTexture(g_screenTarget);
        if (!ourTex)
            return;
        if (spr->texture.swTexture != ourTex)
        {
            // 首次（或合成器重建贴图后）：此刻场景还在原纹理里，先画进我们的
            // target 再挂钩，避免首帧背景丢失；旧 target 交由合成器接管不销毁
            rb->SetTarget(g_screenTarget);
            rb->ClearTarget(true);
            if (spr->texture.swTexture)
            {
                const float q[16] = {-1, -1, 0, 0, 1, -1, 1, 0, 1, 1, 1, 1, -1, 1, 0, 1};
                const uint16_t qi[6] = {0, 1, 2, 2, 3, 0};
                rb->SetBlendMode(0);
                rb->DrawMesh(q, 4, qi, 6, spr->texture.swTexture, 1.0f);
            }
            spr->texture.swTexture = ourTex;
            spr->width = w;
            spr->height = h;
            spr->isVisible = true;
        }
        rb->SetTarget(g_screenTarget);
        rb->ClearTarget(false); // 保留合成器已写入的场景，只重置深度
        if (self)
        {
            self->DrawMeshesInto(rb, g_screenTarget, w, h);
        }
        else if (void* ct = EnsureCachedTex(rb))
        {
            const float q[16] = {-1, -1, 0, 0, 1, -1, 1, 0, 1, 1, 1, 1, -1, 1, 0, 1};
            const uint16_t qi[6] = {0, 1, 2, 2, 3, 0};
            rb->SetBlendMode(0);
            rb->DrawMesh(q, 4, qi, 6, ct, 1.0f);
        }
        // 诊断：合成结果落盘 PNG（首 2 帧）+ 像素统计，二分“合成错”还是“上屏错”
        static int dbgFrames = 0;
        if (dbgFrames < 2)
        {
            int dpitch = 0;
            if (uint8_t* dpx = rb->LockTarget(g_screenTarget, dpitch))
            {
                size_t dopaque = 0, dlit = 0;
                int dmaxA = 0;
                for (size_t i = 0; i < (size_t)w * h; ++i)
                {
                    const uint8_t* c = dpx + i * 4;
                    if (c[3] > (uint8_t)dmaxA)
                        dmaxA = c[3];
                    if (c[3] > 0)
                    {
                        ++dopaque;
                        if (c[0] | c[1] | c[2])
                            ++dlit;
                    }
                }
                char path[160];
                snprintf(path, sizeof(path),
                         "/storage/emulated/0/galgame/yanyun6krkr/savedata/live2d_present_%d.png",
                         dbgFrames);
                SaveRGBA_Png(path, dpitch, w, h, dpx);
                LIVE2D_LOG("Live2DModel.present dbg[%d] opaque=%zu lit=%zu maxA=%d", dbgFrames,
                           dopaque, dlit, dmaxA);
                rb->UnlockTarget(g_screenTarget);
                ++dbgFrames;
            }
        }
        LIVE2D_LOG("Live2DModel.composite %s -> %dx%d (hooked=%d)", self ? "model" : "cached", w,
                   h, (int)(spr->texture.swTexture == ourTex));
    }
#endif
};

// ---- Phase 5：跨插件显示入口（krkrgles 的 makeCurrent / Live2DDevice.render 调用）----
namespace
{
// pre-present 钩子：KAG 本帧合成完毕（背景+对话框已就绪）后、上屏前叠加 Live2D
void Live2DPrePresentHook()
{
    ++krkrsdl3::g_l2dCompositeCount; // 诊断：门控 FBO0 截屏在 CG 场景触发
    Live2DModel* m = g_activeLive2D;
    if (m)
        Live2DModel::CompositeToScreen(m);
    else if (!g_lastFrame.empty())
        Live2DModel::CompositeToScreen(nullptr);
}
} // namespace

namespace krkrsdl3
{
bool Live2DCompositeToScreen()
{
    // 注册 pre-present 钩子（幂等）；实际合成由 TVPRenderOnce 在 present 前调用
    static bool registered = false;
    if (!registered)
    {
        registered = true;
        TVPSetPrePresentHook(&Live2DPrePresentHook);
        LIVE2D_LOG("Live2D pre-present hook registered");
    }
    return true;
}
} // namespace krkrsdl3

NCB_REGISTER_CLASS(Live2DMatrix)
{
    Constructor();
    NCB_METHOD_RAW_CALLBACK(setMatrix, &Live2DMatrix::setMatrixCb, 0);
}

NCB_REGISTER_CLASS(Live2DDevice)
{
    Constructor();
    NCB_METHOD(beginScene);
    NCB_METHOD(endScene);
    NCB_METHOD(onBeginScene);
    NCB_METHOD(onEndScene);
    NCB_METHOD_RAW_CALLBACK(render, &Live2DDevice::renderCb, 0);
}

NCB_REGISTER_CLASS(Live2DModel)
{
    Constructor();
    NCB_PROPERTY_RAW_CALLBACK(device, Live2DModel::getDeviceCb, Live2DModel::setDeviceCb, 0);
    NCB_METHOD_RAW_CALLBACK(render, &Live2DModel::renderCb, 0);
    NCB_METHOD_RAW_CALLBACK(show, &Live2DModel::showCb, 0);
    NCB_METHOD_RAW_CALLBACK(hide, &Live2DModel::hideCb, 0);
    NCB_METHOD_RAW_CALLBACK(progress, &Live2DModel::progressCb, 0);
    NCB_METHOD_RAW_CALLBACK(load, &Live2DModel::loadCb, 0);
    NCB_METHOD_RAW_CALLBACK(clone, &Live2DModel::cloneCb, 0);
    NCB_METHOD_RAW_CALLBACK(setScale, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getScale, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(setMatrix, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setVoiceValue, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setVoiceWeight, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setVoiceMode, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setBlinkingInterval, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setBlinkingSettings, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setBlinkingMode, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setMosaicParam, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getExpressionCount, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(getExpressionName, &Live2DModel::emptyStringCb, 0);
    NCB_METHOD_RAW_CALLBACK(setExpression, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getExpression, &Live2DModel::emptyStringCb, 0);
    NCB_METHOD_RAW_CALLBACK(fixExpression, &Live2DModel::okCb, 0);
#if defined(__aarch64__)
    NCB_METHOD_RAW_CALLBACK(getMotionGroupCount, &Live2DModel::motionGroupCountCb, 0);
    NCB_METHOD_RAW_CALLBACK(getMotionGroupName, &Live2DModel::motionGroupNameCb, 0);
    NCB_METHOD_RAW_CALLBACK(getMotionCount, &Live2DModel::motionCountCb, 0);
    NCB_METHOD_RAW_CALLBACK(getMotionName, &Live2DModel::motionNameCb, 0);
    NCB_METHOD_RAW_CALLBACK(startMotion, &Live2DModel::startMotionCb, 0);
    NCB_METHOD_RAW_CALLBACK(stopMotion, &Live2DModel::stopMotionCb, 0);
    NCB_METHOD_RAW_CALLBACK(getCurrentMotions, &Live2DModel::currentMotionsCb, 0);
    NCB_METHOD_RAW_CALLBACK(isPlaying, &Live2DModel::isPlayingCb, 0);
#else
    NCB_METHOD_RAW_CALLBACK(getMotionGroupCount, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(getMotionGroupName, &Live2DModel::emptyStringCb, 0);
    NCB_METHOD_RAW_CALLBACK(getMotionCount, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(getMotionName, &Live2DModel::emptyStringCb, 0);
    NCB_METHOD_RAW_CALLBACK(startMotion, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(stopMotion, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getCurrentMotions, &Live2DModel::emptyArrayCb, 0);
    NCB_METHOD_RAW_CALLBACK(isPlaying, &Live2DModel::falseCb, 0);
#endif
    #if defined(__aarch64__)
    NCB_METHOD_RAW_CALLBACK(getParameterCount, &Live2DModel::paramCountCb, 0);
    NCB_METHOD_RAW_CALLBACK(getParameterInfo, &Live2DModel::paramInfoCb, 0);
    NCB_METHOD_RAW_CALLBACK(getParameterValue, &Live2DModel::paramValueCb, 0);
    NCB_METHOD_RAW_CALLBACK(setParameterValue, &Live2DModel::setParamValueCb, 0);
    NCB_METHOD_RAW_CALLBACK(getPartCount, &Live2DModel::partCountCb, 0);
    NCB_METHOD_RAW_CALLBACK(getPartInfo, &Live2DModel::partInfoCb, 0);
#else
    NCB_METHOD_RAW_CALLBACK(getParameterCount, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(getParameterInfo, &Live2DModel::emptyStringCb, 0);
    NCB_METHOD_RAW_CALLBACK(getParameterValue, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(setParameterValue, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getPartCount, &Live2DModel::zeroCb, 0);
#endif
    NCB_METHOD_RAW_CALLBACK(setParameterType, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setDiffParameterValue, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getDiffParameterValue, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(addEyeBlinkId, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(addLipSyncId, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(canSync, &Live2DModel::falseCb, 0);
    NCB_METHOD_RAW_CALLBACK(sync, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setPart, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getPartValue, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(setPartValue, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(setPartFadeTime, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getEventCount, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(getEventName, &Live2DModel::emptyStringCb, 0);
    NCB_METHOD_RAW_CALLBACK(addVriableMotion, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(delVariableMotion, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableMotionCount, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableMotionName, &Live2DModel::emptyStringCb, 0);
    NCB_METHOD_RAW_CALLBACK(getVariableMotionInfo, &Live2DModel::emptyStringCb, 0);
    NCB_METHOD_RAW_CALLBACK(getVariable, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(setVariable, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(isMosaicModel, &Live2DModel::falseCb, 0);
    NCB_METHOD_RAW_CALLBACK(reload, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(resetParts, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(resetVariables, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(resetExpressionVariables, &Live2DModel::okCb, 0);
}