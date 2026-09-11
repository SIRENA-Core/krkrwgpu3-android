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
#include "tjsNativeLayer.h" // tTJSNI_BaseLayer / tTJSNC_Layer（krkrgles 图层桥回填）
#include "Platform.h"      // TVPGetRoughTickCount
#include "live2d/l2d_container.h"
#include "live2d/live2d_core.h"

#include <algorithm>
#include <cmath>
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

static float EvalMotionCurve(const krkrsdl3::Live2DContainer::MotionCurve& curve, float time)
{
    const std::vector<float>& s = curve.segments;
    if (s.size() < 2)
        return 0.0f;
    float lastTime = s[0], lastValue = s[1];
    if (time <= lastTime)
        return lastValue;
    size_t p = 2;
    while (p < s.size())
    {
        const int type = (int)s[p++];
        if (type == 0 || type == 2 || type == 3)
        {
            if (p + 1 >= s.size())
                break;
            const float nextTime = s[p++], nextValue = s[p++];
            if (time <= nextTime)
            {
                if (type == 2)
                    return lastValue;
                if (type == 3)
                    return nextValue;
                const float span = nextTime - lastTime;
                return span > 1e-6f
                           ? lastValue + (nextValue - lastValue) * (time - lastTime) / span
                           : nextValue;
            }
            lastTime = nextTime;
            lastValue = nextValue;
            continue;
        }
        if (type == 1)
        {
            if (p + 5 >= s.size())
                break;
            const float x1 = s[p++], y1 = s[p++];
            const float x2 = s[p++], y2 = s[p++];
            const float nextTime = s[p++], nextValue = s[p++];
            if (time <= nextTime)
            {
                // 三次贝塞尔：P0=(lastTime,lastValue)、控制点 (x1,y1)/(x2,y2)、P3=(nextTime,nextValue)。
                // x 与 y 必须用同一个 u（对 x 求 u 后代入 y），且 x 的 P0 项不能漏。
                float lo = 0.0f, hi = 1.0f;
                for (int i = 0; i < 16; ++i)
                {
                    const float u = (lo + hi) * 0.5f;
                    const float inv = 1.0f - u;
                    const float x = inv * inv * inv * lastTime +
                                    3.0f * inv * inv * u * x1 +
                                    3.0f * inv * u * u * x2 + u * u * u * nextTime;
                    if (x < time)
                        lo = u;
                    else
                        hi = u;
                }
                const float u = (lo + hi) * 0.5f;
                const float inv = 1.0f - u;
                return inv * inv * inv * lastValue +
                       3.0f * inv * inv * u * y1 +
                       3.0f * inv * u * u * y2 + u * u * u * nextValue;
            }
            lastTime = nextTime;
            lastValue = nextValue;
            continue;
        }
        break;
    }
    return lastValue;
}

