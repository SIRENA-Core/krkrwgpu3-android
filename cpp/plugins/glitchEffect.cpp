// GlitchEffect.dll 兼容实现（逆向复原自 GlitchEffect.dll）
// 提供 glitch / fadeglitch / loopglitch 过渡效果，以及 Layer.doGlitch / Layer.glitchCopy。
#include "ncbind/ncbind.hpp"

#include "LayerBitmap.h"
#include "Platform.h"
#include "TransIntf.h"
#include "tjsNativeLayer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_N("GlitchEffect.dll")

namespace
{

inline uint64_t splitMix64(uint64_t& state)
{
    state += 0x9e3779b97f4a7c15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

inline uint64_t rotl64(uint64_t x, int k)
{
    return (x << k) | (x >> (64 - k));
}

// 对应 GlitchEffect.dll 中的 xoroshiro128** 状态机
struct Xoroshiro128StarStar
{
    uint64_t s[2]{0, 0};

    void seed(uint64_t value)
    {
        uint64_t state = value;
        s[0] = splitMix64(state);
        s[1] = splitMix64(state);
    }

    uint64_t nextU64()
    {
        const uint64_t s0 = s[0];
        uint64_t s1 = s[1];
        const uint64_t result = rotl64(s0 * 5, 7) * 9;

        s1 ^= s0;
        s[0] = rotl64(s0, 24) ^ s1 ^ (s1 << 16);
        s[1] = rotl64(s1, 37);

        return result;
    }

    double nextUnitDouble()
    {
        const uint64_t bits = (nextU64() >> 12) | 0x3ff0000000000000ULL;
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof(value));
        return value - 1.0;
    }
};

// Marsaglia polar 正态分布采样（N(0, 1)）
struct NormalGenerator
{
    Xoroshiro128StarStar* rng = nullptr;
    double spare = 0.0;
    bool hasSpare = false;

    explicit NormalGenerator(Xoroshiro128StarStar* generator) : rng(generator) {}

    double next()
    {
        if (hasSpare)
        {
            hasSpare = false;
            return spare;
        }
        for (;;)
        {
            const double u1 = 2.0 * rng->nextUnitDouble() - 1.0;
            const double u2 = 2.0 * rng->nextUnitDouble() - 1.0;
            const double s = u1 * u1 + u2 * u2;
            if (s < 1.0 && s > 0.0)
            {
                const double mul = std::sqrt(-2.0 * std::log(s) / s);
                spare = u2 * mul;
                hasSpare = true;
                return u1 * mul;
            }
        }
    }
};

struct GlitchConfig
{
    double noise = 4.0;
    double sftX = 16.0;
    double sftY = 8.0;
    double sftCol = 8.0;
    double perReset = 0.02;
    double perX = 0.5;
    double perY = 0.25;
    double perCol = 0.05;
};

double readOptionReal(iTVPSimpleOptionProvider* options,
                      const tjs_char* name,
                      double fallback)
{
    if (!options || !name)
        return fallback;
    tTJSVariant var;
    if (TJS_SUCCEEDED(options->GetValue(name, &var)) && var.Type() != tvtVoid)
        return static_cast<double>(var.AsReal());
    return fallback;
}

tjs_int readOptionInt(iTVPSimpleOptionProvider* options,
                      const tjs_char* name,
                      tjs_int fallback)
{
    if (!options || !name)
        return fallback;
    tTJSVariant var;
    if (TJS_SUCCEEDED(options->GetValue(name, &var)) && var.Type() != tvtVoid)
        return static_cast<tjs_int>(var);
    return fallback;
}

tjs_int64 readOptionInt64(iTVPSimpleOptionProvider* options,
                          const tjs_char* name,
                          tjs_int64 fallback)
{
    if (!options || !name)
        return fallback;
    tTJSVariant var;
    if (TJS_SUCCEEDED(options->GetValue(name, &var)) && var.Type() != tvtVoid)
        return static_cast<tjs_int64>(var);
    return fallback;
}

double readDictReal(iTJSDispatch2* dict,
                    iTJSDispatch2* objthis,
                    const tjs_char* name,
                    double fallback)
{
    if (!dict || !name)
        return fallback;
    tTJSVariant var;
    if (TJS_SUCCEEDED(dict->PropGet(0, name, nullptr, &var, objthis)) &&
        var.Type() != tvtVoid)
        return static_cast<double>(var.AsReal());
    return fallback;
}

tjs_int readDictInt(iTJSDispatch2* dict,
                    iTJSDispatch2* objthis,
                    const tjs_char* name,
                    tjs_int fallback)
{
    if (!dict || !name)
        return fallback;
    tTJSVariant var;
    if (TJS_SUCCEEDED(dict->PropGet(0, name, nullptr, &var, objthis)) &&
        var.Type() != tvtVoid)
        return static_cast<tjs_int>(var);
    return fallback;
}

bool readDictInt64(iTJSDispatch2* dict,
                   iTJSDispatch2* objthis,
                   const tjs_char* name,
                   tjs_int64& out)
{
    if (!dict || !name)
        return false;
    tTJSVariant var;
    if (TJS_SUCCEEDED(dict->PropGet(0, name, nullptr, &var, objthis)) &&
        var.Type() != tvtVoid)
    {
        out = static_cast<tjs_int64>(var);
        return true;
    }
    return false;
}

GlitchConfig loadConfigFromOptions(iTVPSimpleOptionProvider* options)
{
    GlitchConfig cfg;
    cfg.noise = readOptionReal(options, TJS_N("noise"), 4.0);
    cfg.sftX = readOptionReal(options, TJS_N("sft_x"), 16.0);
    cfg.sftY = readOptionReal(options, TJS_N("sft_y"), 8.0);
    cfg.sftCol = readOptionReal(options, TJS_N("sft_col"), 8.0);
    cfg.perX = readOptionReal(options, TJS_N("per_x"), 0.5);
    cfg.perY = readOptionReal(options, TJS_N("per_y"), 0.25);
    cfg.perCol = readOptionReal(options, TJS_N("per_col"), 0.05);
    cfg.perReset = readOptionReal(options, TJS_N("per_reset"), 0.02);
    return cfg;
}

GlitchConfig loadConfigFromDict(iTJSDispatch2* dict, iTJSDispatch2* objthis)
{
    GlitchConfig cfg;
    cfg.noise = readDictReal(dict, objthis, TJS_N("noise"), 4.0);
    cfg.sftX = readDictReal(dict, objthis, TJS_N("sft_x"), 16.0);
    cfg.sftY = readDictReal(dict, objthis, TJS_N("sft_y"), 8.0);
    cfg.sftCol = readDictReal(dict, objthis, TJS_N("sft_col"), 8.0);
    cfg.perX = readDictReal(dict, objthis, TJS_N("per_x"), 0.5);
    cfg.perY = readDictReal(dict, objthis, TJS_N("per_y"), 0.25);
    cfg.perCol = readDictReal(dict, objthis, TJS_N("per_col"), 0.05);
    cfg.perReset = readDictReal(dict, objthis, TJS_N("per_reset"), 0.02);
    return cfg;
}

struct SrcView
{
    const uint8_t* base = nullptr;
    const uint8_t* minPtr = nullptr;
    const uint8_t* maxPtr = nullptr;
    tjs_int pitch = 0;

