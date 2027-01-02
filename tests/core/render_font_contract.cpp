// Standalone Android contract for affine coverage, DrawGlyph bitmap lifetime
// and prerendered glyph size/scaling checks. All inputs are generated here.
#include "tjsCommHead.h"

#include "FreeTypeFontRasterizer.h"
#include "LayerBitmap.h"
#include "PlatformFile.h"
#include "RenderManager.h"
#include "TVPCompositor.h"
#include "TVPFont.h"
#include "TVPSettings.h"
#include "TVPStorage.h"
#include "gl/tvpgl.h"
#include "tjsVariant.h"
#if defined(KR_CONTRACT_WGPU)
#include "wgpu/Output.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace
{
void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "RenderFontContract failed: %s:%d: %s\n", file, line, expr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

constexpr uint8_t kBg[4] = {40, 80, 120, 255};
constexpr uint8_t kSrc[4] = {230, 30, 50, 255};
constexpr uint8_t kMagenta[4] = {250, 0, 250, 255};
constexpr uint8_t kGreen[4] = {0, 240, 20, 255};

void WriteBytes(const std::string& path, const std::vector<uint8_t>& bytes)
{
    std::ofstream out(path, std::ios::binary);
    CHECK(out.good());
    if (!bytes.empty())
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    CHECK(out.good());
}

std::vector<uint8_t> DecodeBase64(const char* text)
{
    auto value = [](char c) -> int
    {
        if (c >= 'A' && c <= 'Z')
            return c - 'A';
        if (c >= 'a' && c <= 'z')
            return c - 'a' + 26;
        if (c >= '0' && c <= '9')
            return c - '0' + 52;
        if (c == '+')
            return 62;
        if (c == '/')
            return 63;
        return -1;
    };
    std::vector<uint8_t> out;
    int carry = 0;
    int bits = 0;
    for (const char* p = text; *p; ++p)
    {
        if (*p == '=')
            break;
        const int v = value(*p);
        if (v < 0)
            continue;
        carry = (carry << 6) | v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((carry >> bits) & 0xff));
        }
    }
    return out;
}

const char* kPrimaryFontBase64 =
    "AAEAAAAKAIAAAwAgT1MvMkUhRDUAAAEoAAAAYGNtYXAADACUAAABkAAAADRnbHlm99FWagAAAcwAAAAaaGVhZDAj"
    "d4wAAACsAAAANmhoZWEImwBmAAAA5AAAACRobXR4BEwAAAAAAYgAAAAGbG9jYQANAAAAAAHEAAAABm1heHAABAAG"
    "AAABCAAAACBuYW1lfJGvBAAAAegAAABmcG9zdDEGAmcAAAJQAAAAKQABAAAAAQAAVjUTnF8PPPUAAQPoAAAAAOdb"
    "mfgAAAAA51uZ+ABkAAAB9AK8AAAAAwACAAAAAAAAAAEAAAMg/zgAAAJYAfT+1AOEAAEAAAAAAAAAAAAAAAAAAAAB"
    "AAEAAAACAAQAAQAAAAAAAgAAAAAAAAAAAAAAAAAAAAAAAwJYAZAABQAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAPz8/PwAAAEEAQQMg/zgAAAMgAMgAAAAAAAAAAAAAAAAAAAAgAAACWAAA"
    "AfQAAAAAAAIAAAADAAAAFAADAAEAAAAUAAQAIAAAAAQABAABAAAAQf//AAAAQf///8AAAQAAAAAAAAAAAA0AAAAB"
    "AGQAAAH0ArwAAwAAMxEhEWQBkAK8/UQAAAAAAAAEADYAAQAAAAAAAQAJAAAAAQAAAAAAAgAHAAkAAwABBAkAAQAS"
    "ABAAAwABBAkAAgAOACJLclByaW1hcnlSZWd1bGFyAEsAcgBQAHIAaQBtAGEAcgB5AFIAZQBnAHUAbABhAHIAAAAC"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAIAAAECAmcwAAAA";

const char* kFallbackFontBase64 =
    "AAEAAAAKAIAAAwAgT1MvMkUiRDYAAAEoAAAAYGNtYXAADACVAAABkAAAADRnbHlm99FWagAAAcwAAAAaaGVhZDAj"
    "d4wAAACsAAAANmhoZWEImwBmAAAA5AAAACRobXR4BEwAAAAAAYgAAAAGbG9jYQANAAAAAAHEAAAABm1heHAABAAG"
    "AAABCAAAACBuYW1lwQtDDwAAAegAAABpcG9zdDEGAmcAAAJUAAAAKQABAAAAAQAAzT/re18PPPUAAQPoAAAAAOdb"
    "mfgAAAAA51uZ+ABkAAAB9AK8AAAAAwACAAAAAAAAAAEAAAMg/zgAAAJYAfT+1AOEAAEAAAAAAAAAAAAAAAAAAAAB"
    "AAEAAAACAAQAAQAAAAAAAgAAAAAAAAAAAAAAAAAAAAAAAwJYAZAABQAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAPz8/PwAAAEIAQgMg/zgAAAMgAMgAAAAAAAAAAAAAAAAAAAAgAAACWAAA"
    "AfQAAAAAAAIAAAADAAAAFAADAAEAAAAUAAQAIAAAAAQABAABAAAAQv//AAAAQv///78AAQAAAAAAAAAAAA0AAAAB"
    "AGQAAAH0ArwAAwAAMxEhEWQBkAK8/UQAAAAAAAAEADYAAQAAAAAAAQAKAAAAAQAAAAAAAgAHAAoAAwABBAkAAQAU"
    "ABEAAwABBAkAAgAOACVLckZhbGxiYWNrUmVndWxhcgBLAHIARgBhAGwAbABiAGEAYwBrAFIAZQBnAHUAbABhAHIA"
    "AAAAAgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAACAAABAgJnMAAAAA==";

// Same family and 'B' glyph as kFallbackFontBase64, plus a distinct U+00A0 /
// U+3000 glyph so fallback measurement, draw rectangles and bitmaps can be
// compared against a face that contains the character directly.
const char* kFallbackUnicodeFontBase64 =
    "AAEAAAAKAIAAAwAgT1MvMkUiRDYAAAEoAAAAYGNtYXAAszCsAAABlAAAAERnbHlmwhGMnAAAAeAAAAAyaGVhZDAk"
    "RoAAAACsAAAANmhoZWEG2QBoAAAA5AAAACRobXR4BdwCJgAAAYgAAAAMbG9jYQANABkAAAHYAAAACG1heHAABQAG"
    "AAABCAAAACBuYW1lwQtDDwAAAhQAAABpcG9zdGqfMQUAAAKAAAAALgABAAAAAQAAxJ8eil8PPPUAAQPoAAAAAOdb"
    "mfgAAAAA51xo7ABkAAAB9AK8AAAAAwACAAAAAAAAAAEAAAMg/zgAAAJYADL+1AOEAAEAAAAAAAAAAAAAAAAAAAAD"
    "AAEAAAADAAQAAQAAAAAAAgAAAAAAAAAAAAAAAAAAAAAAAwJYAZAABQAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAPz8/PwAAAEIAQgMg/zgAAAMgAMgAAAAAAAAAAAAAAAAAAAAgAAACWAAAA"
    "lgB9AEsADIAAAACAAAAAwAAABQAAwABAAAAFAAEADAAAAAIAAgAAgAAAEIAoDAA//8AAABCAKAwAP///7//YtAC"
    "AAEAAAAAAAAAAAAAAAAADQAZAAEAZAAAAfQCvAADAAAzESERZAGQArz9RAAAAQCWAAABXgGQAAMAADMRMxGWyAGQ"
    "/nAAAAAAAAQANgABAAAAAAABAAoAAAABAAAAAAACAAcACgADAAEECQABABQAEQADAAEECQACAA4AJUtyRmFsbGJh"
    "Y2tSZWd1bGFyAEsAcgBGAGEAbABsAGIAYQBjAGsAUgBlAGcAdQBsAGEAcgAAAAACAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAMAAAECAQMCZzACZzEAAA==";