static void ApplyMotion(krkrsdl3::Live2DModelCore& core,
                        const krkrsdl3::Live2DContainer::MotionData& motion,
                        float time)
{
    if (motion.duration > 0.0f)
    {
        if (motion.loop)
            time = std::fmod(std::max(0.0f, time), motion.duration);
        else
            time = std::max(0.0f, std::min(time, motion.duration));
    }
    const int parameterCount = core.GetParameterCount();
    for (const auto& curve : motion.curves)
    {
        for (int i = 0; i < parameterCount; ++i)
        {
            if (curve.id == core.GetParameterId(i))
            {
                core.SetParameterValue(i, EvalMotionCurve(curve, time));
                break;
            }
        }
    }
    core.Update();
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
// ---- BC7/BPTC RGBA8 软件解码（GL_COMPRESSED_RGBA_BPTC_UNORM_EXT, 0x8e8c）----
// 该游戏的 KTX 头部明确声明 0x8e8c；它是 BC7 的 16 字节块，不是 ETC2/EAC。
struct BC7ModeInfo
{
    uint8_t ns, pb, rb, isb, cb, ab, epb, spb, ib, ib2;
};
static const BC7ModeInfo kBC7Mode[8] = {
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0},
    {3, 6, 0, 0, 5, 0, 0, 0, 2, 0}, {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
    {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
    {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0},
};
static const uint16_t kBC7P2[64] = {
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80,
    0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE,
    0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A,
    0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C,
    0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22,
};
static const uint32_t kBC7P3[64] = {
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050,
    0x5555A0A0, 0x5A5A5050, 0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090,
    0x94949494, 0xA4A4A4A4, 0xA9A59450, 0x2A0A4250, 0xA5945040, 0x0A425054,
    0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040, 0xA4A45000, 0x1A1A0500,
    0x0050A4A4, 0xAAA59090, 0x14696914, 0x69691400, 0xA08585A0, 0xAA821414,
    0x50A4A450, 0x6A5A0200, 0xA9A58000, 0x5090A0A8, 0xA8A09050, 0x24242424,
    0x00AA5500, 0x24924924, 0x24499224, 0x50A50A50, 0x500AA550, 0xAAAA4444,
    0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600,
    0xAA444444, 0x54A854A8, 0x95809580, 0x96969600, 0xA85454A8, 0x80959580,
    0xAA141414, 0x96960000, 0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000,
    0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254,
};
static const uint8_t kBC7A2[64] = {
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6,
    6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
};
static const uint8_t kBC7A3a[64] = {
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3,
    3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
    8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15,
    3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3,
};
static const uint8_t kBC7A3b[64] = {
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8,
    15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8,
    15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8,
};
static const uint8_t kBC7W2[4] = {0, 21, 43, 64};
static const uint8_t kBC7W3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
static const uint8_t kBC7W4[16] = {0, 4, 9, 13, 17, 21, 26, 30,
                                   34, 38, 43, 47, 51, 55, 60, 64};

static inline uint8_t BC7Lerp(int e0, int e1, int w)
{
    return (uint8_t)(((64 - w) * e0 + w * e1 + 32) >> 6);
}

static void BC7DecodeBlock(const uint8_t* src, uint8_t out[4][4][4])
{
    uint64_t lo = 0, hi = 0;
    std::memcpy(&lo, src, 8);
    std::memcpy(&hi, src + 8, 8);

    const uint32_t modeBits = (uint32_t)lo & 0xff;
    if (!modeBits)
    {
        std::memset(out, 0, 64);
        return;
    }
    const int mode = __builtin_ctz(modeBits);
    int bitPos = mode + 1;
    auto ReadBits = [&](int n) -> uint32_t {
        if (!n)
            return 0;
        uint32_t value;
        if (bitPos < 64)
        {
            value = (uint32_t)(lo >> bitPos);
            if (bitPos + n > 64)
                value |= (uint32_t)(hi << (64 - bitPos));
        }
        else
        {
            value = (uint32_t)(hi >> (bitPos - 64));
        }
        bitPos += n;
        return value & ((1u << n) - 1);
    };

    const BC7ModeInfo& m = kBC7Mode[mode];
    const int part = (int)ReadBits(m.pb);
    const int rotation = (int)ReadBits(m.rb);
    const int indexSelection = (int)ReadBits(m.isb);
    int ep[3][2][4] = {};
    for (int c = 0; c < 3; ++c)
        for (int s = 0; s < m.ns; ++s)
        {
            ep[s][0][c] = (int)ReadBits(m.cb);
            ep[s][1][c] = (int)ReadBits(m.cb);
        }
    if (m.ab)
        for (int s = 0; s < m.ns; ++s)
        {
            ep[s][0][3] = (int)ReadBits(m.ab);
            ep[s][1][3] = (int)ReadBits(m.ab);
        }

    const int channelCount = m.ab ? 4 : 3;
    if (m.epb)
        for (int s = 0; s < m.ns; ++s)
            for (int e = 0; e < 2; ++e)
            {
                const int pbit = (int)ReadBits(1);
                for (int c = 0; c < channelCount; ++c)
                    ep[s][e][c] = (ep[s][e][c] << 1) | pbit;
            }
    else if (m.spb)
        for (int s = 0; s < m.ns; ++s)
        {
            const int pbit = (int)ReadBits(1);
            for (int e = 0; e < 2; ++e)
                for (int c = 0; c < channelCount; ++c)
                    ep[s][e][c] = (ep[s][e][c] << 1) | pbit;
        }

    const int colorBits = m.cb + ((m.epb || m.spb) ? 1 : 0);
    const int alphaBits = m.ab ? m.ab + ((m.epb || m.spb) ? 1 : 0) : 0;
    for (int s = 0; s < m.ns; ++s)
        for (int e = 0; e < 2; ++e)
        {
            for (int c = 0; c < 3; ++c)
                ep[s][e][c] = (ep[s][e][c] << (8 - colorBits)) |
                               (ep[s][e][c] >> (2 * colorBits - 8));
            if (m.ab)
                ep[s][e][3] = (ep[s][e][3] << (8 - alphaBits)) |
                               (ep[s][e][3] >> (2 * alphaBits - 8));
            else
                ep[s][e][3] = 255;
        }

    int anchors[3] = {0, 0, 0};
    if (m.ns >= 2)
        anchors[1] = kBC7A2[part];
    if (m.ns >= 3)
    {
        anchors[1] = kBC7A3a[part];
        anchors[2] = kBC7A3b[part];
    }

    const uint8_t* weights1 = (m.ib == 2) ? kBC7W2 : (m.ib == 3) ? kBC7W3 : kBC7W4;
    int indices1[16];
    for (int i = 0; i < 16; ++i)
    {
        int sub = 0;
        if (m.ns == 2)
            sub = (kBC7P2[part] >> i) & 1;
        else if (m.ns == 3)
            sub = (int)((kBC7P3[part] >> (2 * i)) & 3);
        indices1[i] = (int)ReadBits(m.ib - (i == anchors[sub] ? 1 : 0));
    }

    int indices2[16] = {};
    const uint8_t* weights2 = nullptr;
    if (m.ib2)
    {
        weights2 = (m.ib2 == 2) ? kBC7W2 : (m.ib2 == 3) ? kBC7W3 : kBC7W4;
        for (int i = 0; i < 16; ++i)
            indices2[i] = (int)ReadBits(m.ib2 - (i == 0 ? 1 : 0));
    }

    for (int i = 0; i < 16; ++i)
    {
        const int x = i & 3, y = i >> 2;
        int sub = 0;
        if (m.ns == 2)
            sub = (kBC7P2[part] >> i) & 1;
        else if (m.ns == 3)
            sub = (int)((kBC7P3[part] >> (2 * i)) & 3);

        const int w1 = weights1[indices1[i]];
        uint8_t r = BC7Lerp(ep[sub][0][0], ep[sub][1][0], w1);
        uint8_t g = BC7Lerp(ep[sub][0][1], ep[sub][1][1], w1);
        uint8_t b = BC7Lerp(ep[sub][0][2], ep[sub][1][2], w1);
        uint8_t a = BC7Lerp(ep[sub][0][3], ep[sub][1][3], w1);
        if (m.ib2)
        {
            const int w2 = weights2[indices2[i]];
            if (indexSelection == 0)
                a = BC7Lerp(ep[sub][0][3], ep[sub][1][3], w2);
            else
            {
                r = BC7Lerp(ep[sub][0][0], ep[sub][1][0], w2);
                g = BC7Lerp(ep[sub][0][1], ep[sub][1][1], w2);
                b = BC7Lerp(ep[sub][0][2], ep[sub][1][2], w2);
            }
        }
        if (rotation == 1)
        {
            const uint8_t t = a;
            a = r;
            r = t;
        }
        else if (rotation == 2)
        {
            const uint8_t t = a;
            a = g;
            g = t;
        }
        else if (rotation == 3)
        {
            const uint8_t t = a;
            a = b;
            b = t;
        }
        out[y][x][0] = r;
        out[y][x][1] = g;
        out[y][x][2] = b;
        out[y][x][3] = a;
    }
}

static void BC7DecodeBlockToTexture(const uint8_t* blk, uint8_t* px, int stridePx)
{
    uint8_t rgba[4][4][4];
    BC7DecodeBlock(blk, rgba);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
        {
            uint8_t* o = px + ((size_t)y * stridePx + x) * 4;
            std::memcpy(o, rgba[y][x], 4);
        }
}

// ---- ETC2/EAC 软件解码（整体采用 AetherKiri krkrgles.cpp 的真机验证实现）----
// 像素索引行主序 pixelIdx=x*4+y、索引位 lo>>(31-idx)/lo>>(15-idx)、
// EAC alpha 写入转置 (x=i/4,y=i%4)、modifier 表正负交替序——与该引擎实际
// 播放这些 CG 的行为一致。
const int kETC2ModifierTable[8][4] = {
    {  2,   8,  -2,   -8}, {  5,  17,  -5,  -17}, {  9,  29,  -9,  -29}, { 13,  42, -13,  -42},
    { 18,  60, -18,  -60}, { 24,  80, -24,  -80}, { 33, 106, -33, -106}, { 47, 183, -47, -183}
};
const int kEACModifierTable[16][8] = {
    { -3, -6,  -9, -15,  2,  5,  8, 14}, { -3, -7, -10, -13,  2,  6,  9, 12},
    { -2, -5,  -8, -13,  1,  4,  7, 12}, { -2, -4,  -6, -13,  1,  3,  5, 12},
    { -3, -6,  -8, -12,  2,  5,  7, 11}, { -3, -7,  -9, -11,  2,  6,  8, 10},
    { -4, -7,  -8, -11,  3,  6,  7, 10}, { -3, -5,  -8, -11,  2,  4,  7, 10},
    { -2, -6,  -8, -10,  1,  5,  7,  9}, { -2, -5,  -8, -10,  1,  4,  7,  9},
    { -2, -4,  -8, -10,  1,  3,  7,  9}, { -2, -5,  -7, -10,  1,  4,  6,  9},
    { -3, -4,  -7, -10,  2,  3,  6,  9}, { -1, -2,  -3, -10,  0,  1,  2,  9},
    { -4, -6,  -8,  -9,  3,  5,  7,  8}, { -3, -5,  -7,  -9,  2,  4,  6,  8}
};

inline uint8_t clamp255(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

inline int extend4to8(int v) { return (v << 4) | v; }
inline int extend5to8(int v) { return (v << 3) | (v >> 2); }
inline int extend6to8(int v) { return (v << 2) | (v >> 4); }
inline int extend7to8(int v) { return (v << 1) | (v >> 6); }

const int kETC2DistTable[8] = { 3, 6, 11, 16, 23, 32, 47, 64 };

void DecodeETC2Block(const uint8_t *src, uint8_t rgba[4][4][4]) {
    uint32_t hi = (static_cast<uint32_t>(src[0]) << 24) |
                  (static_cast<uint32_t>(src[1]) << 16) |
                  (static_cast<uint32_t>(src[2]) << 8)  |
                  static_cast<uint32_t>(src[3]);
    uint32_t lo = (static_cast<uint32_t>(src[4]) << 24) |
                  (static_cast<uint32_t>(src[5]) << 16) |
                  (static_cast<uint32_t>(src[6]) << 8)  |
                  static_cast<uint32_t>(src[7]);

    bool diffBit = (hi >> 1) & 1;
    bool flipBit = hi & 1;

    if (!diffBit) {
        // Individual mode
        int r1 = extend4to8((hi >> 28) & 0xF);
        int r2 = extend4to8((hi >> 24) & 0xF);
        int g1 = extend4to8((hi >> 20) & 0xF);
        int g2 = extend4to8((hi >> 16) & 0xF);
        int b1 = extend4to8((hi >> 12) & 0xF);
        int b2 = extend4to8((hi >>  8) & 0xF);
        int tbl1 = (hi >> 5) & 0x7;
        int tbl2 = (hi >> 2) & 0x7;

        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
            int pixelIdx = x * 4 + y;
            int msb = (lo >> (31 - pixelIdx)) & 1;
            int lsb = (lo >> (15 - pixelIdx)) & 1;
            int idx = (msb << 1) | lsb;
            bool sb2 = flipBit ? (y >= 2) : (x >= 2);
            int mod = kETC2ModifierTable[sb2 ? tbl2 : tbl1][idx];
            rgba[y][x][0] = clamp255((sb2 ? r2 : r1) + mod);
            rgba[y][x][1] = clamp255((sb2 ? g2 : g1) + mod);
            rgba[y][x][2] = clamp255((sb2 ? b2 : b1) + mod);
            rgba[y][x][3] = 255;
        }
        return;
    }

    // Differential mode: check for overflow → T, H, or Planar
    int R = (hi >> 27) & 0x1F;
    int dR = static_cast<int>((hi >> 24) & 0x7); if (dR >= 4) dR -= 8;
    int G = (hi >> 19) & 0x1F;
    int dG = static_cast<int>((hi >> 16) & 0x7); if (dG >= 4) dG -= 8;
    int B = (hi >> 11) & 0x1F;
    int dB = static_cast<int>((hi >>  8) & 0x7); if (dB >= 4) dB -= 8;

    int R2c = R + dR, G2c = G + dG, B2c = B + dB;

    if (R2c < 0 || R2c > 31) {
        // --- T mode (etcpack: THUMB59T) ---
        // R1 = bits[58:57,56:55], G1 = bits[54:51], B1 = bits[50:47]
        // R2 = bits[46:43], G2 = bits[42:39], B2 = bits[38:35], d = bits[34:32]
        int r1 = extend4to8((((src[0] >> 1) & 0x3) << 2) | ((src[0] & 0x1) << 1) | ((src[1] >> 7) & 0x1));
        int g1 = extend4to8((src[1] >> 3) & 0xF);
        int b1 = extend4to8(((src[1] & 0x7) << 1) | ((src[2] >> 7) & 0x1));
        int r2 = extend4to8((src[2] >> 3) & 0xF);
        int g2 = extend4to8(((src[2] & 0x7) << 1) | ((src[3] >> 7) & 0x1));
        int b2 = extend4to8((src[3] >> 3) & 0xF);
        int distIdx = src[3] & 0x7;
        int dist = kETC2DistTable[distIdx];
        int paint[4][3] = {
            { r1, g1, b1 },
            { clamp255(r2 + dist), clamp255(g2 + dist), clamp255(b2 + dist) },
            { r2, g2, b2 },
            { clamp255(r2 - dist), clamp255(g2 - dist), clamp255(b2 - dist) }
        };
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
            int pixelIdx = x * 4 + y;
            int msb = (lo >> (31 - pixelIdx)) & 1;
            int lsb = (lo >> (15 - pixelIdx)) & 1;
            int idx = (msb << 1) | lsb;
            rgba[y][x][0] = clamp255(paint[idx][0]);
            rgba[y][x][1] = clamp255(paint[idx][1]);
            rgba[y][x][2] = clamp255(paint[idx][2]);
            rgba[y][x][3] = 255;
        }
        return;
    }

    if (G2c < 0 || G2c > 31) {
        // --- H mode (etcpack: THUMB58H) ---
        // Color0 = bits[57:46], Color1 = bits[45:34], d = bits[34:33]
        int r1_4 = ((src[0] & 0x3) << 2) | ((src[1] >> 6) & 0x3);
        int g1_4 = (src[1] >> 2) & 0xF;
        int b1_4 = ((src[1] & 0x3) << 2) | ((src[2] >> 6) & 0x3);
        int r2_4 = (src[2] >> 2) & 0xF;
        int g2_4 = ((src[2] & 0x3) << 2) | ((src[3] >> 6) & 0x3);
        int b2_4 = (src[3] >> 2) & 0xF;
        int r1 = extend4to8(r1_4), g1 = extend4to8(g1_4), b1 = extend4to8(b1_4);
        int r2 = extend4to8(r2_4), g2 = extend4to8(g2_4), b2 = extend4to8(b2_4);
        int distIdx = (src[3] >> 1) & 0x3;
        int packed0 = (r1_4 << 8) | (g1_4 << 4) | b1_4;
        int packed1 = (r2_4 << 8) | (g2_4 << 4) | b2_4;
        if (packed0 >= packed1) distIdx = (distIdx << 1) | 1;
        else                    distIdx = distIdx << 1;
        int dist = kETC2DistTable[distIdx];
        int paint[4][3] = {
            { clamp255(r1 + dist), clamp255(g1 + dist), clamp255(b1 + dist) },
            { clamp255(r1 - dist), clamp255(g1 - dist), clamp255(b1 - dist) },
            { clamp255(r2 + dist), clamp255(g2 + dist), clamp255(b2 + dist) },
            { clamp255(r2 - dist), clamp255(g2 - dist), clamp255(b2 - dist) }
        };
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
            int pixelIdx = x * 4 + y;
            int msb = (lo >> (31 - pixelIdx)) & 1;
            int lsb = (lo >> (15 - pixelIdx)) & 1;
            int idx = (msb << 1) | lsb;
            rgba[y][x][0] = clamp255(paint[idx][0]);
            rgba[y][x][1] = clamp255(paint[idx][1]);
            rgba[y][x][2] = clamp255(paint[idx][2]);
            rgba[y][x][3] = 255;
        }
        return;
    }

    if (B2c < 0 || B2c > 31) {
        // --- Planar mode (etcpack: Planar57) ---
        // RO=bits[62:57], GO=bits[54:48], BO=bits[44:39]
        // RH=bits[38:33], GH=bits[32:26], BH=bits[25:20]
        // RV=bits[19:14], GV=bits[13:7],  BV=bits[6:1]
        int RO = extend6to8((src[0] >> 1) & 0x3F);
        int GO = extend7to8(((src[0] & 0x1) << 6) | ((src[1] >> 2) & 0x3F));
        int BO = extend6to8(((src[2] & 0x1F) << 1) | ((src[3] >> 7) & 0x1));
        int RH = extend6to8((src[3] >> 1) & 0x3F);
        int GH = extend7to8(((src[3] & 0x1) << 6) | ((src[4] >> 2) & 0x3F));
        int BH = extend6to8(((src[4] & 0x3) << 4) | ((src[5] >> 4) & 0xF));
        int RV = extend6to8(((src[5] & 0xF) << 2) | ((src[6] >> 6) & 0x3));
        int GV = extend7to8(((src[6] & 0x3F) << 1) | ((src[7] >> 7) & 0x1));
        int BV = extend6to8((src[7] >> 1) & 0x3F);
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
            rgba[y][x][0] = clamp255((x * (RH - RO) + y * (RV - RO) + 4 * RO + 2) >> 2);
            rgba[y][x][1] = clamp255((x * (GH - GO) + y * (GV - GO) + 4 * GO + 2) >> 2);
            rgba[y][x][2] = clamp255((x * (BH - BO) + y * (BV - BO) + 4 * BO + 2) >> 2);
            rgba[y][x][3] = 255;
        }
        return;
    }

    // --- Standard differential mode ---
    int r1 = extend5to8(R), g1 = extend5to8(G), b1 = extend5to8(B);
    int r2 = extend5to8(R2c), g2 = extend5to8(G2c), b2 = extend5to8(B2c);
    int tbl1 = (hi >> 5) & 0x7;
    int tbl2 = (hi >> 2) & 0x7;

    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
        int pixelIdx = x * 4 + y;
        int msb = (lo >> (31 - pixelIdx)) & 1;
        int lsb = (lo >> (15 - pixelIdx)) & 1;
        int idx = (msb << 1) | lsb;
        bool sb2 = flipBit ? (y >= 2) : (x >= 2);
        int mod = kETC2ModifierTable[sb2 ? tbl2 : tbl1][idx];
        rgba[y][x][0] = clamp255((sb2 ? r2 : r1) + mod);
        rgba[y][x][1] = clamp255((sb2 ? g2 : g1) + mod);
        rgba[y][x][2] = clamp255((sb2 ? b2 : b1) + mod);
        rgba[y][x][3] = 255;
    }
}

void DecodeEACBlock(const uint8_t *src, uint8_t alpha[4][4]) {
    int base = src[0];
    int multiplier = (src[1] >> 4) & 0xF;
    int tableIdx = src[1] & 0xF;
    if (multiplier == 0) multiplier = 1;

    uint64_t bits = 0;
    for (int i = 2; i < 8; ++i) bits = (bits << 8) | src[i];

    for (int i = 0; i < 16; ++i) {
        int shift = 45 - i * 3;
        int pixIdx = (bits >> shift) & 0x7;
        int val = base + kEACModifierTable[tableIdx][pixIdx] * multiplier;
        int x = i / 4, y = i % 4;
        alpha[y][x] = clamp255(val);
    }
}