    static SrcView fromContiguous(const uint8_t* topRowPtr,
                                  tjs_int pitchBytes,
                                  tjs_int width,
                                  tjs_int height)
    {
        SrcView view;
        view.base = topRowPtr;
        view.pitch = pitchBytes;
        if (!topRowPtr || width <= 0 || height <= 0)
            return view;
        const intptr_t rowBytes = static_cast<intptr_t>(width) * 4;
        const intptr_t lastRowOffset =
            static_cast<intptr_t>(height - 1) * static_cast<intptr_t>(pitchBytes);
        if (pitchBytes >= 0)
        {
            view.minPtr = topRowPtr;
            view.maxPtr = topRowPtr + lastRowOffset + rowBytes;
        }
        else
        {
            view.minPtr = topRowPtr + lastRowOffset;
            view.maxPtr = topRowPtr + rowBytes;
        }
        return view;
    }
};

class GlitchEngine
{
public:
    GlitchConfig config;
    Xoroshiro128StarStar rng;
    std::vector<double> lineNoise;
    std::vector<double> blockSftX;
    std::vector<double> blockSftY;
    std::vector<double> blockSftCol;
    std::vector<uint64_t> rowResetMask;
    tjs_int blockSize = 16;
    tjs_int cols = 0;
    tjs_int rows = 0;
    tjs_int width = 0;
    tjs_int height = 0;

    GlitchEngine(const GlitchConfig& cfg,
                 tjs_int imgWidth,
                 tjs_int imgHeight,
                 tjs_int blkSize)
        : config(cfg),
          blockSize(blkSize > 0 ? blkSize : 16),
          width(std::max<tjs_int>(0, imgWidth)),
          height(std::max<tjs_int>(0, imgHeight))
    {
        rng.seed(0);
        cols = (width > 0) ? ((width + blockSize - 1) / blockSize) : 0;
        rows = (height > 0) ? ((height + blockSize - 1) / blockSize) : 0;
        const size_t totalBlocks =
            static_cast<size_t>(cols) * static_cast<size_t>(rows);
        lineNoise.resize(static_cast<size_t>(height), 0.0);
        rowResetMask.resize(static_cast<size_t>((height + 63) / 64), 0);
        blockSftX.resize(totalBlocks, 0.0);
        blockSftY.resize(totalBlocks, 0.0);
        blockSftCol.resize(totalBlocks, 0.0);
    }

    void reseed(uint64_t seed)
    {
        rng.seed(seed);
    }

    void generateNoise()
    {
        NormalGenerator normal(&rng);
        for (double& val : lineNoise)
            val = normal.next() * config.noise;
    }

    void generateBlocks()
    {
        generateRandomWalk(blockSftX, config.perX, config.sftX);
        generateRandomWalk(blockSftY, config.perY, config.sftY);
        generateRandomWalk(blockSftCol, config.perCol, config.sftCol);
    }

    void generateRowResetMask(double probability)
    {
        for (uint64_t& word : rowResetMask)
        {
            uint64_t mask = 0;
            for (int bit = 0; bit < 64; ++bit)
            {
                if (probability > rng.nextUnitDouble())
                    mask |= (1ULL << bit);
            }
            word = mask;
        }
    }

    bool isRowSwitched(tjs_int y) const
    {
        const size_t wordIdx = static_cast<size_t>(y >> 6);
        if (wordIdx >= rowResetMask.size())
            return false;
        return (rowResetMask[wordIdx] & (1ULL << (y & 63))) != 0;
    }