// Same family as kFallbackFontBase64 with fractional glyph metrics so hinting changes pixels.
const char* kHintedDefaultFontBase64 =
    "AAEAAAAKAIAAAwAgT1MvMkUiRDYAAAEoAAAAYGNtYXAADACVAAABkAAAADRnbHlmp2yL9wAAAcwAAAAaaGVhZC/yUW0A"
    "AACsAAAANmhoZWEIkQBwAAAA5AAAACRobXR4BEwAAAAAAYgAAAAGbG9jYQANAAAAAAHEAAAABm1heHAABAAGAAABCAAA"
    "ACBuYW1lwQtDDwAAAegAAABpcG9zdDEGAmcAAAJUAAAAKQABAAAAAQAAbn/Mi18PPPUAAQPoAAAAAOdbmfgAAAAA51xz"
    "nQBQAB4B1gLaAAAAAwACAAAAAAAAAAEAAAMg/zgAAAJYAfT+3gN6AAEAAAAAAAAAAAAAAAAAAAABAAEAAAACAAQAAQAA"
    "AAAAAgAAAAAAAAAAAAAAAAAAAAAAAwJYAZAABQAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAABAAAA"
    "AAAAAAAAAAAAPz8/PwAAAEIAQgMg/zgAAAMgAMgAAAAAAAAAAAAAAAAAAAAgAAACWAAAAfQAAAAAAAIAAAADAAAAFAAD"
    "AAEAAAAUAAQAIAAAAAQABAABAAAAQv//AAAAQv///78AAQAAAAAAAAAAAA0AAAABAFAAHgHWAtoAAwAANxEhEVABhh4C"
    "vP1EAAAAAAAEADYAAQAAAAAAAQAKAAAAAQAAAAAAAgAHAAoAAwABBAkAAQAUABEAAwABBAkAAgAOACVLckZhbGxiYWNr"
    "UmVndWxhcgBLAHIARgBhAGwAbABiAGEAYwBrAFIAZQBnAHUAbABhAHIAAAAAAgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAACAAABAgJnMAAAAA==";

// Distinct family with fractional B and U+00A0 glyphs so both hinting and
// fallback selection are observable.
const char* kHintedBundledFontBase64 =
    "AAEAAAAKAIAAAwAgT1MvMkUiRDYAAAEoAAAAYGNtYXAAszCsAAABlAAAAERnbHlm9E9EwgAAAeAAAAA0aGVhZC/yUWMA"
    "AACsAAAANmhoZWEGzwByAAAA5AAAACRobXR4BdwCJgAAAYgAAAAMbG9jYQANABoAAAHYAAAACG1heHAABQAGAAABCAAA"
    "ACBuYW1l0CNC9AAAAhQAAABpcG9zdGqfMQUAAAKAAAAALgABAAAAAQAAQmuYll8PPPUAAQPoAAAAAOdbmfgAAAAA51xz"
    "nQBQABQB1gLaAAAAAwACAAAAAAAAAAEAAAMg/zgAAAJYADL+3gN6AAEAAAAAAAAAAAAAAAAAAAADAAEAAAADAAQAAQAA"
    "AAAAAgAAAAAAAAAAAAAAAAAAAAAAAwJYAZAABQAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAABAAAA"
    "AAAAAAAAAAAAPz8/PwAAAEIAQgMg/zgAAAMgAMgAAAAAAAAAAAAAAAAAAAAgAAACWAAAAlgB9AEsADIAAAACAAAAAwAA"
    "ABQAAwABAAAAFAAEADAAAAAIAAgAAgAAAEIAoDAA//8AAABCAKAwAP///7//YtACAAEAAAAAAAAAAAAAAAAADQAaAAEA"
    "UAAeAdYC2gADAAA3ESERUAGGHgK8/UQAAQCCABQBaAGkAAMAADcRMxGC5hQBkP5wAAAAAAQANgABAAAAAAABAAoAAAAB"
    "AAAAAAACAAcACgADAAEECQABABQAEQADAAEECQACAA4AJUtyQnVuZGxlZFhSZWd1bGFyAEsAcgBCAHUAbgBkAGwAZQBk"
    "AFgAUgBlAGcAdQBsAGEAcgAAAAACAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAMAAAECAQMCZzACZzEAAA==";

struct TftGlyph
{
    uint16_t Char;
    uint16_t Width;
    uint16_t Height;
    int16_t OriginX;
    int16_t OriginY;
    int16_t IncX;
    int16_t IncY;
    int16_t Inc;
    std::vector<uint8_t> Raw;
};

void PutU16(std::vector<uint8_t>& out, size_t offset, uint16_t value)
{
    out[offset] = static_cast<uint8_t>(value & 0xff);
    out[offset + 1] = static_cast<uint8_t>(value >> 8);
}

void PutU32(std::vector<uint8_t>& out, size_t offset, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        out[offset + i] = static_cast<uint8_t>((value >> (i * 8)) & 0xff);
}

std::vector<uint8_t> MakeTft(const std::vector<TftGlyph>& glyphs)
{
    const uint32_t count = static_cast<uint32_t>(glyphs.size());
    const uint32_t charOffset = 36;
    const uint32_t indexOffset = (charOffset + count * 2 + 3) & ~3u;
    const uint32_t dataOffset = indexOffset + count * 20;
    std::vector<uint8_t> out(dataOffset, 0);
    std::memcpy(out.data(), "TVP pre-rendered font\x1a", 22);
    out[22] = 1; // version 1
    out[23] = 2; // 16 bit unicode
    PutU32(out, 24, count);
    PutU32(out, 28, charOffset);
    PutU32(out, 32, indexOffset);

    size_t dataCursor = dataOffset;
    for (uint32_t i = 0; i < count; ++i)
    {
        const TftGlyph& glyph = glyphs[i];
        PutU16(out, charOffset + i * 2, glyph.Char);
        const size_t entry = indexOffset + i * 20;
        PutU32(out, entry, static_cast<uint32_t>(dataCursor));
        PutU16(out, entry + 4, glyph.Width);
        PutU16(out, entry + 6, glyph.Height);
        PutU16(out, entry + 8, static_cast<uint16_t>(glyph.OriginX));
        PutU16(out, entry + 10, static_cast<uint16_t>(glyph.OriginY));
        PutU16(out, entry + 12, static_cast<uint16_t>(glyph.IncX));
        PutU16(out, entry + 14, static_cast<uint16_t>(glyph.IncY));
        PutU16(out, entry + 16, static_cast<uint16_t>(glyph.Inc));
        PutU16(out, entry + 18, 0);
        out.insert(out.end(), glyph.Raw.begin(), glyph.Raw.end());
        dataCursor += glyph.Raw.size();
    }
    return out;
}

tTVPFont MakeFont(const char* face, int height)
{
    tTVPFont font{};
    font.Height = height;
    font.Flags = 0;
    font.Angle = 0;
    font.Face = ttstr(face);
    return font;
}