// ---- krkrsdl3 适配接口（像素输出到 RGBA 缓冲）----
static void ETC2DecodeBlock(const uint8_t* blk, uint8_t* px, int stridePx)
{
    uint8_t rgba[4][4][4];
    DecodeETC2Block(blk, rgba);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
        {
            uint8_t* o = px + ((size_t)y * stridePx + x) * 4;
            o[0] = rgba[y][x][0];
            o[1] = rgba[y][x][1];
            o[2] = rgba[y][x][2];
            o[3] = rgba[y][x][3];
        }
}

static void EACAlphaDecodeBlock(const uint8_t* blk, uint8_t* alpha16)
{
    uint8_t alpha[4][4];
    DecodeEACBlock(blk, alpha);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            alpha16[y * 4 + x] = alpha[y][x];
}

// KTX1 mip0 软件解码 → RGBA。
// 0x8e8c 是 GL_COMPRESSED_RGBA_BPTC_UNORM_EXT（BC7，16B/块）；
// 0x9274/0x9275 是 ETC2 RGB（8B/块）；0x9278/0x9279 是 ETC2 RGBA/EAC
//（16B/块，alpha 半块在前、color 半块在后）。素材每级 mip 前还带 4B imageSize。
static bool DecodeKtxMip0(const std::vector<uint8_t>& ktx,
                          std::vector<uint8_t>& rgba,
                          int& tw,
                          int& th)
{
    krkrsdl3::Live2DContainer::KTXInfo ki;
    if (!krkrsdl3::Live2DContainer::ParseKTX1(ktx.data(), ktx.size(), ki))
        return false;
    tw = (int)ki.pixelWidth;
    th = (int)ki.pixelHeight;
    if (tw <= 0 || th <= 0)
        return false;

    // KTX1 体布局（Khronos）：对每个 mip，先 4 字节 imageSize（LE），随后该 mip
    // 数据（压缩格式按 4 字节对齐）。ETC2 RGB 每块 8B；BC7/ETC2 RGBA 每块 16B。
    // mip 级数取头部声明值（本素材 mips=2）。
    const int mipLevels = (int)ki.mipLevels;
    auto mipChainSize = [tw, th, mipLevels](size_t blockBytes, bool withPrefix) -> size_t {
        size_t total = 0;
        int mw = tw, mh = th;
        for (int m = 0; m < mipLevels; ++m)
        {
            total += (size_t)((mw + 3) / 4) * ((mh + 3) / 4) * blockBytes;
            if (withPrefix)
                total += 4;
            mw = std::max(1, mw / 2);
            mh = std::max(1, mh / 2);
        }
        return total;
    };

    enum class BlockFormat
    {
        Etc2Rgb,
        Etc2Rgba,
        Bc7Rgba,
    };
    const size_t body = ki.texBodySize;
    const bool declaredBptc = (ki.internalFormat == 0x8e8cu);
    const bool declaredRGBA = (ki.internalFormat == 0x9278u || ki.internalFormat == 0x9279u);
    BlockFormat format = declaredBptc ? BlockFormat::Bc7Rgba
                                      : (declaredRGBA ? BlockFormat::Etc2Rgba
                                                      : BlockFormat::Etc2Rgb);
    bool hasAlpha = format != BlockFormat::Etc2Rgb;
    size_t blockBytes = format == BlockFormat::Etc2Rgb ? 8 : 16;
    bool withPrefix = false;
    bool dualRgb8 = false;
    if (body == mipChainSize(blockBytes, false))
    {
        withPrefix = false; // 纯 mip 链（多数 KTX 写法）
    }
    else if (body == mipChainSize(blockBytes, true))
    {
        withPrefix = true; // 每 mip 带 imageSize 前缀
    }
    else if (!declaredBptc && !declaredRGBA && body == mipChainSize(16, true))
    {
        // 仅对未知/错误头部允许按体积回退为 ETC2 RGBA；0x8e8c 已由头部确定为 BC7。
        format = BlockFormat::Etc2Rgba;
        hasAlpha = true;
        blockBytes = 16;
        withPrefix = true;
    }
    else if (!declaredBptc && !declaredRGBA && body == mipChainSize(16, false))
    {
        format = BlockFormat::Etc2Rgba;
        hasAlpha = true;
        blockBytes = 16;
        withPrefix = false;
    }
    else if (!declaredBptc && !declaredRGBA &&
             body == 4 + mipChainSize(8, false) + 4 + mipChainSize(8, false))
    {
        // 双 RGB8 链：按第一条链解码（mip0 数据从 +4 开始，8B/块）
        hasAlpha = false;
        blockBytes = 8;
        withPrefix = true;
        dualRgb8 = true;
    }
    const char* formatName = format == BlockFormat::Bc7Rgba
                                 ? "bc7"
                                 : (format == BlockFormat::Etc2Rgba ? "etc2-rgba" : "etc2-rgb");
    LIVE2D_LOG("  ktx mip0 decode fmt=0x%x type=%s %dx%d alpha=%d blockBytes=%zu prefix=%d "
               "dualRgb8=%d body=%zu",
               ki.internalFormat, formatName, tw, th, (int)hasAlpha, blockBytes, (int)withPrefix,
               (int)dualRgb8, body);

    rgba.assign((size_t)tw * th * 4, 0);
    const uint8_t* base = ktx.data() + ki.texBodyOffset;
    const uint8_t* p = base + (withPrefix ? 4 : 0); // mip0 数据起点
    for (int by = 0; by < th / 4; ++by)
        for (int bx = 0; bx < tw / 4; ++bx)
        {
            uint8_t* o = rgba.data() + ((size_t)by * 4 * tw + bx * 4) * 4;
            if (format == BlockFormat::Bc7Rgba)
            {
                BC7DecodeBlockToTexture(p, o, tw);
            }
            else if (format == BlockFormat::Etc2Rgba)
            {
                uint8_t alpha[16];
                EACAlphaDecodeBlock(p, alpha);
                ETC2DecodeBlock(p + 8, o, tw);
                for (int i = 0; i < 16; ++i)
                    o[i * 4 + 3] = alpha[i];
            }
            else
            {
                ETC2DecodeBlock(p, o, tw); // RGB8：无 alpha 半块
            }
            p += blockBytes;
        }
    return true;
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
    const uint32_t crc2 = (data && size) ? crc32(crc, (const Bytef*)data, (uInt)size) : crc;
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
bool Live2DBridgeRecentlyActive();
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
// 窗口尺寸（overlay 钩子传入；硬件后端的 DrawWindowTexture 需要归一化坐标）
static int g_winW = 0, g_winH = 0;
// 软件后端的叠加贴图（target 内容回读上传；GPU 路径直接用 target 纹理）
static void* g_overlayTex = nullptr;
static int g_overlayTexW = 0, g_overlayTexH = 0;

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
    // 画布映射：模型单位 → 目标像素。以 csmReadCanvasInfo 的画布像素尺寸与原点为准
    // （origin 通常为画布中心），按目标/画布 的像素比缩放；不能按顶点包围盒铺满
    // （该模型顶点包围盒比画布大 24%/49%，会导致比例与位置双错）。
    struct CanvasMap
    {
        float originX = 0, originY = 0; // 画布原点在目标像素中的位置
        float scaleX = 1, scaleY = 1;   // 单位 → 目标像素
        int w = 0, h = 0;               // 目标尺寸

        void Vertex(const float* v, float& px, float& py) const
        {
            px = originX + v[0] * scaleX;
            py = originY - v[1] * scaleY; // 模型 y 向上，画布 y 向下
        }
    };

    static CanvasMap MakeCanvasMap(const krkrsdl3::Live2DModelCore& core, int w, int h)
    {
        CanvasMap m;
        m.w = w;
        m.h = h;
        const float canvasW = core.GetCanvasWidth();
        const float canvasH = core.GetCanvasHeight();
        const float ppu = core.GetPixelsPerUnit();
        if (canvasW > 0.0f && canvasH > 0.0f && ppu > 0.0f)
        {
            const float sx = (float)w / canvasW; // 目标像素 / 画布像素
            const float sy = (float)h / canvasH;
            m.scaleX = ppu * sx;
            m.scaleY = ppu * sy;
            m.originX = core.GetCanvasOriginX() * sx;
            m.originY = core.GetCanvasOriginY() * sy;
        }
        return m;
    }

    static bool DrawDrawableMesh(krkrsdl3::iTVPRenderBackend* rb,
                                 const krkrsdl3::Live2DModelCore& core,
                                 const std::vector<void*>& textures,
                                 int d,
                                 const CanvasMap& cm,
                                 std::vector<float>& inter,
                                 float opacityOverride = -1.0f,
                                 int blendOverride = -1,
                                 bool useMultiplyColor = true,
                                 bool allowInvisible = false)
    {
        const int vc = core.GetDrawableVertexCount(d);
        const int ic = core.GetDrawableIndexCount(d);
        const int ti = core.GetDrawableTextureIndex(d);
        if (!rb || (!allowInvisible && !core.IsDrawableVisible(d)) || vc < 3 || ic < 3 ||
            ti < 0 || ti >= (int)textures.size() || !textures[ti])
            return false;
        const float* v = core.GetDrawableVertexPositions(d);
        const float* uv = core.GetDrawableVertexUvs(d);
        const unsigned short* indices = core.GetDrawableIndices(d);
        if (!v || !uv || !indices)
            return false;
        const int w = cm.w, h = cm.h;
        inter.clear();
        inter.reserve((size_t)vc * 4);
        for (int i = 0; i < vc; ++i)
        {
            float px = 0, py = 0;
            cm.Vertex(v + i * 2, px, py);
            inter.push_back(px / w * 2.0f - 1.0f);
            inter.push_back(1.0f - py / h * 2.0f);
            inter.push_back(uv[i * 2]);
            inter.push_back(1.0f - uv[i * 2 + 1]);
        }
        const int bm = blendOverride >= 0 ? blendOverride : core.GetDrawableBlendMode(d);
        // Cubism blend mode: 0=Normal 1=Additive 2=Multiplicative → 预乘混合码
        int gm = krkrsdl3::iTVPRenderBackend::MBC_PMA_NORMAL;
        if (bm == 1)
            gm = krkrsdl3::iTVPRenderBackend::MBC_PMA_ADD;
        else if (bm == 2)
            gm = krkrsdl3::iTVPRenderBackend::MBC_PMA_MUL;
        rb->SetBlendMode(gm);
        float mod[4] = {1, 1, 1, 1};
        if (useMultiplyColor)
            if (const float* mc = core.GetDrawableMultiplyColors(d))
                std::memcpy(mod, mc, sizeof(mod));
        rb->DrawMesh(inter.data(), vc, indices, ic, textures[ti],
                     opacityOverride >= 0.0f ? opacityOverride : core.GetDrawableOpacity(d), mod);
        return true;
    }

    // userdata3.json 标为 "mosaic" 的网格：atlas 里只是纯色占位（本模型 ArtMesh417
    // 为纯绿），真正的马赛克效果要靠像素化着色器实现。这里直接跳过不画，
    // 否则会在阴茎/腹股沟处出现绿色色块。
    static bool IsMosaicPlaceholder(const Live2DModel* self, const krkrsdl3::Live2DModelCore& core,
                                    int d)
    {
        if (!self || self->mosaicDrawables_.empty())
            return false;
        const char* id = core.GetDrawableId(d);
        if (!id)
            return false;
        for (const auto& m : self->mosaicDrawables_)
            if (m == id)
                return true;
        return false;
    }

    // 遮罩缓冲（alpha）：清 0 → 画遮罩 drawable（alpha over）。
    // maskTarget 由调用方按帧复用（避免每个 drawable 都建 1920×1080 target）；
    // 完成后把绘制目标切回 drawTarget 并绑定遮罩。
    static bool BuildDrawableMask(krkrsdl3::iTVPRenderBackend* rb,
                                  const krkrsdl3::Live2DModelCore& core,
                                  const std::vector<void*>& textures,
                                  int d,
                                  void* drawTarget,
                                  void* maskTarget,
                                  const CanvasMap& cm,
                                  std::vector<float>& inter)
    {
        const int maskCount = core.GetDrawableMaskCount(d);
        const int* masks = core.GetDrawableMasks(d);
        if (!rb || !drawTarget || !maskTarget || maskCount <= 0 || !masks)
            return false;
        rb->SetTarget(maskTarget);
        rb->SetMask(nullptr);
        rb->SetMaskInverted(false);
        rb->ClearTarget(true);
        for (int i = 0; i < maskCount; ++i)
        {
            const int maskDrawable = masks[i];
            if (maskDrawable >= 0 && maskDrawable < core.GetDrawableCount())
                DrawDrawableMesh(rb, core, textures, maskDrawable, cm, inter, 1.0f, 0, false,
                                 true);
        }
        rb->SetTarget(drawTarget);
        rb->SetMask(maskTarget);
        return true;
    }

    // Phase 3：把模型 drawable 渲染到离屏 target 并存 PNG（验证渲染管线）
    static void DebugRenderPng(Live2DModel* self)
    {
        if (!self)
            return;
        // 诊断渲染会临时套用一条动作采样；它**必须**在结束时把参数原样还回去，
        // 否则会把游戏当前设置的参数值覆盖成该动作的采样值（例如把舌开关
        // Param62 永久置 1），后续每帧都拿着被污染的状态渲染。
        std::vector<float> savedParams;
        if (!self->motionData_.empty())
        {
            const int pc = self->core_.GetParameterCount();
            savedParams.resize((size_t)std::max(0, pc));
            for (int i = 0; i < pc; ++i)
                savedParams[(size_t)i] = self->core_.GetParameterValue(i);
            const size_t debugMotionIndex = self->motionData_.size() > 2 ? 2 : 0;
            const auto& motion = self->motionData_[debugMotionIndex];
            ApplyMotion(self->core_, motion, motion.duration * 0.5f);
            LIVE2D_LOG("  debug motion=%zu t=%.3f curves=%zu", debugMotionIndex,
                       motion.duration * 0.5f, motion.curves.size());
        }
        else
        {
            self->core_.Update(); // 先按当前参数重算（opacity/顶点）；缺失则不画
        }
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
        int dbgTexIdx = 0;
        for (const auto& ktx : self->ktxTextures_)
        {
            void* t = nullptr;
            std::vector<uint8_t> rgba;
            int tw = 0, th = 0;
            if (DecodeKtxMip0(ktx, rgba, tw, th))
            {
                // 一次性诊断：缩采样落盘纹理解码结果（确认纹理内容后移除）
                {
                    if (tw > 0 && dbgTexIdx < 4)
                    {
                        const int dw = 512, dh = 512;
                        std::vector<uint8_t> small((size_t)dw * dh * 4);
                        for (int y = 0; y < dh; ++y)
                            for (int x = 0; x < dw; ++x)
                            {
                                const int sx = x * tw / dw, sy = y * th / dh;
                                memcpy(&small[(size_t)(y * dw + x) * 4],
                                       &rgba[((size_t)sy * tw + sx) * 4], 4);
                            }
                        char path[160];
                        snprintf(path, sizeof(path),
                                 "/storage/emulated/0/galgame/yanyun6krkr/savedata/l2dtex_%d.png",
                                 dbgTexIdx);
                        SaveRGBA_Png(path, dw * 4, dw, dh, small.data());
                        LIVE2D_LOG("  texture dump idx=%d -> %s", dbgTexIdx, path);
                        // 原始分辨率区域 dump（分析块内像素序）：texture_00 左上 512²
                        if (dbgTexIdx == 0 && tw >= 512 && th >= 512)
                        {
                            std::vector<uint8_t> region((size_t)512 * 512 * 4);
                            for (int y = 0; y < 512; ++y)
                                memcpy(&region[(size_t)y * 512 * 4],
                                       &rgba[(size_t)y * tw * 4], 512 * 4);
                            SaveRGBA_Png(
                                "/storage/emulated/0/galgame/yanyun6krkr/savedata/"
                                "l2draw_0.png",
                                512 * 4, 512, 512, region.data());
                            LIVE2D_LOG("  raw region dump -> l2draw_0.png");
                        }
                    }
                }
                t = rb->CreateTexture(tw, th);
                if (t)
                    rb->UpdateTexture(t, rgba.data(), tw, th, tw * 4);
            }
            textures.push_back(t);
            ++dbgTexIdx;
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

        // 3) 画布映射（与实机渲染一致；不再用顶点包围盒铺满）
        const int dc = self->core_.GetDrawableCount();
        const CanvasMap cm = MakeCanvasMap(self->core_, w, h);
        LIVE2D_LOG("  canvas map origin=(%.0f,%.0f) scale=(%.1f,%.1f) target=%dx%d", cm.originX,
                   cm.originY, cm.scaleX, cm.scaleY, w, h);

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
        size_t masked = 0;
        rb->SetMask(nullptr);
        // 遮罩缓冲按帧复用一个 target（避免每个带遮罩 drawable 都新建 1920×1080 target）
        void* maskTarget = rb->CreateTarget(w, h);
        for (int d : order)
        {
            const float op = self->core_.GetDrawableOpacity(d);
            const int vc = self->core_.GetDrawableVertexCount(d);
            const int ic = self->core_.GetDrawableIndexCount(d);
            if (!self->core_.IsDrawableVisible(d) || op <= 0.001f || vc < 3 || ic < 3)
                continue;
            const int ti = self->core_.GetDrawableTextureIndex(d);
            if (ti < 0 || ti >= (int)textures.size() || !textures[ti])
                continue;
            if (IsMosaicPlaceholder(self, self->core_, d))
                continue; // 马赛克占位网格（纯色），交给像素化着色器，不在此绘制
            ++drew;
            const bool hasMask =
                BuildDrawableMask(rb, self->core_, textures, d, target, maskTarget, cm, inter);
            if (hasMask)
                ++masked;
            // csmIsInvertedMask：遮罩语义取反。**必须按模型数据设置**——
            // 本模型标了反向的正是被普通遮罩整块挡住的那些 drawable：
            //   舌 d147/148/149(Part33) d153/156/157/158(Part65)
            //   阴茎 d251(Part120 ●ちん) d280(Part122) 眼 d176/177(Part67)
            // 实测 d280 的画布面积 0% 落在普通遮罩内（= 100% 落在反向区内），
            // 之前一律按正向处理，正好把它们全部裁掉（舌/阴茎消失的真因）。
            rb->SetMaskInverted(hasMask && self->core_.IsDrawableInvertedMask(d));
            DrawDrawableMesh(rb, self->core_, textures, d, cm, inter, op);
            rb->SetMaskInverted(false);
            if (hasMask)
                rb->SetMask(nullptr);
        }
        rb->SetMask(nullptr);
        rb->SetMaskInverted(false);
        if (maskTarget)
            rb->DestroyTarget(maskTarget);
        LIVE2D_LOG("  masks: drawables=%zu masked=%zu", drew, masked);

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
        // 还原诊断前保存的参数，并据此重算几何（否则游戏设置的参数会被
        // 本次诊断采样的动作值覆盖，画面从下一帧起就是错的）。
        if (!savedParams.empty())
        {
            const int pc = self->core_.GetParameterCount();
            for (int i = 0; i < pc && i < (int)savedParams.size(); ++i)
                self->core_.SetParameterValue(i, savedParams[(size_t)i]);
            self->core_.Update();
        }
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
    // 由 (group, motion) 求 motionData_ 的平铺下标（motionData_ 按 motions_ 顺序展开）
    static int FlatMotionIndex(Live2DModel* s, int gi, int mi)
    {
        int idx = mi;
        for (int g = 0; g < gi && g < (int)s->motions_.size(); ++g)
            idx += (int)s->motions_[g].second.size();
        return idx;
    }
    // 归一化动作名：去掉前导 '.'（游戏 loadImages 对无名分组会拼出 ".mv041_01"）
    static std::string NormalizeMotionName(const std::string& n)
    {
        size_t b = 0;
        while (b < n.size() && (n[b] == '.' || n[b] == ' '))
            ++b;
        return n.substr(b);
    }
    // 分组名归一化："main"（游戏的叫法）与 model3.json 里的空分组名等价。
    static bool GroupNameMatches(const std::string& model3Group, const std::string& wanted)
    {
        if (wanted.empty())
            return true; // 未指定分组：任意分组都算命中
        if (model3Group == wanted)
            return true;
        const bool wantedIsMain = (wanted == "main" || wanted == "Main");
        const bool groupIsMain = model3Group.empty() || model3Group == "main" ||
                                 model3Group == "Main";
        return wantedIsMain && groupIsMain;
    }
    // 在指定分组内按动作名（去扩展名）查找；group 为空表示不限分组。
    static bool FindMotionInGroup(Live2DModel* s, const std::string& group,
                                  const std::string& rawName, int& giOut, int& miOut)
    {
        const std::string name = NormalizeMotionName(rawName);
        if (name.empty())
            return false;
        for (size_t g = 0; g < s->motions_.size(); ++g)
        {
            if (!GroupNameMatches(s->motions_[g].first, group))
                continue;
            for (size_t m = 0; m < s->motions_[g].second.size(); ++m)
            {
                if (MotionBaseName(s->motions_[g].second[m]) == name)
                {
                    giOut = (int)g;
                    miOut = (int)m;
                    return true;
                }
            }
        }
        return false;
    }
    // 游戏调用形态（Live2DBase._startMotion，obj#20）：
    //   Live2DModel.startMotion(groupName, motionName, loop, fadeIn, fadeOut)
    //     arg0 形如 "main"（= model3 的空分组）或 "main.mv041_01r1"；
    //     arg1 是动作名（arg0 带点时 arg1 为 void）。
    // 为稳妥起见对 (group, motion) / (motion, group) 两种顺序都试一次。
    static tjs_error startMotionCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (s)
        {
            std::string a0, a1, a0raw, a1raw;
            bool a0str = false, a1str = false;
            for (tjs_int i = 0; i < n && i < 5; ++i)
            {
                if (!p || !p[i] || p[i]->Type() == tvtVoid)
                    continue;
                const bool isStr = p[i]->Type() == tvtString;
                const std::string sv =
                    isStr ? ttstr(p[i]->AsStringNoAddRef()).AsStdString() : std::string();
                if (i == 0)
                {
                    a0str = isStr;
                    a0 = sv;
                    a0raw = sv;
                }
                else if (i == 1)
                {
                    a1str = isStr;
                    a1 = sv;
                    a1raw = sv;
                }
                LIVE2D_LOG("Live2DModel.startMotion id=%d p[%d] %s%s", s->modelId_, (int)i,
                           isStr ? "\"" : (p[i]->Type() == tvtInteger ? "int " : "real "),
                           isStr ? (sv + "\"").c_str()
                                 : std::to_string(p[i]->Type() == tvtInteger
                                                      ? (long long)p[i]->AsInteger()
                                                      : (double)p[i]->AsReal())
                                       .c_str());
            }
            // "main.mv041_01r1" 形式：拆成 group + motion
            std::string grp, mot;
            if (a0str)
            {
                const size_t dot = a0.find('.');
                if (dot != std::string::npos && dot > 0)
                {
                    grp = a0.substr(0, dot);
                    mot = a0.substr(dot + 1);
                }
                else if (a0 == "main" || a0 == "Main")
                {
                    grp = a0; // 显式分组名，动作名在 arg1
                    mot = a1str ? a1 : std::string();
                }
                else
                {
                    mot = a0; // 只给了动作名
                    grp = a1str ? a1 : std::string();
                }
            }
            int gi = -1, mi = -1;
            bool found = false;
            if (!mot.empty())
                found = FindMotionInGroup(s, grp, mot, gi, mi);
            // 顺序兜底：(motion, group) 反着传也认
            if (!found && a0str && a1str && !a0.empty())
                found = FindMotionInGroup(s, a0, a1, gi, mi);
            if (!found && a0str && !a0.empty() && !a1str)
                found = FindMotionInGroup(s, std::string(), a0, gi, mi);
            if (found)
            {
                s->playingGroup_ = gi;
                s->playingMotion_ = mi;
                s->PlayMotionAt(FlatMotionIndex(s, gi, mi));
                LIVE2D_LOG("  -> playing group=%d(%s) motion=%d name=%s", gi,
                           s->motions_[gi].first.c_str(), mi,
                           MotionBaseName(s->motions_[gi].second[mi]).c_str());
            }
            else if (a0str && (a0 == "Idle" || a0 == "idle"))
            {
                // 待机请求：本模型无 idle 动作，保留当前播放
                LIVE2D_LOG("  -> (idle requested; keep current)");
            }
            else
            {
                s->playingGroup_ = -1;
                s->playingMotion_ = -1;
                LIVE2D_LOG("  -> (unresolved \"%s\" / \"%s\"; keep default)", a0raw.c_str(),
                           a1raw.c_str());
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
    // "关键参数"逐次日志：这些参数决定舌/性器/精液等要素是否出现，而全局日志
    // 是节流的（首 20 次 + 每 200 次），正好会把剧情中途的赋值全部盖掉。
    // 只在其值真的发生变化时打印，避免每帧刷屏。
    static void LogKeyParameter(Live2DModel* s, int idx, const char* how, float val)
    {
        // 场景变量 → cdi3 名 的对应：$勃起/Param53、$舌1/Param44、$舌2/Param45、
        // $男/Param43、$男脚/Param41、$精液2/Param52、$母乳2/Param64、
        // $0~$3/Param60~63（其中 $1/$2 控制舌部网格的不透明度：Param61→Part65、
        // Param62→Part33）。舌/性器能否出现取决于这些值是否被剧情推到非零。
        static const char* kKeys[] = {"勃起",   "勃起後精液", "舌1",       "舌2",       "男",
                                      "男脚",   "精液2",      "母乳2",     "口　変形",  "口　開閉",
                                      "上半身上下", "前後",  "尻上下",    "挿入",      "0",
                                      "1",      "2",          "3",         nullptr};
        if (!s || idx < 0)
            return;
        const char* id = s->core_.GetParameterId(idx);
        if (!id)
            return;
        std::string name = id;
        if (const std::string* dn = s->displayNames_.FindParameter(id))
            if (!dn->empty())
                name = *dn;
        bool key = false;
        for (int i = 0; kKeys[i]; ++i)
            if (name == kKeys[i] || id == std::string(kKeys[i]))
                key = true;
        if (!key)
            return;
        struct Slot
        {
            float last = -999.0f;
        };
        static std::vector<Slot> slots;
        if ((int)slots.size() < s->core_.GetParameterCount())
            slots.resize(s->core_.GetParameterCount());
        Slot& slot = slots[idx];
        if (std::fabs(slot.last - val) < 0.005f)
            return;
        slot.last = val;
        LIVE2D_LOG("Live2DModel.KEY %s (%s) = %.3f [%s]", name.c_str(), id, val, how);
    }
    static tjs_error setParamValueCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (s && n > 1 && p && p[0] && p[1])
        {
            const int idx = (tjs_int)p[0]->AsInteger();
            const float val = (float)p[1]->AsReal();
            s->core_.SetParameterValue(idx, val);
            LogKeyParameter(s, idx, "idx", val);
            // 节流诊断：游戏是否通过参数驱动画面（舌/性器等由参数控制）
            static int c = 0;
            if (++c <= 20 || c % 200 == 0)
                LIVE2D_LOG("Live2DModel.setParameterValue idx=%d (%s) = %.3f (#%d)", idx,
                           s->core_.GetParameterId(idx), val, c);
        }
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    // 按参数名查找下标：先比 cdi3 显示名（游戏用这个），再回落 moc3 Id。
    static int FindParameterByName(Live2DModel* s, const std::string& name)
    {
        if (!s)
            return -1;
        // 先按 Id 精确匹配（含 Param53 这类内部名）
        const int pc = s->core_.GetParameterCount();
        for (int i = 0; i < pc; ++i)
            if (const char* pid = s->core_.GetParameterId(i))
                if (name == pid)
                    return i;
        // 再按 cdi3 显示名（勃起/舌1/もみ手…）匹配
        for (int i = 0; i < pc; ++i)
        {
            const char* pid = s->core_.GetParameterId(i);
            if (!pid)
                continue;
            if (const std::string* dn = s->displayNames_.FindParameter(pid))
                if (!dn->empty() && name == *dn)
                    return i;
        }
        return -1;
    }
    // 按参数名设置（游戏用 cdi3 显示名，如 $勃起 → setParameterValue("勃起", v)）
    static tjs_error setParamByNameCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (s && n > 1 && p && p[0] && p[1] && p[0]->Type() == tvtString)
        {
            const std::string name = ttstr(p[0]->AsStringNoAddRef()).AsStdString();
            const float val = (float)p[1]->AsReal();
            const int idx = FindParameterByName(s, name);
            if (idx >= 0)
            {
                s->core_.SetParameterValue(idx, val);
                LogKeyParameter(s, idx, name.c_str(), val);
                static int c = 0;
                if (++c <= 20 || c % 200 == 0)
                    LIVE2D_LOG("Live2DModel.setParameterValue(name) %s(idx=%d,%s) = %.3f (#%d)",
                               name.c_str(), idx, s->core_.GetParameterId(idx), val, c);
            }
            else
            {
                static int miss = 0;
                if (++miss <= 20)
                    LIVE2D_LOG("Live2DModel.setParameterValue(name) %s -> NOT FOUND",
                               name.c_str());
            }
        }
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    // getParameterValue(name|index)：脚本按名读回当前值（_getOptions 用）
    static tjs_error paramValueDispatchCb(tTJSVariant* r, tjs_int n, tTJSVariant** p,
                                          Live2DModel* s)
    {
        float out = 0.0f;
        if (s && n > 0 && p && p[0])
        {
            if (p[0]->Type() == tvtString)
            {
                const int idx = FindParameterByName(
                    s, ttstr(p[0]->AsStringNoAddRef()).AsStdString());
                if (idx >= 0)
                    out = s->core_.GetParameterValue(idx);
            }
            else
            {
                out = s->core_.GetParameterValue((tjs_int)p[0]->AsInteger());
            }
        }
        if (r)
            *r = (tjs_real)out;
        return TJS_S_OK;
    }
    // 参数既可能按下标也可能按 id 名称传入，统一分发
    static tjs_error setParamDispatchCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (s && n > 1 && p && p[0] && p[1])
        {
            if (p[0]->Type() == tvtString)
                return setParamByNameCb(r, n, p, s);
            return setParamValueCb(r, n, p, s);
        }
        if (r)
            *r = true;
        return TJS_S_OK;
    }

    static void SetDictString(iTJSDispatch2* obj, const tjs_char* key, const std::string& v)
    {
        ttstr t(v);
        tTJSVariant var(t);
        obj->PropSet(TJS_MEMBERENSURE, key, nullptr, &var, obj);
    }
    static void SetDictReal(iTJSDispatch2* obj, const tjs_char* key, double v)
    {
        tTJSVariant var((tjs_real)v);
        obj->PropSet(TJS_MEMBERENSURE, key, nullptr, &var, obj);
    }
    // getParameterInfo(i)：返回 {id, name, default, min, max}。
    //   - id = moc3 的参数 Id（Param53），name = cdi3 的显示名（勃起）；
    //   - 两个字段**必须是字符串**：脚本紧接着调用 info.id.toLowerCase() /
    //     info.name.toLowerCase()，返回非字符串会在 loadImages 里抛异常，
    //     整段初始化中断 → 模型永不 show/render（这正是"capture 零调用"的原因）；
    //   - default 供 resetVariables() 复位（脚本读 _parameters[i].default）；
    //   - 游戏以 name 作为 _parameterMap 的键，scene 的 `$勃起` 就是靠它命中。
    static tjs_error paramInfoCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (!r)
            return TJS_S_OK;
        iTJSDispatch2* obj = TJSCreateDictionaryObject();
        tTJSVariant vobj(obj, obj);
        const int idx = (s && n > 0 && p && p[0]) ? (tjs_int)p[0]->AsInteger() : -1;
        const char* id = (s && idx >= 0) ? s->core_.GetParameterId(idx) : nullptr;
        const std::string ids = id ? id : "";
        std::string name = ids;
        if (s && idx >= 0)
        {
            if (const std::string* dn = s->displayNames_.FindParameter(ids))
                if (!dn->empty())
                    name = *dn;
        }
        SetDictString(obj, TJS_N("id"), ids);
        SetDictString(obj, TJS_N("name"), name);
        SetDictReal(obj, TJS_N("default"), s && idx >= 0 ? s->core_.GetParameterDefault(idx) : 0.0);
        SetDictReal(obj, TJS_N("min"), s && idx >= 0 ? s->core_.GetParameterMin(idx) : 0.0);
        SetDictReal(obj, TJS_N("max"), s && idx >= 0 ? s->core_.GetParameterMax(idx) : 0.0);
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
        const int idx = (s && n > 0 && p && p[0]) ? (tjs_int)p[0]->AsInteger() : -1;
        const char* id = (s && idx >= 0) ? s->core_.GetPartId(idx) : nullptr;
        const std::string ids = id ? id : "";
        std::string name = ids;
        if (s && idx >= 0)
        {
            if (const std::string* dn = s->displayNames_.FindPart(ids))
                if (!dn->empty())
                    name = *dn;
        }
        SetDictString(obj, TJS_N("id"), ids);
        SetDictString(obj, TJS_N("name"), name);
        *r = vobj;
        obj->Release();
        return TJS_S_OK;
    }
    // 按部件名查找下标：先比 moc3 Id（Part85），再比 cdi3 显示名（●舌）。
    static int FindPartByName(Live2DModel* s, const std::string& name)
    {
        if (!s)
            return -1;
        const int pc = s->core_.GetPartCount();
        for (int i = 0; i < pc; ++i)
            if (const char* pid = s->core_.GetPartId(i))
                if (name == pid)
                    return i;
        for (int i = 0; i < pc; ++i)
        {
            const char* pid = s->core_.GetPartId(i);
            if (!pid)
                continue;
            if (const std::string* dn = s->displayNames_.FindPart(pid))
                if (!dn->empty() && name == *dn)
                    return i;
        }
        return -1;
    }
    // 部件引用（下标或名字）→ 部件下标。
    // 游戏两个方向都用：Live2DBase.setPart 先查 _partMap 得到**下标**再调
    // setPartValue(idx, v)；而外部配置里也可能直接写部件名。两种都要认，
    // 只认字符串会让游戏传下标时静默失效（部件永远不显示）。
    static int ResolvePartIndex(Live2DModel* s, const tTJSVariant* arg)
    {
        if (!s || !arg)
            return -1;
        if (arg->Type() == tvtString)
        {
            const std::string name = ttstr(arg->AsStringNoAddRef()).AsStdString();
            // 先按名字匹配：本模型的 cdi3 部件名里就有 "1"/"2"/"3"（Part50/48/49），
            // 若先当数字解释会命中错误部件——游戏按名传参时给的正是这些名字。
            const int byName = FindPartByName(s, name);
            if (byName >= 0)
                return byName;
            // 名字匹配不上再当数字下标（下标通常以 int 传入，这里是兜底）
            if (!name.empty() && name.find_first_not_of("0123456789") == std::string::npos)
            {
                const int idx = std::atoi(name.c_str());
                if (idx >= 0 && idx < s->core_.GetPartCount())
                    return idx;
            }
            return -1;
        }
        const int idx = (tjs_int)arg->AsInteger();
        if (idx >= 0 && idx < s->core_.GetPartCount())
            return idx;
        return -1;
    }
    // setPart / setPartValue：参数既可能是部件名，也可能是部件下标
    static tjs_error setPartValueCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        if (s && n > 1 && p && p[0] && p[1])
        {
            const float v = (float)p[1]->AsReal();
            const int idx = ResolvePartIndex(s, p[0]);
            if (idx >= 0)
            {
                s->core_.SetPartOpacity(idx, v);
                static int c = 0;
                if (++c <= 20 || c % 200 == 0)
                    LIVE2D_LOG("Live2DModel.setPartValue idx=%d(%s) = %.3f (#%d)", idx,
                               s->core_.GetPartId(idx), v, c);
            }
            else
            {
                static int miss = 0;
                if (++miss <= 20)
                    LIVE2D_LOG("Live2DModel.setPartValue %s -> NOT FOUND",
                               p[0]->Type() == tvtString
                                   ? ttstr(p[0]->AsStringNoAddRef()).AsStdString().c_str()
                                   : "(int)");
            }
        }
        if (r)
            *r = true;
        return TJS_S_OK;
    }
    // getPartValue(idx|name) → 当前部件不透明度
    static tjs_error getPartValueCb(tTJSVariant* r, tjs_int n, tTJSVariant** p, Live2DModel* s)
    {
        float out = 0.0f;
        if (s && n > 0 && p && p[0])
        {
            const int idx = ResolvePartIndex(s, p[0]);
            if (idx >= 0)
                out = s->core_.GetPartOpacity(idx);
        }
        if (r)
            *r = (tjs_real)out;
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
        // 游戏驱动链路的落点：AffineSourceLive2D.drawAffine / drawAffineGLES 在
        // glesCapture 回调里调用 device.beginScene + model.render。这里把模型画进
        // 插件的离屏合成 target，随后由 krkrgles 桥（capture/copyLayer）回填到
        // 游戏的 KAG 图层。
        if (self)
        {
#if defined(__aarch64__)
            self->RetainAsActive();
            CompositeToScreen(self);
            // 这是"当前处于动态 CG 场景"最可靠的信号：只有动态 CG 的绘制分支会
            // 调用 model.render()（合成器据此决定 underlay 叠加与场景合成方式）。
            krkrsdl3::g_l2dActiveTick = (uint64_t)TVPGetRoughTickCount();
            static int renderLog = 0;
            if (++renderLog <= 3 || renderLog % 600 == 0)
                LIVE2D_LOG("Live2DModel.render id=%d (#%d)", self->modelId_, renderLog);
#endif
        }
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
    static tjs_error showCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel* self)
    {
        if (self)
            LIVE2D_LOG("Live2DModel.show id=%d", self->modelId_);
        // 游戏显示模型时置为当前活动模型；由插件侧常驻（AddRef），
        // 避免脚本变量被 GC 后模型对象析构 → 每帧只能推静态缓存帧。
        if (self)
            self->RetainAsActive();
        SetIntResult(result, 1);
        return TJS_S_OK;
    }
    static tjs_error hideCb(tTJSVariant* result, tjs_int, tTJSVariant**, Live2DModel* self)
    {
        if (self)
        {
            LIVE2D_LOG("Live2DModel.hide id=%d", self->modelId_);
            // 隐藏后不再参与每帧合成（活动指针清空，缓存帧兜底）
            if (g_activeLive2D == self)
                g_activeLive2D = nullptr;
        }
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
    // 带 objthis 的 load：把 native 实例标记为 sticky（GC 不销毁），再走原逻辑。
    // 游戏从不调用模型的 render/progress/show，只靠每帧 makeCurrent 驱动渲染；
    // 若脚本变量被 GC，模型对象随之析构（每帧只能推 load 时缓存的静态帧，画面不动）。
    static tjs_error loadRetainCb(tTJSVariant* result, tjs_int numparams, tTJSVariant** param,
                                  iTJSDispatch2* objthis)
    {
        Live2DModel* self = nullptr;
        if (objthis)
        {
            if (auto* adp = ncbInstanceAdaptor<Live2DModel>::GetAdaptor(objthis))
            {
                adp->setSticky(); // 由插件托管生命周期，GC 不销毁本实例
                self = ncbInstanceAdaptor<Live2DModel>::GetNativeInstance(objthis);
            }
        }
        // sticky 实例不会被 GC 释放：换场景加载新模型时回收上一个（其 TJS 对象已不可达，
        // 不会再有引用），避免 GPU 纹理/离屏目标随每次切换累积泄漏。
        if (self && g_activeLive2D && g_activeLive2D != self)
            delete g_activeLive2D;
        return loadCb(result, numparams, param, self);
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
                // 一次性导出 motion3.json，确认动态 CG 是否依赖参数动画组装画面。
                {
                    static bool motionDumped = false;
                    if (!motionDumped)
                    {
                        motionDumped = true;
                        int motionIndex = 0;
                        for (const auto& entry : c.entries)
                        {
                            const std::string& name = entry.first;
                            if (name.size() < 13 ||
                                name.compare(name.size() - 13, 13, ".motion3.json") != 0)
                                continue;
                            char path[160];
                            std::snprintf(path, sizeof(path),
                                          "/storage/emulated/0/galgame/yanyun6krkr/"
                                          "savedata/l2d_motion_%d.json",
                                          motionIndex++);
                            FILE* mf = std::fopen(path, "wb");
                            if (mf)
                            {
                                std::fwrite(entry.second.data(), 1, entry.second.size(), mf);
                                std::fclose(mf);
                                LIVE2D_LOG("  motion dump idx=%d name=%s bytes=%zu", motionIndex - 1,
                                           name.c_str(), entry.second.size());
                            }
                        }
                    }
                }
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
                                        // 一次性诊断：把 KTX 原始字节落盘供离线分析（texture_00 前 4MB）
                                        {
                                            static bool rawDumped = false;
                                            if (!rawDumped)
                                            {
                                                rawDumped = true;
                                                const size_t dumpLen =
                                                    std::min<size_t>(e->size(), 4u * 1024 * 1024);
                                                FILE* rf = std::fopen(
                                                    "/storage/emulated/0/galgame/yanyun6krkr/"
                                                    "savedata/ktx_raw.bin",
                                                    "wb");
                                                if (rf)
                                                {
                                                    std::fwrite(e->data(), 1, dumpLen, rf);
                                                    std::fclose(rf);
                                                    LIVE2D_LOG("  ktx raw dump %zu/%zu bytes",
                                                               dumpLen, e->size());
                                                }
                                            }
                                        }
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
                            self->motionData_.clear();
                            for (const auto& group : ms.motions)
                                for (const std::string& ref : group.second)
                                {
                                    const auto* motion = c.Entry(ToLowerAscii(ref));
                                    if (!motion)
                                        continue;
                                    krkrsdl3::Live2DContainer::MotionData parsed;
                                    if (krkrsdl3::Live2DContainer::ParseMotion3Json(
                                            (const char*)motion->data(), motion->size(), parsed))
                                    {
                                        self->motionData_.push_back(std::move(parsed));
                                    }
                                }
                            LIVE2D_LOG("  motionGroups=%zu", self->motions_.size());
                            LIVE2D_LOG("  parsedMotions=%zu", self->motionData_.size());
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
                             LIVE2D_LOG("Live2DModel.core id=%d params=%d parts=%d drawables=%d offscreen=%d canvas=%.0fx%.0f ppu=%g",
                                        self->modelId_, self->core_.GetParameterCount(),
                                        self->core_.GetPartCount(), self->core_.GetDrawableCount(),
                                        self->core_.GetOffscreenCount(),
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
                // cdi3.json：参数/部件的显示名。游戏（AffineSourceLive2D.tjs）用
                // Name 作键——场景里的 `$勃起`/`$舌1`/`$もみ手` 就是 cdi3 的 Name，
                // 只有 Id（Param53/Param44）会导致所有变量设置落空。
                if (self)
                {
                    for (const auto& kv : c.entries)
                    {
                        // 条目名形如 "ev_cg041_01.cdi3.json"（entries 键已小写化）
                        static const char kCdi3Ext[] = ".cdi3.json";
                        const size_t el = sizeof(kCdi3Ext) - 1;
                        if (kv.first.size() < el ||
                            kv.first.compare(kv.first.size() - el, el, kCdi3Ext) != 0)
                            continue;
                        if (krkrsdl3::Live2DContainer::ParseCdi3Json(
                                (const char*)kv.second.data(), kv.second.size(),
                                self->displayNames_))
                            LIVE2D_LOG("  cdi3 names: params=%zu parts=%zu",
                                       self->displayNames_.parameters.size(),
                                       self->displayNames_.parts.size());
                        break;
                    }
                    // userdata3.json：标记马赛克网格（atlas 里是纯色占位，不能当美术画）
                    for (const auto& kv : c.entries)
                    {
                        static const char kUserDataExt[] = ".userdata3.json";
                        const size_t ul = sizeof(kUserDataExt) - 1;
                        if (kv.first.size() < ul ||
                            kv.first.compare(kv.first.size() - ul, ul, kUserDataExt) != 0)
                            continue;
                        std::vector<krkrsdl3::Live2DContainer::UserDataEntry> ud;
                        if (krkrsdl3::Live2DContainer::ParseUserData3Json(
                                (const char*)kv.second.data(), kv.second.size(), ud))
                        {
                            for (const auto& e : ud)
                            {
                                if (e.value == "mosaic")
                                    self->mosaicDrawables_.push_back(e.id);
                            }
                            LIVE2D_LOG("  userdata: entries=%zu mosaicMeshes=%zu",
                                       ud.size(), self->mosaicDrawables_.size());
                            for (const auto& m : self->mosaicDrawables_)
                                LIVE2D_LOG("    mosaic mesh: %s", m.c_str());
                        }
                        break;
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
    // cdi3.json 的参数/部件显示名（游戏用 Name 而非 moc3 Id 作键）
    krkrsdl3::Live2DContainer::DisplayNames displayNames_;
    // userdata3.json 标记的"马赛克"网格（value == "mosaic"）的 drawable id 集合。
    // 这些网格在 atlas 里只是纯色占位（纯绿），必须跳过不画，否则会看到绿色色块。
    std::vector<std::string> mosaicDrawables_;
    std::vector<krkrsdl3::Live2DContainer::MotionData> motionData_;
    int playingGroup_ = -1; // 当前播放 group 索引（-1=无）
    int playingMotion_ = -1; // 当前播放 motion 索引
    float motionTime_ = 0.0f; // 当前动作已播放时间（秒）
    int motionIndex_ = -1;    // motionData_ 中的播放索引（-1=未开始）

    // Phase 5：缓存 GPU 纹理与屏幕合成目标（避免每帧重复解码 4096² ETC2）
    std::vector<void*> gpuTextures_;
    void* screenTarget_ = nullptr;
    int screenTargetW_ = 0, screenTargetH_ = 0;
    // 插件侧对 TJS 对象的持有引用（retain），使模型在脚本变量被回收后仍存活
    iTJSDispatch2* retainedObj_ = nullptr;
#endif

public:
#if defined(__aarch64__)
    // 由 show() 调用：登记为当前活动模型并 AddRef 住 TJS 对象。
    // 游戏只用 makeCurrent 驱动画面、从不调用模型的 render/progress，
    // 若模型随脚本变量一起被 GC，则每帧只能推静态缓存帧（画面不动）。
    void RetainAsActive()
    {
        g_activeLive2D = this;
    }

    // 持有 TJS 对象引用（幂等）
    void RetainObject(iTJSDispatch2* obj)
    {
        if (retainedObj_ == obj)
            return;
        if (retainedObj_)
            retainedObj_->Release();
        retainedObj_ = obj;
        if (retainedObj_)
            retainedObj_->AddRef();
    }
#endif

public:
    ~Live2DModel()
    {
#if defined(__aarch64__)
        if (retainedObj_)
        {
            retainedObj_->Release();
            retainedObj_ = nullptr;
        }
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
        int texIdx = 0;
        for (const auto& ktx : ktxTextures_)
        {
            void* t = nullptr;
            std::vector<uint8_t> rgba;
            int tw = 0, th = 0;
            if (DecodeKtxMip0(ktx, rgba, tw, th))
            {
                // 一次性诊断：缩采样落盘纹理解码结果（确认纹理内容后移除）
                {
                    static bool dumped = false;
                    if (!dumped && tw > 0)
                    {
                        dumped = true;
                        const int dw = 512, dh = 512;
                        std::vector<uint8_t> small((size_t)dw * dh * 4);
                        for (int y = 0; y < dh; ++y)
                            for (int x = 0; x < dw; ++x)
                            {
                                const int sx = x * tw / dw, sy = y * th / dh;
                                memcpy(&small[(size_t)(y * dw + x) * 4],
                                       &rgba[((size_t)sy * tw + sx) * 4], 4);
                            }
                        char path[160];
                        snprintf(path, sizeof(path),
                                 "/storage/emulated/0/galgame/yanyun6krkr/savedata/l2dtex_%d.png",
                                 texIdx);
                        SaveRGBA_Png(path, dw * 4, dw, dh, small.data());
                        LIVE2D_LOG("  texture dump idx=%d -> %s", texIdx, path);
                    }
                }
                t = rb->CreateTexture(tw, th);
                if (t)
                    rb->UpdateTexture(t, rgba.data(), tw, th, tw * 4);
            }
            gpuTextures_.push_back(t);
            ++texIdx;
        }
    }

    // 切换到指定 motionData_ 条目并从头播放
    void PlayMotionAt(int idx)
    {
        if (idx < 0 || idx >= (int)motionData_.size())
            return;
        motionIndex_ = idx;
        motionTime_ = 0.0f;
    }

    // 周期性状态摘要（每 300 帧）：当前动作 + 舌/性器相关参数与可见 drawable 数。
    // 目的：一眼判定"游戏有没有把舌/勃起开关推上去"，以及"推上去后是否真的画出来"。
    void LogVisibilitySummary()
    {
        static int tick = 0;
        if (++tick % 300 != 0)
            return;
        const int pc = core_.GetParameterCount();
        auto P = [&](const char* id) -> float {
            for (int i = 0; i < pc; ++i)
                if (core_.GetParameterId(i) && std::string(id) == core_.GetParameterId(i))
                    return core_.GetParameterValue(i);
            return -1.0f;
        };
        // 舌：Part33/Part65 的 drawable；性器：Part120/Part121
        int tongueVis = 0, penisVis = 0;
        const int dc = core_.GetDrawableCount();
        const int* parent = core_.GetDrawablePartIndices();
        for (int d = 0; d < dc; ++d)
        {
            const int p = parent ? parent[d] : -1;
            if (p < 0)
                continue;
            const char* pn = core_.GetPartId(p);
            if (!pn || !core_.IsDrawableVisible(d) || core_.GetDrawableOpacity(d) <= 0.01f)
                continue;
            const std::string s(pn);
            if (s == "Part33" || s == "Part65")
                ++tongueVis;
            else if (s == "Part120" || s == "Part121")
                ++penisVis;
        }
        const char* motionName = "(none)";
        if (motionIndex_ >= 0 && motionIndex_ < (int)motionData_.size())
        {
            int flat = motionIndex_, gi = 0;
            for (size_t g = 0; g < motions_.size(); ++g)
            {
                const int n = (int)motions_[g].second.size();
                if (flat < n)
                {
                    motionName = "?";
                    (void)gi;
                    break;
                }
                flat -= n;
                ++gi;
            }
        }
        LIVE2D_LOG("Live2DModel.state #%d motion=%s t=%.1f 舌开关(61/62)=%.0f/%.0f "
                   "勃起(53)=%.0f 男(43)=%.0f 舌draw=%d 性器draw=%d",
                   tick, motionName, motionTime_, P("Param61"), P("Param62"), P("Param53"),
                   P("Param43"), tongueVis, penisVis);
    }

    // 每帧推进动作：时间累加 → 采样曲线写参数 → Update 重算几何。
    // 游戏侧未调用 startMotion 时默认播放第 0 条（动态 CG 的待机动作），
    // 保证画面是动的；收到 startMotion 后切换到指定动作。
    void AdvanceMotion()
    {
        if (motionData_.empty())
        {
            core_.Update();
            return;
        }
        if (motionIndex_ < 0 || motionIndex_ >= (int)motionData_.size())
        {
            // 游戏只调用 makeCurrent、从不调用 startMotion，因此由插件选择默认动作。
            // 场景脚本登记的是完整段落动作（本作 041 场景为 mv041_01r2s，11.98s），
            // 而组内第 0 条往往只是短循环待机（2.98s）；取时长最长的一条作为默认，
            // 否则会一直播待机、完整段落（含舌/性器等分镜）永远不出现。
            size_t best = 0;
            for (size_t i = 1; i < motionData_.size(); ++i)
                if (motionData_[i].duration > motionData_[best].duration)
                    best = i;
            motionIndex_ = (int)best;
            LIVE2D_LOG("Live2DModel.defaultMotion idx=%d duration=%.3f", motionIndex_,
                       motionData_[best].duration);
        }

        static tjs_uint64 lastTick = 0;
        const tjs_uint64 now = TVPGetRoughTickCount();
        if (lastTick == 0)
            lastTick = now;
        float dt = (float)(now - lastTick) / 1000.0f;
        lastTick = now;
        if (dt < 0.0f || dt > 0.25f)
            dt = 1.0f / 60.0f; // 首帧或长停顿时按一帧推进

        motionTime_ += dt;
        ApplyMotion(core_, motionData_[motionIndex_], motionTime_);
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

        const CanvasMap cm = MakeCanvasMap(core_, w, h);

        std::vector<int> order(dc);
        for (int i = 0; i < dc; ++i)
            order[i] = i;
        const int* ro = core_.GetDrawableRenderOrders();
        std::stable_sort(order.begin(), order.end(),
                         [&](int a, int b) { return ro[a] < ro[b]; });

        std::vector<float> inter;
        size_t drew = 0;
        size_t masked = 0;
        rb->SetTarget(target);
        rb->SetMask(nullptr);
        // 遮罩缓冲按帧复用一个 target
        void* maskTarget = rb->CreateTarget(w, h);
        for (int d : order)
        {
            const float op = core_.GetDrawableOpacity(d);
            const int vc = core_.GetDrawableVertexCount(d);
            const int ic = core_.GetDrawableIndexCount(d);
            if (!core_.IsDrawableVisible(d) || op <= 0.001f || vc < 3 || ic < 3)
                continue;
            const int ti = core_.GetDrawableTextureIndex(d);
            if (ti < 0 || ti >= (int)gpuTextures_.size() || !gpuTextures_[ti])
                continue;
            if (IsMosaicPlaceholder(this, core_, d))
                continue; // 马赛克占位网格（纯色），见 IsMosaicPlaceholder 说明
            ++drew;
            const bool hasMask =
                BuildDrawableMask(rb, core_, gpuTextures_, d, target, maskTarget, cm, inter);
            if (hasMask)
                ++masked;
            // 反向遮罩按模型数据设置（见 DrawMeshesInto 中的说明）：
            // 舌/阴茎/眼 的若干 drawable 靠反向遮罩才可见。
            rb->SetMaskInverted(hasMask && core_.IsDrawableInvertedMask(d));
            DrawDrawableMesh(rb, core_, gpuTextures_, d, cm, inter, op);
            rb->SetMaskInverted(false);
            if (hasMask)
                rb->SetMask(nullptr);
        }
        rb->SetMask(nullptr);
        rb->SetMaskInverted(false);
        if (maskTarget)
            rb->DestroyTarget(maskTarget);
        // 日志节流：每帧都绘制，避免刷屏（首 3 次 + 每 300 次）
        static int drawLog = 0;
        if (++drawLog <= 3 || drawLog % 300 == 0)
            LIVE2D_LOG("Live2DModel.draw masks: drawables=%zu masked=%zu (#%d)", drew, masked,
                       drawLog);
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

    // 把模型/缓存帧渲染进独立的离屏 target（每帧重画，透明背景）。
    // 不再改写 currentSprite 的纹理句柄：那会让合成器后续对窗口贴图的更新
    // （对话框/背景）被丢弃（GL 的 UpdateWindowTexture 只认 Texture 句柄）。
    // 上屏由 Live2DOverlayPresentHook 在场景绘制完成后叠加。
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
            self->AdvanceMotion(); // 推进动作时间并采样曲线（无动作时仅 Update）
            self->LogVisibilitySummary();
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

        rb->SetTarget(g_screenTarget);
        rb->ClearTarget(true);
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
        // 诊断：合成 60 帧后（CG 淡入完成）落盘合成结果 PNG + 像素统计，
        // 与 FBO0 截屏同帧对比：定位"合成错"还是"采样/上屏错"
        if (krkrsdl3::g_l2dCompositeCount == 60)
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
                SaveRGBA_Png("/storage/emulated/0/galgame/yanyun6krkr/savedata/live2d_cg60.png",
                             dpitch, w, h, dpx);
                LIVE2D_LOG("Live2DModel.cg60 opaque=%zu lit=%zu maxA=%d", dopaque, dlit, dmaxA);
                rb->UnlockTarget(g_screenTarget);
            }
        }
        // 日志节流：合成每帧都跑，避免刷屏（首 3 次 + 每 300 次）
        static int compositeLog = 0;
        if (++compositeLog <= 3 || compositeLog % 300 == 0)
            LIVE2D_LOG("Live2DModel.composite %s -> %dx%d (#%d)", self ? "model" : "cached", w, h,
                       compositeLog);
    }

    // 叠加到窗口：场景（背景+对话框）已绘制完毕后，把模型 target 贴到 sprite 矩形上。
    // 用预乘混合（target 内容为预乘色），矩形由合成器给出（含 letterbox/缩放）。
    // DrawWindowTexture 在硬件后端接收归一化坐标，软件后端接收像素坐标。
    static void SetWindowSize(int w, int h)
    {
        g_winW = w;
        g_winH = h;
    }
    // 诊断：统计一块像素在「画面中心区域」的均值（CG 主体所在，避开上下 UI 条），
    // 返回 alpha>0 的比例。用于判断"场景在该区域是黑/亮/透明"与"模型是否真有内容"。
    static void SampleCenterStats(const uint8_t* px, int pitch, int w, int h, const char* tag)
    {
        // 取样窗口：横向 20%~80%，纵向 15%~55%（CG 主体，避开对话框与顶部 UI）
        const int x0 = w * 20 / 100, x1 = w * 80 / 100;
        const int y0 = h * 15 / 100, y1 = h * 55 / 100;
        uint64_t r = 0, g = 0, b = 0, a = 0, n = 0, opaque = 0;
        for (int y = y0; y < y1; y += 8)
        {
            const uint8_t* row = px + (size_t)y * pitch;
            for (int x = x0; x < x1; x += 8)
            {
                const uint8_t* c = row + (size_t)x * 4;
                r += c[0];
                g += c[1];
                b += c[2];
                a += c[3];
                if (c[3] > 8)
                    ++opaque;
                ++n;
            }
        }
        if (!n)
            return;
        LIVE2D_LOG("%s center mean RGBA=(%d,%d,%d,%d) opaque=%.0f%%", tag, (int)(r / n),
                   (int)(g / n), (int)(b / n), (int)(a / n), 100.0 * (double)opaque / (double)n);
    }

    // 周期性诊断：同帧落盘「游戏场景贴图」与「模型合成帧」，并统计 CG 区域均值。
    // 黑屏排查用：若场景中心区域已是不透明的非黑内容，说明场景把模型盖住了；
    // 若模型帧中心区域没有内容，则是模型侧的问题。
    static void DumpScenePeriodic()
    {
        static int tick = 0;
        if (++tick % 120 != 0)
            return;
        krkrsdl3::iTVPRenderBackend* rb = krkrsdl3::TVPGetRenderBackend();
        TVPSprite* spr = krkrsdl3::KRKR_Get_Current_Sprite();
        if (rb && spr && spr->texture.swTexture && spr->width > 0 && spr->height > 0)
        {
            void* tmp = rb->CreateTarget(spr->width, spr->height);
            if (tmp)
            {
                rb->SetTarget(tmp);
                rb->ClearTarget(true);
                rb->SetMask(nullptr);
                rb->SetMaskInverted(false);
                const float q[16] = {-1, -1, 0, 0, 1, -1, 1, 0, 1, 1, 1, 1, -1, 1, 0, 1};
                const uint16_t qi[6] = {0, 1, 2, 2, 3, 0};
                rb->SetBlendMode(0);
                rb->DrawMesh(q, 4, qi, 6, spr->texture.swTexture, 1.0f);
                int pitch = 0;
                if (uint8_t* px = rb->LockTarget(tmp, pitch))
                {
                    SampleCenterStats(px, pitch, spr->width, spr->height, "scene");
                    SaveRGBA_Png("/storage/emulated/0/galgame/yanyun6krkr/savedata/scene_only.png",
                                 pitch, spr->width, spr->height, px);
                    rb->UnlockTarget(tmp);
                }
                rb->DestroyTarget(tmp);
            }
        }
        if (g_screenTarget && g_screenTargetW > 0 && g_screenTargetH > 0)
        {
            int pitch = 0;
            if (uint8_t* px = rb->LockTarget(g_screenTarget, pitch))
            {
                SampleCenterStats(px, pitch, g_screenTargetW, g_screenTargetH, "model");
                SaveRGBA_Png("/storage/emulated/0/galgame/yanyun6krkr/savedata/model_only.png",
                             pitch, g_screenTargetW, g_screenTargetH, px);
                rb->UnlockTarget(g_screenTarget);
            }
        }
    }

    // 返回是否真的把模型画到了窗口上（供合成器决定场景是否按「纯黑透明」绘制）
    static bool OverlayToScreen(float x, float y, float w, float h)
    {
        krkrsdl3::iTVPRenderBackend* rb = krkrsdl3::TVPGetRenderBackend();
        if (!rb || !g_screenTarget || w <= 0 || h <= 0)
            return false;
        if (rb->IsHardware())
        {
            void* tex = rb->GetTargetTexture(g_screenTarget);
            if (!tex || g_winW <= 0 || g_winH <= 0)
                return false;
            rb->SetMask(nullptr);
            rb->SetMaskInverted(false);
            rb->DrawWindowTexturePremultiplied(tex, x / (float)g_winW, y / (float)g_winH,
                                               w / (float)g_winW, h / (float)g_winH);
            return true;
        }
        // 软件后端：DrawWindowTexture 只接受其自有贴图句柄，需把 target 回读上传
        if (!g_overlayTex || g_overlayTexW != g_screenTargetW || g_overlayTexH != g_screenTargetH)
        {
            if (g_overlayTex)
                rb->DestroyTexture(g_overlayTex);
            g_overlayTex = rb->CreateTexture(g_screenTargetW, g_screenTargetH);
            g_overlayTexW = g_screenTargetW;
            g_overlayTexH = g_screenTargetH;
        }
        if (!g_overlayTex)
            return false;
        int pitch = 0;
        if (uint8_t* px = rb->LockTarget(g_screenTarget, pitch))
        {
            rb->UpdateTexture(g_overlayTex, px, g_screenTargetW, g_screenTargetH, pitch);
            rb->UnlockTarget(g_screenTarget);
        }
        rb->SetMask(nullptr);
        rb->SetMaskInverted(false);
        rb->DrawWindowTexturePremultiplied(g_overlayTex, x, y, w, h);
        return true;
    }
#endif
};

// ---- Phase 5：跨插件显示入口（krkrgles 的 makeCurrent / Live2DDevice.render 调用）----
namespace
{
// pre-present 钩子：在 BeginFrame 之前把模型渲染进独立 target（不碰窗口贴图）
void Live2DPrePresentHook()
{
    ++krkrsdl3::g_l2dCompositeCount; // 诊断：门控 FBO0 截屏在 CG 场景触发
    // 游戏自身的图层桥在驱动时（每帧在 capture 回调里调 model.render），
    // 不再重复合成：内容会由 render() 写进同一个 target。
    if (krkrsdl3::Live2DBridgeRecentlyActive())
        return;
    Live2DModel* m = g_activeLive2D;
    if (m)
        Live2DModel::CompositeToScreen(m);
    else if (!g_lastFrame.empty())
        Live2DModel::CompositeToScreen(nullptr);
}

// 下层钩子：在场景绘制之前把模型画到窗口上（模型位于 KAG 场景之下，
// 场景在模型区域透明 → 模型透出；场景上的对话框等 UI 覆盖模型之上）
// 下层钩子：在场景绘制之前把模型画到窗口上；场景随后按「纯黑视为透明」覆盖，
// 于是对话框等 UI 位于模型之上，而黑色占位区露出模型。
void Live2DUnderlayPresentHook(int winWidth, int winHeight, float x, float y, float w, float h)
{
    Live2DModel::SetWindowSize(winWidth, winHeight);
    Live2DModel::DumpScenePeriodic(); // 周期落盘场景/模型帧 + CG 区域均值（黑屏排查）
    const bool drew = Live2DModel::OverlayToScreen(x, y, w, h);
    // 关键诊断：drew=false 时合成器会退回「场景不透明绘制」，
    // 场景里的黑色 CG 占位区就会把刚画的模型整块盖住（表现为黑屏）。
    static int hookLog = 0;
    if (++hookLog <= 6 || hookLog % 300 == 0)
        LIVE2D_LOG("Live2D underlay hook: drew=%d rect=(%.0f,%.0f,%.0f,%.0f)", drew ? 1 : 0, x, y,
                   w, h);
    krkrsdl3::TVPSetUnderlayPresented(drew);
}
} // namespace

namespace krkrsdl3
{
bool Live2DCompositeToScreen()
{
    // 注册钩子（幂等）：pre-present 渲染模型到离屏 target，
    // underlay 在场景之前上屏（模型是 CG 层，对话框等 UI 应在它之上）
    static bool registered = false;
    if (!registered)
    {
        registered = true;
        TVPSetPrePresentHook(&Live2DPrePresentHook);
        TVPSetUnderlayPresentHook(&Live2DUnderlayPresentHook);
        LIVE2D_LOG("Live2D hooks registered (pre-present + underlay)");
    }
    return true;
}

// krkrgles 图层桥入口：游戏脚本（AffineSourceLive2D → _window.glesCapture /
// glesCopyLayer）把 GLES 画面回填到 KAG 图层。本函数把当前模型合成帧写进
// 目标图层的位图：GLES 回读是自下而上、且模型帧是预乘色的，这里统一翻正并
// 反预乘，KAG 图层后续按自己的 alpha 合成规则绘制（对话框/转场/触摸判定
// 都由游戏自身逻辑处理，不再依赖插件的 underlay 叠加）。
bool Live2DBlitToLayer(iTJSDispatch2* layerObj)
{
    if (!layerObj)
        return false;
    tTJSNI_BaseLayer* layer = nullptr;
    if (TJS_FAILED(layerObj->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
                                                   (iTJSNativeInstance**)&layer)) ||
        !layer)
        return false;
    krkrsdl3::iTVPRenderBackend* rb = krkrsdl3::TVPGetRenderBackend();
    if (!rb)
        return false;
    // 本帧的模型内容由 pre-present 钩子（或回调里的 model.render）写进
    // g_screenTarget；这里只做搬运，绝不重画——重画会二次推进动作时间
    // （AdvanceMotion 用真实时钟积分），动画会跑成两倍速。
    if (!g_screenTarget || g_screenTargetW <= 0 || g_screenTargetH <= 0)
        return false;
    // 只在游戏确实正在驱动 Live2D 时才回填：capture/copyLayer 也会被其它
    // GLES 图层（AffineSourceGLES 等）调用，若不加判断会把模型的上一帧
    // 复制进无关图层，造成静态场景里的残留叠层。
    {
        const uint64_t active = krkrsdl3::g_l2dActiveTick;
        if (active == 0 || (uint64_t)TVPGetRoughTickCount() - active > 1500)
            return false;
    }
    // 回读 1920×1080 很贵（~8MB/次），而游戏每帧可能多次调用桥方法；
    // 30fps 以上的重复回填对画面无意义，按时间戳节流。
    const uint64_t now = TVPGetRoughTickCount();
    static uint64_t lastBlit = 0;
    if (lastBlit != 0 && now - lastBlit < 16 && g_l2dBridgeBlitTick != 0)
        return true;
    lastBlit = now;

    // 用图层位图自身的尺寸而不是 Rect：写入缓冲必须与实际分配一致
    tTVPBaseTexture* img = layer->GetMainImage();
    const tjs_int dstW = img ? (tjs_int)img->GetWidth() : 0;
    const tjs_int dstH = img ? (tjs_int)img->GetHeight() : 0;
    if (dstW <= 0 || dstH <= 0)
        return false;

    int srcPitch = 0;
    uint8_t* src = rb->LockTarget(g_screenTarget, srcPitch);
    if (!src)
        return false;
    uint8_t* dst = (uint8_t*)layer->GetMainImagePixelBufferForWrite();
    const tjs_int dstPitch = layer->GetMainImagePixelBufferPitch();
    bool ok = false;
    if (dst && dstPitch > 0)
    {
        // GL 后端 LockTarget 回读自下而上；软件后端本就是自上而下。
        const bool flipV = rb->IsHardware();
        // 目标图层（motionWorkLayer）尺寸未必等于模型画布（scWidth×pxHeight vs
        // canvas），最近邻缩放铺满整层。
        const float sx = (float)g_screenTargetW / (float)dstW;
        const float sy = (float)g_screenTargetH / (float)dstH;
        const bool identity = (g_screenTargetW == (int)dstW && g_screenTargetH == (int)dstH);
        for (int y = 0; y < (int)dstH; ++y)
        {
            const int rawY = identity ? y : (int)((y + 0.5f) * sy);
            const int srcY = flipV ? (g_screenTargetH - 1 - std::min(rawY, g_screenTargetH - 1))
                                   : std::min(rawY, g_screenTargetH - 1);
            const uint8_t* srow = src + (size_t)srcY * srcPitch;
            uint8_t* drow = dst + (size_t)y * dstPitch;
            for (int x = 0; x < (int)dstW; ++x)
            {
                const int rawX = identity ? x : (int)((x + 0.5f) * sx);
                const uint8_t* s = srow + (size_t)std::min(rawX, g_screenTargetW - 1) * 4;
                const uint8_t a = s[3];
                if (a == 0 || a == 255)
                {
                    drow[x * 4 + 0] = s[0];
                    drow[x * 4 + 1] = s[1];
                    drow[x * 4 + 2] = s[2];
                    drow[x * 4 + 3] = a;
                }
                else
                {
                    // 反预乘：KAG 图层位图为直通 alpha
                    drow[x * 4 + 0] = (uint8_t)std::min(255, (s[0] * 255 + a / 2) / a);
                    drow[x * 4 + 1] = (uint8_t)std::min(255, (s[1] * 255 + a / 2) / a);
                    drow[x * 4 + 2] = (uint8_t)std::min(255, (s[2] * 255 + a / 2) / a);
                    drow[x * 4 + 3] = a;
                }
            }
        }
        ok = true;
    }
    rb->UnlockTarget(g_screenTarget);
    if (ok)
    {
        layer->SetImageModified(true);
        layer->Update(tTVPRect(0, 0, dstW, dstH));
        g_l2dBridgeBlitTick = now;
        static int blitLog = 0;
        if (++blitLog <= 3 || blitLog % 300 == 0)
            LIVE2D_LOG("Live2DBridge.blit -> layer %dx%d (src %dx%d) #%d", (int)dstW, (int)dstH,
                       g_screenTargetW, g_screenTargetH, blitLog);
    }
    return ok;
}

// 图层桥是否在近期真的回填过（游戏自身已把模型画进图层时，
// underlay 叠加必须让位，否则同一模型会被画两遍）
bool Live2DBridgeRecentlyActive()
{
    return g_l2dBridgeBlitTick != 0 &&
           TVPGetRoughTickCount() - g_l2dBridgeBlitTick < 1000;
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
    NCB_METHOD_RAW_CALLBACK(load, &Live2DModel::loadRetainCb, 0);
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
    // 取值同样既接受下标也接受参数名（游戏用 cdi3 名）
    NCB_METHOD_RAW_CALLBACK(getParameterValue, &Live2DModel::paramValueDispatchCb, 0);
    // 参数既可能按下标也可能按 id 名称传入，统一分发
    NCB_METHOD_RAW_CALLBACK(setParameterValue, &Live2DModel::setParamDispatchCb, 0);
    NCB_METHOD_RAW_CALLBACK(setDiffParameterValue, &Live2DModel::setParamDispatchCb, 0);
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
#if defined(__aarch64__)
    NCB_METHOD_RAW_CALLBACK(setPart, &Live2DModel::setPartValueCb, 0);
    NCB_METHOD_RAW_CALLBACK(getPartValue, &Live2DModel::getPartValueCb, 0);
    NCB_METHOD_RAW_CALLBACK(setPartValue, &Live2DModel::setPartValueCb, 0);
#else
    NCB_METHOD_RAW_CALLBACK(setPart, &Live2DModel::okCb, 0);
    NCB_METHOD_RAW_CALLBACK(getPartValue, &Live2DModel::zeroCb, 0);
    NCB_METHOD_RAW_CALLBACK(setPartValue, &Live2DModel::okCb, 0);
#endif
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