    void renderRect(uint8_t* dstBuf,
                    tjs_int dstPitch,
                    const SrcView& src,
                    const tTVPRect& rect,
                    double coef) const
    {
        if (!dstBuf || !src.base || rect.left >= rect.right || rect.top >= rect.bottom)
            return;
        for (tjs_int y = rect.top; y < rect.bottom; ++y)
        {
            renderRow(dstBuf, src, y, rect.left, rect.right - rect.left, coef);
            dstBuf += dstPitch;
        }
    }

    void renderExchangeRect(uint8_t* dstBuf,
                            tjs_int dstPitch,
                            const SrcView& src1,
                            const SrcView& src2,
                            double coef1,
                            double coef2,
                            const tTVPRect& rect) const
    {
        if (!dstBuf || !src1.base || rect.left >= rect.right || rect.top >= rect.bottom)
            return;
        for (tjs_int y = rect.top; y < rect.bottom; ++y)
        {
            const bool useSrc2 = (src2.base != nullptr) && isRowSwitched(y);
            renderRow(dstBuf, useSrc2 ? src2 : src1, y, rect.left,
                      rect.right - rect.left, useSrc2 ? coef2 : coef1);
            dstBuf += dstPitch;
        }
    }

    static void applyFadeColor(uint8_t* dstBuf,
                               tjs_int dstPitch,
                               tjs_uint32 fadeColor,
                               const tTVPRect& rect)
    {
        if (!dstBuf || rect.left >= rect.right || rect.top >= rect.bottom)
            return;
        const int delta0 = (static_cast<int>(fadeColor & 0xff) - 128) * 2;
        const int delta1 = (static_cast<int>((fadeColor >> 8) & 0xff) - 128) * 2;
        const int delta2 = (static_cast<int>((fadeColor >> 16) & 0xff) - 128) * 2;
        const tjs_int w = rect.right - rect.left;
        const tjs_int h = rect.bottom - rect.top;

        for (tjs_int y = 0; y < h; ++y)
        {
            uint8_t* px = dstBuf;
            for (tjs_int x = 0; x < w; ++x)
            {
                px[0] = static_cast<uint8_t>(std::clamp(static_cast<int>(px[0]) + delta0, 0, 255));
                px[1] = static_cast<uint8_t>(std::clamp(static_cast<int>(px[1]) + delta1, 0, 255));
                px[2] = static_cast<uint8_t>(std::clamp(static_cast<int>(px[2]) + delta2, 0, 255));
                px += 4;
            }
            dstBuf += dstPitch;
        }
    }

private:
    void generateRandomWalk(std::vector<double>& out,
                            double stepProb,
                            double stepStddev)
    {
        NormalGenerator normal(&rng);
        double value = 0.0;
        for (double& elem : out)
        {
            if (stepProb > rng.nextUnitDouble())
                value += normal.next() * stepStddev;
            if (config.perReset > rng.nextUnitDouble())
                value = 0.0;
            elem = value;
        }
    }

    static const uint8_t* clampSourcePtr(const uint8_t* ptr,
                                         const SrcView& src,
                                         tjs_int len)
    {
        const intptr_t spanBytes = static_cast<intptr_t>(len) * 4;
        if (!src.minPtr || src.maxPtr - src.minPtr < spanBytes)
            return src.minPtr;
        const uint8_t* upper = src.maxPtr - spanBytes;
        if (ptr < src.minPtr)
            return src.minPtr;
        if (ptr > upper)
            return upper;
        return ptr;
    }

    static void renderSegment(uint8_t* dst,
                              const SrcView& src,
                              tjs_int x,
                              tjs_int y,
                              tjs_int colShift,
                              tjs_int len)
    {
        if (len <= 0)
            return;

        const intptr_t rowOff = static_cast<intptr_t>(y) * static_cast<intptr_t>(src.pitch);
        const uint8_t* pG =
            clampSourcePtr(src.base + rowOff + static_cast<intptr_t>(x) * 4, src, len);
        if (!pG)
            return;

        if (colShift == 0)
        {
            std::memcpy(dst, pG, static_cast<size_t>(len) * 4);
            return;
        }

        const intptr_t shiftPx = static_cast<intptr_t>(colShift) * 4;
        const uint8_t* pR = clampSourcePtr(
            src.base + rowOff + (static_cast<intptr_t>(x) - shiftPx) * 4, src, len);
        const uint8_t* pB = clampSourcePtr(
            src.base + rowOff + (static_cast<intptr_t>(x) + shiftPx) * 4, src, len);

        switch (colShift & 3)
        {
        case 0:
            for (tjs_int i = 0; i < len; ++i)
            {
                dst[0] = pR[0];
                dst[1] = pG[1];
                dst[2] = pB[2];
                dst[3] = pG[3];
                dst += 4;
                pR += 4;
                pG += 4;
                pB += 4;
            }
            break;
        case 1:
            for (tjs_int i = 0; i < len; ++i)
            {
                dst[0] = pR[2];
                dst[1] = pG[1];
                dst[2] = pB[0];
                dst[3] = pG[3];
                dst += 4;
                pR += 4;
                pG += 4;
                pB += 4;
            }
            break;
        case 2:
            for (tjs_int i = 0; i < len; ++i)
            {
                dst[0] = pR[1];
                dst[1] = pG[0];
                dst[2] = pB[2];
                dst[3] = pG[3];
                dst += 4;
                pR += 4;
                pG += 4;
                pB += 4;
            }
            break;
        case 3:
            for (tjs_int i = 0; i < len; ++i)
            {
                dst[0] = pR[0];
                dst[1] = pG[2];
                dst[2] = pB[1];
                dst[3] = pG[3];
                dst += 4;
                pR += 4;
                pG += 4;
                pB += 4;
            }
            break;
        }
    }