void FillBitmap(tTVPNativeBaseBitmap& bmp, const uint8_t pixel[4])
{
    tjs_int pitch = bmp.GetPitchBytes();
    uint8_t* base = static_cast<uint8_t*>(bmp.GetScanLineForWrite(0));
    CHECK(base != nullptr);
    const int width = static_cast<int>(bmp.GetWidth());
    const int height = static_cast<int>(bmp.GetHeight());
    for (int y = 0; y < height; ++y)
    {
        uint8_t* row = base + static_cast<size_t>(y) * pitch;
        for (int x = 0; x < width; ++x)
            std::memcpy(row + x * 4, pixel, 4);
    }
}

uint32_t ReadPixel(tTVPNativeBaseBitmap& bmp, int x, int y)
{
    const uint8_t* row =
        static_cast<const uint8_t*>(bmp.GetScanLine(static_cast<tjs_uint>(y)));
    CHECK(row != nullptr);
    const uint8_t* p = row + x * 4;
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t PackPixel(const uint8_t pixel[4])
{
    return static_cast<uint32_t>(pixel[0]) | (static_cast<uint32_t>(pixel[1]) << 8) |
           (static_cast<uint32_t>(pixel[2]) << 16) | (static_cast<uint32_t>(pixel[3]) << 24);
}

void SetPixel(tTVPNativeBaseBitmap& bmp, int x, int y, const uint8_t pixel[4])
{
    uint8_t* row =
        static_cast<uint8_t*>(bmp.GetScanLineForWrite(static_cast<tjs_uint>(y)));
    CHECK(row != nullptr);
    std::memcpy(row + x * 4, pixel, 4);
}

void TestAffineRotation(iTVPRenderManager* mgr, const char* backend)
{
    TVPSetRenderManager(mgr);
    CHECK(TVPGetRenderManager() == mgr);
    const uint32_t bg = PackPixel(kBg);
    const uint32_t src = PackPixel(kSrc);

    // 45 and 90 degrees: bmCopy / opaque / hda=false / nearest / clear=false.
    for (int angle : {45, 90})
    {
        constexpr int W = 24, H = 24;
        tTVPBaseTexture dst(W, H, 32);
        tTVPBaseTexture source(8, 8, 32);
        FillBitmap(dst, kBg);
        FillBitmap(source, kSrc);

        const double rad = (angle == 90) ? (M_PI / 2.0) : (M_PI / 4.0);
        const double c = (angle == 90) ? 0.0 : std::cos(rad);
        const double s = (angle == 90) ? 1.0 : std::sin(rad);
        const double center = (W - 1) * 0.5;
        t2DAffineMatrix matrix{};
        matrix.a = c;
        matrix.b = s;
        matrix.c = -s;
        matrix.d = c;
        matrix.tx = center - 3.5 * c + 3.5 * s;
        matrix.ty = center - 3.5 * s - 3.5 * c;
        const tTVPRect srcRect(0, 0, 8, 8);
        const tTVPRect dstRect(0, 0, W, H);
        tTVPRect updated;
        CHECK(dst.AffineBlt(dstRect, &source, srcRect, matrix, bmCopy, 255, &updated, false,
                            stNearest, false, 0));

        int covered = 0;
        for (int y = 0; y < H; ++y)
        {
            for (int x = 0; x < W; ++x)
            {
                const double dx = x - center;
                const double dy = y - center;
                const double sx = 3.5 + c * dx + s * dy;
                const double sy = 3.5 - s * dx + c * dy;
                const bool inside = sx >= -0.5 && sx < 7.5 && sy >= -0.5 && sy < 7.5;
                const uint32_t px = ReadPixel(dst, x, y);
                CHECK(px == (inside ? src : bg));
                covered += inside ? 1 : 0;
            }
        }
        CHECK(covered == (angle == 90 ? 64 : 60));
        CHECK(ReadPixel(dst, 12, 12) == src);
        CHECK(ReadPixel(dst, 0, 0) == bg);
        CHECK(ReadPixel(dst, W - 1, 0) == bg);
        CHECK(ReadPixel(dst, 0, H - 1) == bg);
        CHECK(ReadPixel(dst, W - 1, H - 1) == bg);
    }

    // One-pixel source tile next to magenta neighbors: rotation must not bleed
    // neighboring pixels into the crop.
    {
        constexpr int W = 20, H = 20;
        tTVPBaseTexture dst(W, H, 32);
        tTVPBaseTexture source(4, 4, 32);
        FillBitmap(dst, kBg);
        FillBitmap(source, kMagenta);
        SetPixel(source, 1, 1, kGreen);
        t2DAffineMatrix matrix{};
        const double c = std::cos(M_PI / 4.0) * 6.0;
        const double s = std::sin(M_PI / 4.0) * 6.0;
        matrix.a = c;
        matrix.b = s;
        matrix.c = -s;
        matrix.d = c;
        matrix.tx = 10.0;
        matrix.ty = 10.0;
        tTVPRect updated;
        CHECK(dst.AffineBlt(tTVPRect(0, 0, W, H), &source, tTVPRect(1, 1, 2, 2), matrix, bmCopy,
                            255, &updated, false, stNearest, false, 0));
        const uint32_t bg = PackPixel(kBg);
        const uint32_t green = PackPixel(kGreen);
        const uint32_t magenta = PackPixel(kMagenta);
        int covered = 0;
        for (int y = 0; y < H; ++y)
        {
            for (int x = 0; x < W; ++x)
            {
                const double dx = x - 10.0;
                const double dy = y - 10.0;
                const double u = (std::cos(M_PI / 4.0) * dx + std::sin(M_PI / 4.0) * dy) / 6.0;
                const double v = (-std::sin(M_PI / 4.0) * dx + std::cos(M_PI / 4.0) * dy) / 6.0;
                const bool inside = u >= -0.5 && u < 0.5 && v >= -0.5 && v < 0.5;
                const uint32_t px = ReadPixel(dst, x, y);
                CHECK(px == (inside ? green : bg));
                CHECK(px != magenta);
                covered += inside ? 1 : 0;
            }
        }
        CHECK(covered == 41);
        CHECK(ReadPixel(dst, 10, 10) == green);
    }
    std::printf("render_font_contract affine backend=%s passed\n", backend);
}

class TemporaryGlyphDispatch final : public tTJSDispatch
{
public:
    bool bitmapCalled = false;
    bool colorsCalled = false;
    tjs_int width = 2;
    tjs_int height = 2;
    bool nonOctetBitmap = false;
    bool truncatedBitmap = false;

    tjs_error PropGet(tjs_uint32 flag,
                      const tjs_char* membername,
                      tjs_uint32* hint,
                      tTJSVariant* result,
                      iTJSDispatch2* objthis) override
    {
        (void)flag;
        (void)hint;
        (void)objthis;
        if (membername && TJS_strcmp(membername, TJS_N("count")) == 0)
        {
            if (result)
                *result = static_cast<tjs_int>(9);
            return TJS_S_OK;
        }
        return TJS_E_MEMBERNOTFOUND;
    }

    tjs_error PropGetByNum(tjs_uint32 flag,
                           tjs_int num,
                           tTJSVariant* result,
                           iTJSDispatch2* objthis) override
    {
        (void)flag;
        (void)objthis;
        if (!result)
            return TJS_S_OK;
        if (num >= 0 && num < 7)
        {
            // OriginY cancels the 20px font ascent in DrawGlyph and keeps the glyph on top.
            const tjs_int values[7] = {width, height, 0, 16, 2, 0, 2};
            *result = values[num];
            return TJS_S_OK;
        }
        if (num == 7)
        {
            bitmapCalled = true;
            if (nonOctetBitmap)
            {
                *result = static_cast<tjs_int>(1);
                return TJS_S_OK;
            }
            const tjs_uint8 pixels[4] = {255, 255, 255, 255};
            tTJSVariantOctet* octet = TJSAllocVariantOctet(pixels, truncatedBitmap ? 3 : 4);
            *result = octet;
            octet->Release();
            return TJS_S_OK;
        }
        if (num == 8)
        {
            colorsCalled = true;
            *result = static_cast<tjs_int>(256);
            return TJS_S_OK;
        }
        return TJS_E_MEMBERNOTFOUND;
    }
};

void TestDrawGlyphTemporaryGetter(iTVPRenderManager* mgr)
{
    TVPSetRenderManager(mgr);
    tTVPBaseTexture bitmap(16, 16, 32);
    FillBitmap(bitmap, kBg);
    bitmap.SetFont(MakeFont("KrPrimary", -20));
    TemporaryGlyphDispatch glyph;
    bitmap.DrawGlyph(&glyph, tTVPRect(0, 0, 16, 16), 2, 3, 0xffffffffu, bmAlphaOnAlpha, 255,
                     false, true);
    CHECK(glyph.bitmapCalled);
    CHECK(glyph.colorsCalled);
    int changed = 0;
    const uint32_t bg = PackPixel(kBg);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
            changed += ReadPixel(bitmap, x, y) != bg ? 1 : 0;
    CHECK(changed > 0);

    auto checkRejected = [&](iTJSDispatch2* malformed)
    {
        bool rejected = false;
        try
        {
            bitmap.DrawGlyph(malformed, tTVPRect(0, 0, 16, 16), 2, 3, 0xffffffffu,
                             bmAlphaOnAlpha, 255, false, true);
        }
        catch (const TJS::eTJS&)
        {
            rejected = true;
        }
        CHECK(rejected);
    };
    checkRejected(nullptr);
    TemporaryGlyphDispatch nonOctet;
    nonOctet.nonOctetBitmap = true;
    checkRejected(&nonOctet);
    TemporaryGlyphDispatch truncated;
    truncated.truncatedBitmap = true;
    checkRejected(&truncated);
    TemporaryGlyphDispatch negativeWidth;
    negativeWidth.width = -1;
    checkRejected(&negativeWidth);
    TemporaryGlyphDispatch negativeHeight;
    negativeHeight.height = -1;
    checkRejected(&negativeHeight);
}

void TestCopy9Patch(iTVPRenderManager* mgr)
{
    TVPSetRenderManager(mgr);
    tTVPBaseTexture source(12, 12, 32);
    tTVPBaseTexture output(10, 10, 32);
    const uint8_t transparent[4] = {0, 0, 0, 0};
    FillBitmap(source, transparent);
    FillBitmap(output, kBg);
    for (int y = 1; y < 11; ++y)
        for (int x = 1; x < 11; ++x)
            SetPixel(source, x, y, kGreen);
    SetPixel(source, 3, 0, kMagenta);
    SetPixel(source, 0, 3, kMagenta);
    tTVPRect margin;
    CHECK(output.Copy9Patch(&source, margin));
    const uint32_t green = PackPixel(kGreen);
    for (int y = 0; y < 10; ++y)
        for (int x = 0; x < 10; ++x)
            CHECK(ReadPixel(output, x, y) == green);
}

void TestDirectTrianglesKeepPixelEdges(iTVPRenderManager* mgr)
{
    TVPSetRenderManager(mgr);
    tTVPBaseTexture direct(12, 12, 32);
    tTVPBaseTexture affine(12, 12, 32);
    tTVPBaseTexture source(4, 4, 32);
    FillBitmap(direct, kBg);
    FillBitmap(affine, kBg);
    FillBitmap(source, kGreen);

    const tTVPPointD srcPoints[6] = {{0, 0}, {4, 0}, {0, 4}, {4, 0}, {0, 4}, {4, 4}};
    const tTVPPointD dstPoints[6] = {{3, 3}, {7, 3}, {3, 7}, {7, 3}, {3, 7}, {7, 7}};
    tRenderTexQuadArray::Element element(source.GetTexture(), srcPoints);
    const int stretchType = mgr->EnumParameterID("StretchType");
    mgr->SetParameterInt(stretchType, stNearest);
    mgr->OperateTriangles(mgr->GetRenderMethod(255, false, bmCopy), 2, direct.GetTexture(),
                          nullptr, tTVPRect(0, 0, 12, 12), dstPoints,
                          tRenderTexQuadArray(&element, 1));
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 12; ++x)
            CHECK(ReadPixel(direct, x, y) ==
                  (x >= 3 && x < 7 && y >= 3 && y < 7 ? PackPixel(kGreen) : PackPixel(kBg)));

    t2DAffineMatrix matrix{};
    matrix.a = 1.0;
    matrix.d = 1.0;
    matrix.tx = 3.0;
    matrix.ty = 3.0;
    tTVPRect updated;
    CHECK(affine.AffineBlt(tTVPRect(0, 0, 12, 12), &source, tTVPRect(0, 0, 4, 4), matrix,
                           bmCopy, 255, &updated, false, stNearest, false, 0));
    CHECK(ReadPixel(affine, 0, 0) == PackPixel(kBg));
    CHECK(ReadPixel(affine, 11, 11) == PackPixel(kBg));
    CHECK(ReadPixel(affine, 5, 5) == PackPixel(kGreen));
}