    void renderRow(uint8_t* dst,
                   const SrcView& src,
                   tjs_int y,
                   tjs_int left,
                   tjs_int remaining,
                   double coef) const
    {
        if (remaining <= 0 || cols <= 0 || rows <= 0)
            return;

        const double rowNoise =
            (y >= 0 && static_cast<size_t>(y) < lineNoise.size())
                ? lineNoise[static_cast<size_t>(y)]
                : 0.0;
        const tjs_int by = std::clamp(y / blockSize, 0, rows - 1);
        tjs_int bx = std::clamp(left / blockSize, 0, cols - 1);
        tjs_int x = left;
        const tjs_int xInBlock = left % blockSize;

        auto renderBlockSpan = [&](tjs_int segLen) {
            const size_t idx =
                static_cast<size_t>(by) * static_cast<size_t>(cols) + static_cast<size_t>(bx);
            const tjs_int sx = x + static_cast<tjs_int>((rowNoise + blockSftX[idx]) * coef);
            const tjs_int sy = y + static_cast<tjs_int>(blockSftY[idx] * coef);
            const tjs_int colShift = static_cast<tjs_int>(blockSftCol[idx] * coef);
            renderSegment(dst, src, sx, sy, colShift, segLen);
            dst += static_cast<size_t>(segLen) * 4;
            x += segLen;
            remaining -= segLen;
            if (bx + 1 < cols)
                ++bx;
        };

        if (xInBlock > 0)
        {
            const tjs_int segLen = std::min(blockSize - xInBlock, remaining);
            renderBlockSpan(segLen);
        }

        while (remaining >= blockSize)
            renderBlockSpan(blockSize);

        if (remaining > 0)
            renderBlockSpan(remaining);
    }
};

bool buildSrcViewFromProvider(iTVPScanLineProvider* provider, SrcView& outView)
{
    if (!provider)
        return false;
    tjs_int w = 0;
    tjs_int h = 0;
    tjs_int pitch = 0;
    if (TJS_FAILED(provider->GetWidth(&w)) ||
        TJS_FAILED(provider->GetHeight(&h)) ||
        TJS_FAILED(provider->GetPitchBytes(&pitch)))
        return false;
    if (w <= 0 || h <= 0)
        return false;
    const void* row0 = nullptr;
    if (TJS_FAILED(provider->GetScanLine(0, &row0)) || !row0)
        return false;
    outView = SrcView::fromContiguous(static_cast<const uint8_t*>(row0), pitch, w, h);
    return true;
}

class TransGlitchBase : public iTVPDivisibleTransHandler
{
protected:
    tjs_int refCount = 1;
    GlitchEngine engine;
    double progress = -1.0;
    tjs_uint64 startTick = 0;
    tjs_int64 duration = -1;

    virtual void onFrameUpdate(tjs_uint64 tick) = 0;
    virtual void onProcess(uint8_t* dstBuf,
                           tjs_int dstPitch,
                           const SrcView& src1,
                           const SrcView& src2,
                           const tTVPRect& rect) = 0;

public:
    TransGlitchBase(const GlitchConfig& cfg,
                    tjs_int width,
                    tjs_int height,
                    tjs_int blockSize,
                    tjs_int64 dur)
        : engine(cfg, width, height, blockSize), duration(dur)
    {
    }

    virtual ~TransGlitchBase() = default;

    tjs_error AddRef() override
    {
        ++refCount;
        return TJS_S_OK;
    }

    tjs_error Release() override
    {
        if (refCount == 1)
            delete this;
        else
            --refCount;
        return TJS_S_OK;
    }

    tjs_error SetOption(iTVPSimpleOptionProvider*) override
    {
        return TJS_S_OK;
    }

    tjs_error StartProcess(tjs_uint64 tick) override
    {
        if (progress < 0.0)
            startTick = tick;

        const tjs_uint64 elapsed = tick - startTick;
        if (duration >= 0 && elapsed >= static_cast<tjs_uint64>(duration))
            return TJS_S_FALSE;

        progress = (duration > 0)
                       ? (static_cast<double>(elapsed) / static_cast<double>(duration))
                       : 0.0;
        onFrameUpdate(tick);
        return TJS_S_TRUE;
    }

    tjs_error EndProcess() override
    {
        return TJS_S_TRUE;
    }

    tjs_error Process(tTVPDivisibleData* data) override
    {
        if (!data || !data->Dest || !data->Src1)
            return TJS_E_FAIL;
        if (data->Width <= 0 || data->Height <= 0)
            return TJS_S_OK;

        tjs_int dstPitch = 0;
        if (TJS_FAILED(data->Dest->GetPitchBytes(&dstPitch)))
            return TJS_E_FAIL;

        data->Dest->DiscardBeforeWrite(data->DestLeft, data->DestTop,
                                       data->Width, data->Height);
        void* dstRowPtr = nullptr;
        if (TJS_FAILED(data->Dest->GetScanLineForWrite(data->DestTop, &dstRowPtr)) ||
            !dstRowPtr)
            return TJS_E_FAIL;

        SrcView src1;
        if (!buildSrcViewFromProvider(const_cast<iTVPScanLineProvider*>(data->Src1), src1))
            return TJS_E_FAIL;

        SrcView src2;
        if (data->Src2)
        {
            if (!buildSrcViewFromProvider(const_cast<iTVPScanLineProvider*>(data->Src2), src2))
                return TJS_E_FAIL;
        }

        uint8_t* dstBuf =
            static_cast<uint8_t*>(dstRowPtr) + static_cast<intptr_t>(data->DestLeft) * 4;
        const tTVPRect rect(data->Left, data->Top, data->Left + data->Width,
                            data->Top + data->Height);
        onProcess(dstBuf, dstPitch, src1, src2, rect);
        return TJS_S_OK;
    }

    tjs_error MakeFinalImage(iTVPScanLineProvider** dest,
                             iTVPScanLineProvider* src1,
                             iTVPScanLineProvider* src2) override
    {
        if (dest)
            *dest = src2 ? src2 : src1;
        return TJS_S_OK;
    }
};

class TransGlitch final : public TransGlitchBase
{
    double gammaIn = 1.0;
    double gammaOut = 1.0;

public:
    TransGlitch(const GlitchConfig& cfg,
                tjs_int width,
                tjs_int height,
                tjs_int blockSize,
                tjs_int timeMs,
                double gIn,
                double gOut)
        : TransGlitchBase(cfg, width, height, blockSize, timeMs),
          gammaIn(gIn),
          gammaOut(gOut)
    {
    }

protected:
    void onFrameUpdate(tjs_uint64 tick) override
    {
        engine.reseed(tick);
        engine.generateNoise();
        engine.generateBlocks();
        engine.generateRowResetMask(progress);
    }

    void onProcess(uint8_t* dstBuf,
                   tjs_int dstPitch,
                   const SrcView& src1,
                   const SrcView& src2,
                   const tTVPRect& rect) override
    {
        const double coef1 = std::pow(progress, gammaIn);
        const double coef2 = std::pow(1.0 - progress, gammaOut);
        engine.renderExchangeRect(dstBuf, dstPitch, src1, src2, coef1, coef2, rect);
    }
};

class FadeGlitch final : public TransGlitchBase
{
    double gamma = 1.0;
    tjs_uint32 targetColor = 0;
    tjs_uint32 currentColor = 0x808080;
    bool hasFadeColor = false;
    bool fadeIn = false;

    tjs_uint32 blendFadeColor(double blend) const
    {
        const double inv = 1.0 - blend;
        const auto ch = [blend, inv](tjs_uint8 c) -> tjs_uint32 {
            const double val = static_cast<double>(c) * blend + 128.0 * inv;
            return static_cast<tjs_uint32>(std::clamp(static_cast<int>(val), 0, 255));
        };
        const tjs_uint32 c0 = ch(static_cast<tjs_uint8>(targetColor & 0xff));
        const tjs_uint32 c1 = ch(static_cast<tjs_uint8>((targetColor >> 8) & 0xff));
        const tjs_uint32 c2 = ch(static_cast<tjs_uint8>((targetColor >> 16) & 0xff));
        return c0 | (c1 << 8) | (c2 << 16);
    }

public:
    FadeGlitch(const GlitchConfig& cfg,
               tjs_int width,
               tjs_int height,
               tjs_int blockSize,
               tjs_int timeMs,
               double g,
               tjs_uint32 color,
               bool isFadeIn)
        : TransGlitchBase(cfg, width, height, blockSize, timeMs),
          gamma(g),
          targetColor(color),
          hasFadeColor((color & 0xffffff) != 0x808080),
          fadeIn(isFadeIn)
    {
    }

protected:
    void onFrameUpdate(tjs_uint64 tick) override
    {
        const double t = fadeIn ? (1.0 - progress) : progress;
        currentColor = blendFadeColor(t * t);
        engine.reseed(tick);
        engine.generateNoise();
        engine.generateBlocks();
    }

    void onProcess(uint8_t* dstBuf,
                   tjs_int dstPitch,
                   const SrcView& src1,
                   const SrcView& src2,
                   const tTVPRect& rect) override
    {
        const double t = fadeIn ? (1.0 - progress) : progress;
        const double coef = std::pow(t, gamma);
        const SrcView& src = (fadeIn && src2.base) ? src2 : src1;
        engine.renderRect(dstBuf, dstPitch, src, rect, coef);
        if (hasFadeColor)
            GlitchEngine::applyFadeColor(dstBuf, dstPitch, currentColor, rect);
    }
};

class LoopGlitch final : public TransGlitchBase
{
    iTVPSimpleOptionProvider* options = nullptr;
    double coef = 1.0;
    bool breakRequested = false;

public:
    LoopGlitch(const GlitchConfig& cfg,
               tjs_int width,
               tjs_int height,
               tjs_int blockSize,
               iTVPSimpleOptionProvider* opts)
        : TransGlitchBase(cfg, width, height, blockSize, -1)
    {
        SetOption(opts);
    }

    ~LoopGlitch() override
    {
        if (options)
        {
            options->Release();
            options = nullptr;
        }
    }

    tjs_error SetOption(iTVPSimpleOptionProvider* opts) override
    {
        if (opts == options)
            return TJS_S_OK;
        if (options)
            options->Release();
        options = opts;
        if (options)
            options->AddRef();
        return TJS_S_OK;
    }