struct Bounds
{
    int minX = 1000000;
    int minY = 1000000;
    int maxX = -1;
    int maxY = -1;
    int count = 0;
    int width() const { return count ? maxX - minX + 1 : 0; }
    int height() const { return count ? maxY - minY + 1 : 0; }
};

Bounds MeasureChanged(tTVPNativeBaseBitmap& bmp, const uint8_t bg[4])
{
    Bounds b;
    const uint32_t key = PackPixel(bg);
    for (int y = 0; y < static_cast<int>(bmp.GetHeight()); ++y)
    {
        for (int x = 0; x < static_cast<int>(bmp.GetWidth()); ++x)
        {
            if (ReadPixel(bmp, x, y) != key)
            {
                b.minX = std::min(b.minX, x);
                b.minY = std::min(b.minY, y);
                b.maxX = std::max(b.maxX, x);
                b.maxY = std::max(b.maxY, y);
                ++b.count;
            }
        }
    }
    return b;
}

std::vector<uint32_t> RenderText(iTVPRenderManager* mgr,
                                 const char* face,
                                 const char* text,
                                 const char* prerendered,
                                 double scale)
{
    TVPSetRenderManager(mgr);
    TVPSettings.font_scale = scale;
    TVPClearFontCache();
    constexpr int W = 48, H = 48;
    const uint8_t bg[4] = {0, 0, 0, 255};
    tTVPBaseTexture bmp(W, H, 32);
    FillBitmap(bmp, bg);
    bmp.SetFont(MakeFont(face, -20));
    if (prerendered)
        bmp.MapPrerenderedFont(ttstr(prerendered));
    bmp.DrawTextSingle(tTVPRect(0, 0, W, H), 2, 4, ttstr(text), 0xffffffffu, bmAlphaOnAlpha, 255,
                       false, true);
    std::vector<uint32_t> pixels;
    pixels.reserve(static_cast<size_t>(W) * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            pixels.push_back(ReadPixel(bmp, x, y));
    return pixels;
}

std::vector<uint32_t> ShiftPixelsVertically(
    const std::vector<uint32_t>& pixels, int width, int height, int dy, uint32_t fill)
{
    std::vector<uint32_t> out(pixels.size(), fill);
    for (int y = 0; y < height; ++y)
    {
        const int sourceY = y - dy;
        if (sourceY < 0 || sourceY >= height)
            continue;
        for (int x = 0; x < width; ++x)
            out[static_cast<size_t>(y) * width + x] =
                pixels[static_cast<size_t>(sourceY) * width + x];
    }
    return out;
}

Bounds MeasurePixels(const std::vector<uint32_t>& pixels, int width)
{
    Bounds b;
    static constexpr uint8_t textBg[4] = {0, 0, 0, 255};
    const uint32_t bg = PackPixel(textBg);
    for (size_t i = 0; i < pixels.size(); ++i)
    {
        if (pixels[i] != bg)
        {
            const int x = static_cast<int>(i % width);
            const int y = static_cast<int>(i / width);
            b.minX = std::min(b.minX, x);
            b.minY = std::min(b.minY, y);
            b.maxX = std::max(b.maxX, x);
            b.maxY = std::max(b.maxY, y);
            ++b.count;
        }
    }
    return b;
}

void InitFonts(const std::string& dir)
{
    const std::vector<uint8_t> primary = DecodeBase64(kPrimaryFontBase64);
    const std::vector<uint8_t> fallback = DecodeBase64(kFallbackFontBase64);
    CHECK(!primary.empty() && !fallback.empty());
    WriteBytes(dir + "/DroidSansFallback.ttf", DecodeBase64(kFallbackUnicodeFontBase64));
    WriteBytes(dir + "/primary.ttf", primary);
    WriteBytes(dir + "/fallback.ttf", fallback);
    TVPSettings.default_font = dir + "/fallback.ttf";
    TVPProjectDir = ttstr("file://" + dir + "/");
    TVPProjectData = TVPProjectDir;
    TVPDataPath = TVPProjectDir + TJS_N("savedata/");
    TVPSetCurrentDirectory(TVPProjectDir);
    TVPInitFontNames();
    CHECK(!TVPGetDefaultFontName().IsEmpty());
    CHECK(TVPGetDefaultFontName() == ttstr(TJS_N("TVP User Fallback")));
    // Standalone native contract binaries have no asset manager. The imported
    // user font still exercises default selection independently of that slot.
    CHECK(TVPEnumFontsProc(TJS_N("primary.ttf")) > 0);
    CHECK(TVPFindFont(TJS_N("KrPrimary")) != nullptr);
}

void WriteFontFixtures(const std::string& dir)
{
    TftGlyph valid{};
    valid.Char = 'P';
    valid.Width = 4;
    valid.Height = 6;
    valid.OriginX = 0;
    valid.OriginY = -6;
    valid.IncX = 0;
    valid.IncY = 0;
    valid.Inc = 5;
    valid.Raw.assign(valid.Width * valid.Height, 64);
    WriteBytes(dir + "/valid.tft", MakeTft({valid}));

    TftGlyph huge{};
    huge.Char = 'X';
    huge.Width = 65535;
    huge.Height = 65535;
    huge.OriginX = 0;
    huge.OriginY = 0;
    huge.IncX = 0;
    huge.IncY = 0;
    huge.Inc = 0;
    WriteBytes(dir + "/huge.tft", MakeTft({huge}));

    TftGlyph exactBudget{};
    exactBudget.Char = 'X';
    exactBudget.Width = 2048;
    exactBudget.Height = 2048;
    exactBudget.OriginX = 0;
    exactBudget.OriginY = 0;
    exactBudget.IncX = 0;
    exactBudget.IncY = 0;
    exactBudget.Inc = 0;
    exactBudget.Raw.assign(static_cast<size_t>(exactBudget.Width) * exactBudget.Height, 64);
    WriteBytes(dir + "/exact_budget.tft", MakeTft({exactBudget}));

    TftGlyph belowBudget = exactBudget;
    belowBudget.Height = 2047;
    belowBudget.Raw.assign(static_cast<size_t>(belowBudget.Width) * belowBudget.Height, 64);
    WriteBytes(dir + "/below_budget.tft", MakeTft({belowBudget}));

    TftGlyph overBudget = exactBudget;
    overBudget.Height = 2049;
    overBudget.Raw.clear();
    WriteBytes(dir + "/over_budget.tft", MakeTft({overBudget}));
}

void PatchAscender(std::vector<uint8_t>& font, int16_t ascender)
{
    const uint16_t count = static_cast<uint16_t>((font[4] << 8) | font[5]);
    for (uint16_t i = 0; i < count; ++i)
    {
        const size_t rec = 12 + static_cast<size_t>(i) * 16;
        if (std::memcmp(font.data() + rec, "hhea", 4) != 0)
            continue;
        const uint32_t offset = (static_cast<uint32_t>(font[rec + 8]) << 24) |
                                (static_cast<uint32_t>(font[rec + 9]) << 16) |
                                (static_cast<uint32_t>(font[rec + 10]) << 8) |
                                static_cast<uint32_t>(font[rec + 11]);
        CHECK(offset + 6 <= font.size());
        font[offset + 4] = static_cast<uint8_t>((static_cast<uint16_t>(ascender) >> 8) & 0xff);
        font[offset + 5] = static_cast<uint8_t>(static_cast<uint16_t>(ascender) & 0xff);
        return;
    }
    CHECK(false);
}

void TestNoDefaultFontFallback()
{
    const std::string dir = "/data/local/tmp/render_font_contract_nodefault_" +
                            std::to_string(static_cast<long long>(::getpid()));
    TVPCreateFolders(ttstr(dir));
    TVPCreateFolders(ttstr(dir + "/fonts"));
    WriteBytes(dir + "/default.ttf", DecodeBase64(kFallbackUnicodeFontBase64));
    std::vector<uint8_t> primary = DecodeBase64(kPrimaryFontBase64);
    PatchAscender(primary, 600);
    WriteBytes(dir + "/fonts/primary.ttf", primary);

    TVPSettings.default_font.clear();
    TVPSettings.font_scale = 1.0;
    TVPProjectDir = ttstr("file://" + dir + "/");
    TVPProjectData = TVPProjectDir;
    TVPDataPath = TVPProjectDir + TJS_N("savedata/");
    TVPSetCurrentDirectory(TVPProjectDir);
    TVPInitTVPGL();
    TVPInitFontNames();
    CHECK(TVPGetSecondaryFontName().IsEmpty());
    CHECK(TVPGetDefaultFontName() == ttstr(TJS_N("KrFallback")));
    CHECK(TVPEnumFontsProc(TJS_N("fonts/primary.ttf")) > 0);
    CHECK(TVPFindFont(TJS_N("KrPrimary")) != nullptr);

    TVPSettings.renderer = "software";
    krkrwgpu3::TVPInitializeRenderBackend();
    iTVPRenderManager* mgr = TVPGetRenderManager(TJS_N("software"));
    CHECK(mgr != nullptr);

    const uint8_t blackPixel[4] = {0, 0, 0, 255};
    const uint32_t black = PackPixel(blackPixel);
    const std::vector<uint32_t> primaryA = RenderText(mgr, "KrPrimary", "A", nullptr, 1.0);
    const std::vector<uint32_t> primaryB = RenderText(mgr, "KrPrimary", "B", nullptr, 1.0);
    const std::vector<uint32_t> fallbackB = RenderText(mgr, "KrFallback", "B", nullptr, 1.0);
    CHECK(MeasurePixels(primaryA, 48).count > 0);
    CHECK(MeasurePixels(primaryB, 48).count > 0);
    CHECK(primaryB == primaryA);
    CHECK(primaryB != fallbackB);
    // Primary ascender 600 vs fallback 800 at 20px shifts the fallback glyph
    // baseline up by 4px so it shares the primary face's baseline.
    CHECK(ShiftPixelsVertically(primaryB, 48, 48, 4, black) == fallbackB);

    TVPSetRenderManager(mgr);
    tTVPBaseTexture bmp(48, 48, 32);
    FillBitmap(bmp, kBg);
    bmp.SetFont(MakeFont("KrPrimary", -20));
    const tjs_int widthA = bmp.GetTextWidth(ttstr(TJS_N("A")));
    const tjs_int widthB = bmp.GetTextWidth(ttstr(TJS_N("B")));
    CHECK(widthA == 12);
    CHECK(widthB == widthA);

    tTVPRect rectA, rectB;
    bmp.GetFontGlyphDrawRect(ttstr(TJS_N("A")), rectA);
    bmp.GetFontGlyphDrawRect(ttstr(TJS_N("B")), rectB);
    CHECK(rectB.left == rectA.left && rectB.right == rectA.right);
    CHECK(rectB.top == rectA.top && rectB.bottom == rectA.bottom);

    tTVPBaseTexture fallbackBmp(48, 48, 32);
    fallbackBmp.SetFont(MakeFont("KrFallback", -20));
    for (const char* space : {"\xE3\x80\x80", "\xC2\xA0"})
    {
        const ttstr text(space);
        const std::vector<uint32_t> primarySpace =
            RenderText(mgr, "KrPrimary", space, nullptr, 1.0);
        const std::vector<uint32_t> fallbackSpace =
            RenderText(mgr, "KrFallback", space, nullptr, 1.0);
        CHECK(MeasurePixels(primarySpace, 48).count > 0);
        CHECK(ShiftPixelsVertically(primarySpace, 48, 48, 4, black) == fallbackSpace);
        CHECK(bmp.GetTextWidth(text) == 6);

        tTVPRect rectSpace, fallbackRectSpace;
        bmp.GetFontGlyphDrawRect(text, rectSpace);
        fallbackBmp.GetFontGlyphDrawRect(text, fallbackRectSpace);
        CHECK(rectSpace.left == fallbackRectSpace.left &&
              rectSpace.right == fallbackRectSpace.right);
        CHECK(rectSpace.top == fallbackRectSpace.top - 4 &&
              rectSpace.bottom == fallbackRectSpace.bottom - 4);
        CHECK(rectSpace.bottom == rectA.bottom);
    }

    TVPSetRenderManager(nullptr);
    krkrwgpu3::TVPShutdownRenderBackend();
    TVPDeleteFile(dir + "/fonts/primary.ttf");
    TVPDeleteFolder(dir + "/fonts");
    TVPDeleteFile(dir + "/default.ttf");
    TVPDeleteFolder(dir);
}

struct GlyphSnapshot
{
    tjs_int OriginX;
    tjs_int OriginY;
    tjs_int CellIncX;
    tjs_int CellIncY;
    tjs_int Pitch;
    tjs_uint BlackBoxX;
    tjs_uint BlackBoxY;
    tjs_uint Gray;
    bool Antialiased;
    bool FullColored;
    std::vector<uint8_t> Pixels;
};

GlyphSnapshot RasterizeGlyph(FreeTypeFontRasterizer& rasterizer,
                             const tTVPFont& font,
                             tjs_wchar character,
                             bool antialiased,
                             bool hinting)
{
    rasterizer.ApplyFont(font);
    tTVPFontAndCharacterData request{};
    request.Font = font;
    request.Character = character;
    request.Antialiased = antialiased;
    request.Hinting = hinting;
    tTVPCharacterData* data = rasterizer.GetBitmap(request, 0, 0);
    CHECK(data != nullptr);
    CHECK(data->BlackBoxX > 0 && data->BlackBoxY > 0);
    CHECK(data->GetData() != nullptr);
    GlyphSnapshot snapshot{};
    snapshot.OriginX = data->OriginX;
    snapshot.OriginY = data->OriginY;
    snapshot.CellIncX = data->Metrics.CellIncX;
    snapshot.CellIncY = data->Metrics.CellIncY;
    snapshot.Pitch = data->Pitch;
    snapshot.BlackBoxX = data->BlackBoxX;
    snapshot.BlackBoxY = data->BlackBoxY;
    snapshot.Gray = data->Gray;
    snapshot.Antialiased = data->Antialiased;
    snapshot.FullColored = data->FullColored;
    // Only BlackBoxX bytes per row are initialized; Pitch padding is unspecified.
    snapshot.Pixels.resize(static_cast<size_t>(data->BlackBoxX) * data->BlackBoxY);
    for (tjs_uint y = 0; y < data->BlackBoxY; ++y)
    {
        std::memcpy(snapshot.Pixels.data() + static_cast<size_t>(y) * data->BlackBoxX,
                    data->GetData() + static_cast<size_t>(y) * data->Pitch, data->BlackBoxX);
    }
    CHECK(snapshot.Antialiased == antialiased);
    CHECK(!snapshot.FullColored);
    data->Release();
    return snapshot;
}

void CheckGlyphSnapshot(const GlyphSnapshot& actual, const GlyphSnapshot& expected)
{
    CHECK(actual.OriginX == expected.OriginX);
    CHECK(actual.OriginY == expected.OriginY);
    CHECK(actual.CellIncX == expected.CellIncX);
    CHECK(actual.CellIncY == expected.CellIncY);
    CHECK(actual.Pitch == expected.Pitch);
    CHECK(actual.BlackBoxX == expected.BlackBoxX);
    CHECK(actual.BlackBoxY == expected.BlackBoxY);
    CHECK(actual.Gray == expected.Gray);
    CHECK(actual.Antialiased == expected.Antialiased);
    CHECK(actual.FullColored == expected.FullColored);
    CHECK(actual.Pixels == expected.Pixels);
}

void TestFallbackRasterizerOptions()
{
    const std::string dir = "/data/local/tmp/render_font_contract_raster_" +
                            std::to_string(static_cast<long long>(::getpid()));
    TVPCreateFolders(ttstr(dir));
    TVPCreateFolders(ttstr(dir + "/fonts"));
    WriteBytes(dir + "/default.ttf", DecodeBase64(kHintedDefaultFontBase64));
    WriteBytes(dir + "/fonts/primary.ttf", DecodeBase64(kPrimaryFontBase64));
    WriteBytes(dir + "/fonts/bundled.ttf", DecodeBase64(kHintedBundledFontBase64));

    TVPSettings.default_font.clear();
    TVPSettings.font_scale = 1.0;
    TVPProjectDir = ttstr("file://" + dir + "/");
    TVPProjectData = TVPProjectDir;
    TVPDataPath = TVPProjectDir + TJS_N("savedata/");
    TVPSetCurrentDirectory(TVPProjectDir);
    TVPInitTVPGL();
    TVPInitFontNames();
    CHECK(TVPGetDefaultFontName() == ttstr(TJS_N("KrFallback")));
    CHECK(TVPEnumFontsProc(TJS_N("fonts/primary.ttf")) > 0);
    CHECK(TVPEnumFontsProc(TJS_N("fonts/bundled.ttf")) > 0);
    CHECK(TVPFindFont(TJS_N("KrPrimary")) != nullptr);
    CHECK(TVPFindFont(TJS_N("KrFallback")) != nullptr);
    CHECK(TVPFindFont(TJS_N("KrBundledX")) != nullptr);
    CHECK(TVPGetSecondaryFontName().IsEmpty());
    // Standalone builds have no bundled asset stream; route the secondary slot
    // to the synthetic face in this fork-isolated child process.
    const_cast<ttstr&>(TVPGetSecondaryFontName()) = ttstr(TJS_N("KrBundledX"));

    struct FallbackCase
    {
        const char* face;
        tjs_wchar character;
        const char* fallbackFace;
    };
    const FallbackCase cases[] = {
        {"KrPrimary", static_cast<tjs_wchar>('B'), "KrFallback"},
        {"KrPrimary", static_cast<tjs_wchar>(0x00a0), "KrBundledX"},
    };
    struct Mode
    {
        bool antialiased;
        bool hinting;
    };
    // Repeated true/false/true toggles expose stale options on both fallback faces.
    const Mode modes[] = {
        {true, true}, {false, false}, {true, true}, {true, false},
        {true, true}, {false, true}, {true, true},
    };
    for (const auto& entry : cases)
    {
        FreeTypeFontRasterizer fallbackRasterizer;
        FreeTypeFontRasterizer directRasterizer;
        const tTVPFont primaryFont = MakeFont(entry.face, -20);
        const tTVPFont fallbackFont = MakeFont(entry.fallbackFace, -20);
        std::vector<GlyphSnapshot> expectedModes;
        for (const auto& mode : modes)
        {
            const GlyphSnapshot actual =
                RasterizeGlyph(fallbackRasterizer, primaryFont, entry.character, mode.antialiased,
                               mode.hinting);
            const GlyphSnapshot expected =
                RasterizeGlyph(directRasterizer, fallbackFont, entry.character, mode.antialiased,
                               mode.hinting);
            CheckGlyphSnapshot(actual, expected);
            expectedModes.push_back(expected);
        }
        // The synthetic glyphs must expose both the hinting and AA option bits.
        CHECK(expectedModes[0].Pixels != expectedModes[3].Pixels);
        CHECK(expectedModes[0].Pixels != expectedModes[5].Pixels);

        tTVPFont styledPrimary = MakeFont(entry.face, -20);
        styledPrimary.Flags = TVP_TF_ITALIC | TVP_TF_BOLD | TVP_TF_UNDERLINE | TVP_TF_STRIKEOUT;
        tTVPFont styledFallback = MakeFont(entry.fallbackFace, -20);
        styledFallback.Flags = styledPrimary.Flags;
        for (const auto& mode : modes)
        {
            const GlyphSnapshot actual = RasterizeGlyph(fallbackRasterizer, styledPrimary,
                                                        entry.character, mode.antialiased,
                                                        mode.hinting);
            const GlyphSnapshot expected = RasterizeGlyph(directRasterizer, styledFallback,
                                                          entry.character, mode.antialiased,
                                                          mode.hinting);
            CheckGlyphSnapshot(actual, expected);
        }

        // Pollute the fallback face through bitmap lookup, then switch only the
        // primary face. Fallback measurements must still follow the primary.
        for (const auto& mode : modes)
        {
            RasterizeGlyph(fallbackRasterizer, primaryFont, entry.character, mode.antialiased,
                           mode.hinting);
            RasterizeGlyph(fallbackRasterizer, primaryFont, static_cast<tjs_wchar>('A'),
                           !mode.antialiased, !mode.hinting);

            fallbackRasterizer.ApplyFont(primaryFont);
            tjs_int actualW = 0, actualH = 0;
            fallbackRasterizer.GetTextExtent(entry.character, actualW, actualH);
            RasterizeGlyph(directRasterizer, fallbackFont, entry.character, !mode.antialiased,
                           !mode.hinting);
            tjs_int expectedW = 0, expectedH = 0;
            directRasterizer.GetTextExtent(entry.character, expectedW, expectedH);
            CHECK(actualW == expectedW);
            CHECK(actualH == expectedH);

            std::vector<tjs_wchar> text{entry.character};
            tTVPRect actualRect{};
            fallbackRasterizer.GetGlyphDrawRect(text, actualRect);

            directRasterizer.ApplyFont(fallbackFont);
            tTVPRect expectedRect{};
            directRasterizer.GetGlyphDrawRect(text, expectedRect);
            CHECK(actualRect.left == expectedRect.left);
            CHECK(actualRect.top == expectedRect.top);
            CHECK(actualRect.right == expectedRect.right);
            CHECK(actualRect.bottom == expectedRect.bottom);
        }
    }

    for (const char* name : {"fonts/primary.ttf", "fonts/bundled.ttf", "default.ttf"})
        TVPDeleteFile(dir + "/" + name);
    TVPDeleteFolder(dir + "/fonts");
    TVPDeleteFolder(dir);
}

void TestFontScenarios(iTVPRenderManager* mgr)
{
    TVPSetRenderManager(mgr);

    // Font fallback replacement: primary lacks 'B', default user fallback has 'B'.
    const std::vector<uint32_t> primaryA = RenderText(mgr, "KrPrimary", "A", nullptr, 1.0);
    const std::vector<uint32_t> primaryB = RenderText(mgr, "KrPrimary", "B", nullptr, 1.0);
    const std::vector<uint32_t> fallbackB =
        RenderText(mgr, "TVP User Fallback", "B", nullptr, 1.0);
    CHECK(MeasurePixels(primaryA, 48).count > 0);
    CHECK(MeasurePixels(primaryB, 48).count > 0);
    CHECK(MeasurePixels(fallbackB, 48).count > 0);
    CHECK(primaryB == fallbackB);

    // Missing in both faces still falls back to the face's first glyph safely.
    const std::vector<uint32_t> missing = RenderText(mgr, "KrPrimary", "Z", nullptr, 1.0);
    CHECK(MeasurePixels(missing, 48).count > 0);

    // Dynamic glyph scaling at 60 / 100 / 125 percent.
    Bounds dynamic[3];
    const double scales[3] = {0.6, 1.0, 1.25};
    for (int i = 0; i < 3; ++i)
    {
        TVPSettings.font_scale = scales[i];
        CHECK(TVPFontPixelHeight(0) == 0);
        CHECK(TVPFontPixelHeight(-20) ==
              (i == 0 ? 12 : (i == 1 ? 20 : 25)));
        dynamic[i] = MeasurePixels(RenderText(mgr, "KrPrimary", "A", nullptr, scales[i]), 48);
        CHECK(dynamic[i].count > 0);
    }
    CHECK(dynamic[0].height() < dynamic[1].height());
    CHECK(dynamic[1].height() < dynamic[2].height());
    CHECK(dynamic[0].width() <= dynamic[1].width());
    CHECK(dynamic[1].width() <= dynamic[2].width());

    // Prerendered glyph scaling at 60 / 100 / 125 percent.
    Bounds pre[3];
    const int expectedW[3] = {3, 4, 5};
    const int expectedH[3] = {4, 6, 8};
    for (int i = 0; i < 3; ++i)
    {
        const std::vector<uint32_t> pixels =
            RenderText(mgr, "KrPrimary", "P", "valid.tft", scales[i]);
        pre[i] = MeasurePixels(pixels, 48);
        CHECK(pre[i].count > 0);
        CHECK(pre[i].width() == expectedW[i]);
        CHECK(pre[i].height() == expectedH[i]);
    }

    // Missing prerendered glyph falls back to the dynamic rasterizer.
    const std::vector<uint32_t> preMissing = RenderText(mgr, "KrPrimary", "A", "valid.tft", 1.0);
    CHECK(MeasurePixels(preMissing, 48).count > 0);

    // Extreme prerendered dimensions must not allocate or read glyph data.
    for (double scale : {0.5, 1.0, 2.0})
    {
        TVPSettings.font_scale = scale;
        TVPClearFontCache();
        tTVPBaseTexture bmp(32, 32, 32);
        FillBitmap(bmp, kBg);
        bmp.SetFont(MakeFont("KrPrimary", -14));
        bmp.MapPrerenderedFont(TJS_N("huge.tft"));
        bmp.DrawTextSingle(tTVPRect(0, 0, 32, 32), 2, 2, ttstr(TJS_N("X")), 0xffffffffu,
                           bmAlphaOnAlpha, 255, false, true);
        CHECK(MeasureChanged(bmp, kBg).count == 0);
    }
    // Prerendered glyph byte budget boundaries (4 MiB per source/destination bitmap).
    // The fixture is exactly 2048 * 2048 = 4 MiB, so unscaled destination and
    // half-scale source budgets hit the inclusive cap exactly.
    for (double scale : {0.5, 1.0})
    {
        TVPSettings.font_scale = scale;
        TVPClearFontCache();
        tTVPBaseTexture bmp(32, 32, 32);
        FillBitmap(bmp, kBg);
        bmp.SetFont(MakeFont("KrPrimary", -14));
        bmp.MapPrerenderedFont(TJS_N("exact_budget.tft"));
        bmp.DrawTextSingle(tTVPRect(0, 0, 32, 32), 2, 2, ttstr(TJS_N("X")), 0xffffffffu,
                           bmAlphaOnAlpha, 255, false, true);
        CHECK(MeasureChanged(bmp, kBg).count > 0);
    }
    for (double scale : {0.5, 1.0})
    {
        TVPSettings.font_scale = scale;
        TVPClearFontCache();
        tTVPBaseTexture bmp(32, 32, 32);
        FillBitmap(bmp, kBg);
        bmp.SetFont(MakeFont("KrPrimary", -14));
        bmp.MapPrerenderedFont(TJS_N("below_budget.tft"));
        bmp.DrawTextSingle(tTVPRect(0, 0, 32, 32), 2, 2, ttstr(TJS_N("X")), 0xffffffffu,
                           bmAlphaOnAlpha, 255, false, true);
        CHECK(MeasureChanged(bmp, kBg).count > 0);
    }
    for (double scale : {0.5, 1.0, 2.0})
    {
        TVPSettings.font_scale = scale;
        TVPClearFontCache();
        tTVPBaseTexture bmp(32, 32, 32);
        FillBitmap(bmp, kBg);
        bmp.SetFont(MakeFont("KrPrimary", -14));
        bmp.MapPrerenderedFont(TJS_N("over_budget.tft"));
        bmp.DrawTextSingle(tTVPRect(0, 0, 32, 32), 2, 2, ttstr(TJS_N("X")), 0xffffffffu,
                           bmAlphaOnAlpha, 255, false, true);
        CHECK(MeasureChanged(bmp, kBg).count == 0);
    }
    {
        // Scaling the exact-budget source by 2x exceeds the destination budget.
        TVPSettings.font_scale = 2.0;
        TVPClearFontCache();
        tTVPBaseTexture bmp(32, 32, 32);
        FillBitmap(bmp, kBg);
        bmp.SetFont(MakeFont("KrPrimary", -14));
        bmp.MapPrerenderedFont(TJS_N("exact_budget.tft"));
        bmp.DrawTextSingle(tTVPRect(0, 0, 32, 32), 2, 2, ttstr(TJS_N("X")), 0xffffffffu,
                           bmAlphaOnAlpha, 255, false, true);
        CHECK(MeasureChanged(bmp, kBg).count == 0);
    }
    TVPSettings.font_scale = 1.0;
    TVPClearFontCache();
    std::printf("render_font_contract font scenarios passed\n");
}
} // namespace