    tjs_error EndProcess() override
    {
        return breakRequested ? TJS_S_FALSE : TJS_S_TRUE;
    }

protected:
    void onFrameUpdate(tjs_uint64 tick) override
    {
        if (options)
        {
            tTJSVariant var;
            if (TJS_SUCCEEDED(options->GetValue(TJS_N("coef"), &var)) &&
                var.Type() != tvtVoid)
            {
                coef = static_cast<double>(var.AsReal());
            }
            var.Clear();
            if (TJS_SUCCEEDED(options->GetValue(TJS_N("break"), &var)) &&
                var.Type() != tvtVoid)
            {
                breakRequested = var.operator bool();
            }
        }
        engine.reseed(tick);
        engine.generateNoise();
        engine.generateBlocks();
    }

    void onProcess(uint8_t* dstBuf,
                   tjs_int dstPitch,
                   const SrcView& src1,
                   const SrcView&,
                   const tTVPRect& rect) override
    {
        engine.renderRect(dstBuf, dstPitch, src1, rect, coef);
    }
};

enum class GlitchTransKind
{
    Glitch,
    FadeGlitch,
    LoopGlitch,
};

class GlitchTransProvider final : public iTVPTransHandlerProvider
{
    tjs_int refCount = 1;
    const tjs_char* name = nullptr;
    GlitchTransKind kind;
    tTVPTransType transType;
    tTVPTransUpdateType updateType;
    bool requireSameSize;

public:
    GlitchTransProvider(const tjs_char* transName,
                        GlitchTransKind transKind,
                        tTVPTransType type,
                        tTVPTransUpdateType uType,
                        bool sameSize)
        : name(transName),
          kind(transKind),
          transType(type),
          updateType(uType),
          requireSameSize(sameSize)
    {
    }

    tjs_error AddRef() override
    {
        ++refCount;
        return TJS_S_OK;
    }

    tjs_error Release() override
    {
        if (refCount == 1)
            delete this;
        else
            --refCount;
        return TJS_S_OK;
    }

    tjs_error GetName(const tjs_char** outName) override
    {
        if (!outName)
            return TJS_E_FAIL;
        *outName = name;
        return TJS_S_OK;
    }

    tjs_error StartTransition(iTVPSimpleOptionProvider* options,
                              iTVPSimpleImageProvider*,
                              tTVPLayerType,
                              tjs_uint src1w,
                              tjs_uint src1h,
                              tjs_uint src2w,
                              tjs_uint src2h,
                              tTVPTransType* type,
                              tTVPTransUpdateType* updatetype,
                              iTVPBaseTransHandler** handler) override
    {
        if (!handler || !options)
            return TJS_E_FAIL;

        if (requireSameSize && (src1w != src2w || src1h != src2h))
            return TJS_E_FAIL;

        if (type)
            *type = transType;
        if (updatetype)
            *updatetype = updateType;

        const GlitchConfig cfg = loadConfigFromOptions(options);
        tjs_int blockSize = readOptionInt(options, TJS_N("block"), 16);
        if (blockSize <= 0)
            blockSize = 16;

        iTVPBaseTransHandler* created = nullptr;
        switch (kind)
        {
        case GlitchTransKind::Glitch:
        {
            tjs_int timeMs = readOptionInt(options, TJS_N("time"), -1);
            if (timeMs < 0)
                return TJS_E_FAIL;
            if (timeMs < 2)
                timeMs = 2;
            const double gammaIn = readOptionReal(options, TJS_N("gamma_in"), 1.0);
            const double gammaOut = readOptionReal(options, TJS_N("gamma_out"), 1.0);
            created = new TransGlitch(cfg, static_cast<tjs_int>(src1w),
                                      static_cast<tjs_int>(src1h), blockSize,
                                      timeMs, gammaIn, gammaOut);
            break;
        }
        case GlitchTransKind::FadeGlitch:
        {
            tjs_int timeMs = readOptionInt(options, TJS_N("time"), -1);
            if (timeMs < 0)
                return TJS_E_FAIL;
            if (timeMs < 2)
                timeMs = 2;
            const bool noFade = readOptionInt(options, TJS_N("nofade"), 0) != 0;
            const bool fadeIn = readOptionInt(options, TJS_N("fadein"), 0) != 0;
            const double gamma = readOptionReal(
                options, fadeIn ? TJS_N("gamma_in") : TJS_N("gamma_out"), 1.0);
            const tjs_uint32 color =
                noFade ? 0x808080u
                       : static_cast<tjs_uint32>(
                             readOptionInt64(options, TJS_N("color"), 0));
            created = new FadeGlitch(cfg, static_cast<tjs_int>(src1w),
                                     static_cast<tjs_int>(src1h), blockSize,
                                     timeMs, gamma, color, fadeIn);
            break;
        }
        case GlitchTransKind::LoopGlitch:
            created = new LoopGlitch(cfg, static_cast<tjs_int>(src1w),
                                     static_cast<tjs_int>(src1h), blockSize,
                                     options);
            break;
        }

        *handler = created;
        return created ? TJS_S_OK : TJS_E_FAIL;
    }
};

tTJSNI_BaseLayer* layerFromDispatch(iTJSDispatch2* obj)
{
    if (!obj)
        return nullptr;
    tTJSNI_BaseLayer* layer = nullptr;
    if (TJS_FAILED(obj->NativeInstanceSupport(
            TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID,
            reinterpret_cast<iTJSNativeInstance**>(&layer))))
    {
        return nullptr;
    }
    return layer;
}

bool intersectRect(tTVPRect& target, const tTVPRect& clip)
{
    target.left = std::max(target.left, clip.left);
    target.top = std::max(target.top, clip.top);
    target.right = std::min(target.right, clip.right);
    target.bottom = std::min(target.bottom, clip.bottom);
    if (target.left >= target.right || target.top >= target.bottom)
    {
        target.clear();
        return false;
    }
    return true;
}

tjs_error executeGlitchCopy(tTJSNI_BaseLayer* dstLayer,
                            tTJSNI_BaseLayer* srcLayer,
                            iTJSDispatch2* optionsDict,
                            iTJSDispatch2* objthis,
                            tjs_int dleft,
                            tjs_int dtop,
                            tjs_int sleft,
                            tjs_int stop,
                            tjs_int swidth,
                            tjs_int sheight,
                            bool useFullSrc)
{
    if (!dstLayer || !srcLayer || !optionsDict)
        return TJS_E_INVALIDPARAM;

    tTVPBaseTexture* dstImage = dstLayer->GetMainImage();
    tTVPBaseTexture* srcImage = srcLayer->GetMainImage();
    if (!dstImage || !srcImage)
        return TJS_E_INVALIDPARAM;

    const tjs_int dstW = static_cast<tjs_int>(dstImage->GetWidth());
    const tjs_int dstH = static_cast<tjs_int>(dstImage->GetHeight());
    const tjs_int srcW = static_cast<tjs_int>(srcImage->GetWidth());
    const tjs_int srcH = static_cast<tjs_int>(srcImage->GetHeight());
    if (dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0)
        return TJS_E_INVALIDPARAM;

    if (useFullSrc)
    {
        swidth = srcW;
        sheight = srcH;
    }

    tTVPRect srcRect(sleft, stop, sleft + swidth, stop + sheight);
    if (!intersectRect(srcRect, tTVPRect(0, 0, srcW, srcH)))
        return TJS_S_OK;

    const tjs_int mappedLeft = dleft + (srcRect.left - sleft);
    const tjs_int mappedTop = dtop + (srcRect.top - stop);
    tTVPRect dstRect(mappedLeft, mappedTop,
                     mappedLeft + srcRect.get_width(),
                     mappedTop + srcRect.get_height());

    tTVPRect dstBounds(0, 0, dstW, dstH);
    const tTVPRect& layerClip = dstLayer->GetClip();
    if (layerClip.left < layerClip.right && layerClip.top < layerClip.bottom)
        intersectRect(dstBounds, layerClip);
    if (!intersectRect(dstRect, dstBounds))
        return TJS_S_OK;

    srcRect.left += (dstRect.left - mappedLeft);
    srcRect.top += (dstRect.top - mappedTop);
    srcRect.right = srcRect.left + dstRect.get_width();
    srcRect.bottom = srcRect.top + dstRect.get_height();

    const tjs_int copyW = dstRect.get_width();
    const tjs_int copyH = dstRect.get_height();

    const auto* srcPixels =
        static_cast<const uint8_t*>(srcLayer->GetMainImagePixelBuffer());
    const tjs_int srcPitch = srcLayer->GetMainImagePixelBufferPitch();
    if (!srcPixels || srcPitch == 0)
        return TJS_E_FAIL;

    std::vector<uint8_t> selfSnapshot;
    SrcView srcView;
    const uint8_t* srcRegionStart =
        srcPixels + static_cast<intptr_t>(srcRect.top) * srcPitch +
        static_cast<intptr_t>(srcRect.left) * 4;

    if (srcLayer == dstLayer)
    {
        const tjs_int snapPitch = copyW * 4;
        selfSnapshot.resize(static_cast<size_t>(snapPitch) * static_cast<size_t>(copyH));
        for (tjs_int y = 0; y < copyH; ++y)
        {
            std::memcpy(selfSnapshot.data() + static_cast<size_t>(y) * snapPitch,
                        srcRegionStart + static_cast<intptr_t>(y) * srcPitch,
                        static_cast<size_t>(snapPitch));
        }
        srcView = SrcView::fromContiguous(selfSnapshot.data(), snapPitch, copyW, copyH);
    }
    else
    {
        srcView = SrcView::fromContiguous(srcRegionStart, srcPitch, copyW, copyH);
    }

    auto* dstPixels =
        static_cast<uint8_t*>(dstLayer->GetMainImagePixelBufferForWrite());
    const tjs_int dstPitch = dstLayer->GetMainImagePixelBufferPitch();
    if (!dstPixels || dstPitch == 0)
        return TJS_E_FAIL;

    uint8_t* dstStart = dstPixels + static_cast<intptr_t>(dstRect.top) * dstPitch +
                        static_cast<intptr_t>(dstRect.left) * 4;

    const GlitchConfig cfg = loadConfigFromDict(optionsDict, objthis);
    tjs_int blockSize = readDictInt(optionsDict, objthis, TJS_N("size"), 16);
    if (blockSize <= 0)
        blockSize = 16;

    tjs_int64 seed = 0;
    if (!readDictInt64(optionsDict, objthis, TJS_N("seed"), seed))
        seed = static_cast<tjs_int64>(TVPGetTickCount());

    const double coef = readDictReal(optionsDict, objthis, TJS_N("coef"), 1.0);

    GlitchEngine engine(cfg, copyW, copyH, blockSize);
    engine.reseed(static_cast<uint64_t>(seed));
    engine.generateNoise();
    engine.generateBlocks();
    engine.renderRect(dstStart, dstPitch, srcView, tTVPRect(0, 0, copyW, copyH), coef);

    dstLayer->Update(dstRect);
    return TJS_S_OK;
}

std::vector<iTVPTransHandlerProvider*> GlitchProviders;

void initGlitchEffectPlugin()
{
    auto addProvider = [](GlitchTransProvider* provider) {
        try
        {
            TVPAddTransHandlerProvider(provider);
        }
        catch (...)
        {
            provider->Release();
            throw;
        }
        GlitchProviders.push_back(provider);
    };

    addProvider(new GlitchTransProvider(
        TJS_N("glitch"), GlitchTransKind::Glitch, ttExchange, tutDivisibleFade, true));
    addProvider(new GlitchTransProvider(
        TJS_N("fadeglitch"), GlitchTransKind::FadeGlitch, ttSimple, tutDivisibleFade, false));
    addProvider(new GlitchTransProvider(
        TJS_N("loopglitch"), GlitchTransKind::LoopGlitch, ttSimple, tutDivisibleFade, false));
}

void doneGlitchEffectPlugin()
{
    for (auto it = GlitchProviders.rbegin(); it != GlitchProviders.rend(); ++it)
    {
        TVPRemoveTransHandlerProvider(*it);
        (*it)->Release();
    }
    GlitchProviders.clear();
}

} // namespace