int main(int argc, char** argv)
{
    const std::string backend = argc > 1 ? argv[1] : "software";
    CHECK(backend == "software" || (backend == "wgpu" && argc <= 2));
    const std::string dir =
        "/data/local/tmp/render_font_contract_" +
        std::to_string(static_cast<long long>(::getpid()));
    TVPCreateFolders(ttstr(dir));
    TVPSetCurrentDirectory(ttstr("file://" + dir + "/"));

    const pid_t child = ::fork();
    CHECK(child >= 0);
    if (child == 0)
    {
        int code = 0;
        try
        {
            TestNoDefaultFontFallback();
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "no-default-font fallback error: %s\n", e.what());
            code = 2;
        }
        catch (...)
        {
            code = 2;
        }
        ::_exit(code);
    }
    int status = 0;
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    const pid_t rasterChild = ::fork();
    CHECK(rasterChild >= 0);
    if (rasterChild == 0)
    {
        int code = 0;
        try
        {
            TestFallbackRasterizerOptions();
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "fallback rasterizer options error: %s\n", e.what());
            code = 2;
        }
        catch (...)
        {
            code = 2;
        }
        ::_exit(code);
    }
    int rasterStatus = 0;
    CHECK(::waitpid(rasterChild, &rasterStatus, 0) == rasterChild);
    CHECK(WIFEXITED(rasterStatus) && WEXITSTATUS(rasterStatus) == 0);

    TVPInitTVPGL();
    WriteFontFixtures(dir);
    InitFonts(dir);

    iTVPRenderManager* mgr = nullptr;
    if (backend == "wgpu")
    {
#if defined(KR_CONTRACT_WGPU)
        TVPSettings.renderer = "wgpu";
        CHECK(krkrwgpu3::wg::InitHeadlessForTest());
        krkrwgpu3::TVPInitializeRenderBackend();
        mgr = TVPGetRenderManager(TJS_N("wgpu"));
#else
        std::fprintf(stderr, "RenderFontContract: wgpu backend is not compiled in\n");
        return 2;
#endif
    }
    else
    {
        TVPSettings.renderer = "software";
        krkrwgpu3::TVPInitializeRenderBackend();
        mgr = TVPGetRenderManager(TJS_N("software"));
    }

    try
    {
        TestAffineRotation(mgr, backend.c_str());
        TestDrawGlyphTemporaryGetter(mgr);
        if (backend == "wgpu")
        {
            TestCopy9Patch(mgr);
            TestDirectTrianglesKeepPixelEdges(mgr);
        }
        TestFontScenarios(mgr);
    }
    catch (const TJS::eTJS& e)
    {
        std::fprintf(stderr, "RenderFontContract TJS error: %s\n",
                     e.GetMessage().AsStdString().c_str());
        return 2;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "RenderFontContract error: %s\n", e.what());
        return 2;
    }

    TVPSetRenderManager(nullptr);
    krkrwgpu3::TVPShutdownRenderBackend();
#if defined(KR_CONTRACT_WGPU)
    if (backend == "wgpu")
        krkrwgpu3::wg::Close();
#endif
    for (const char* name : {"primary.ttf", "fallback.ttf", "DroidSansFallback.ttf", "valid.tft", "huge.tft",
                             "exact_budget.tft", "below_budget.tft", "over_budget.tft"})
        TVPDeleteFile(dir + "/" + name);
    TVPDeleteFolder(dir);
    std::printf("RenderFontContract passed backend=%s\n", backend.c_str());
    return 0;
}