class GlitchLayerExt
{
public:
    static tjs_error TJS_INTF_METHOD doGlitch(tTJSVariant* result,
                                              tjs_int numparams,
                                              tTJSVariant** param,
                                              iTJSDispatch2* objthis)
    {
        if (result)
            result->Clear();
        if (numparams < 2)
            return TJS_E_BADPARAMCOUNT;
        if (!param || !param[0] || !param[1] ||
            param[0]->Type() != tvtObject || param[1]->Type() != tvtObject)
        {
            return TJS_E_INVALIDPARAM;
        }

        tTJSNI_BaseLayer* dstLayer = layerFromDispatch(objthis);
        tTJSNI_BaseLayer* srcLayer = layerFromDispatch(param[0]->AsObjectNoAddRef());
        iTJSDispatch2* optionsDict = param[1]->AsObjectNoAddRef();
        return executeGlitchCopy(dstLayer, srcLayer, optionsDict, objthis,
                                 0, 0, 0, 0, 0, 0, true);
    }

    static tjs_error TJS_INTF_METHOD glitchCopy(tTJSVariant* result,
                                                tjs_int numparams,
                                                tTJSVariant** param,
                                                iTJSDispatch2* objthis)
    {
        if (result)
            result->Clear();
        if (numparams < 8)
            return TJS_E_BADPARAMCOUNT;
        if (!param || !param[2] || !param[7] ||
            param[2]->Type() != tvtObject || param[7]->Type() != tvtObject)
        {
            return TJS_E_INVALIDPARAM;
        }

        const tjs_int dleft =
            (param[0] && param[0]->Type() != tvtVoid) ? static_cast<tjs_int>(*param[0]) : 0;
        const tjs_int dtop =
            (param[1] && param[1]->Type() != tvtVoid) ? static_cast<tjs_int>(*param[1]) : 0;
        const tjs_int sleft =
            (param[3] && param[3]->Type() != tvtVoid) ? static_cast<tjs_int>(*param[3]) : 0;
        const tjs_int stop =
            (param[4] && param[4]->Type() != tvtVoid) ? static_cast<tjs_int>(*param[4]) : 0;

        tTJSNI_BaseLayer* dstLayer = layerFromDispatch(objthis);
        tTJSNI_BaseLayer* srcLayer = layerFromDispatch(param[2]->AsObjectNoAddRef());
        iTJSDispatch2* optionsDict = param[7]->AsObjectNoAddRef();
        if (!dstLayer || !srcLayer || !optionsDict)
            return TJS_E_INVALIDPARAM;

        tTVPBaseTexture* srcImage = srcLayer->GetMainImage();
        if (!srcImage)
            return TJS_E_INVALIDPARAM;

        const tjs_int swidth = (param[5] && param[5]->Type() != tvtVoid)
                                   ? static_cast<tjs_int>(*param[5])
                                   : static_cast<tjs_int>(srcImage->GetWidth());
        const tjs_int sheight = (param[6] && param[6]->Type() != tvtVoid)
                                    ? static_cast<tjs_int>(*param[6])
                                    : static_cast<tjs_int>(srcImage->GetHeight());

        return executeGlitchCopy(dstLayer, srcLayer, optionsDict, objthis,
                                 dleft, dtop, sleft, stop, swidth, sheight, false);
    }
};

NCB_PRE_REGIST_CALLBACK(initGlitchEffectPlugin);
NCB_POST_UNREGIST_CALLBACK(doneGlitchEffectPlugin);

NCB_ATTACH_CLASS(GlitchLayerExt, Layer)
{
    RawCallback(TJS_N("doGlitch"), &GlitchLayerExt::doGlitch, 0);
    RawCallback(TJS_N("glitchCopy"), &GlitchLayerExt::glitchCopy, 0);
}
