#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <zlib.h>

#include "DataPackImage.h"
#include "tjsPackOne.h"

namespace {
using Bytes = std::vector<std::uint8_t>;

Bytes SampleJpeg()
{
    // SOI, APP0 (length includes the two length bytes), SOS, entropy with
    // stuffing/restart markers, then EOI.
    return {
        0xFF, 0xD8,
        0xFF, 0xE0, 0x00, 0x06, 0x4A, 0x46, 0x49, 0x46,
        0xFF, 0xDA, 0x00, 0x06, 0x01, 0x01, 0x3F, 0x00,
        0x12, 0xFF, 0x00, 0x34, 0xFF, 0xD1, 0x56,
        0xFF, 0xD9,
    };
}

Bytes SamplePng()
{
    return {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 'I', 'H', 'D', 'R',
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89,
        0x00, 0x00, 0x00, 0x00, 'I', 'E', 'N', 'D',
        0xAE, 0x42, 0x60, 0x82,
    };
}

Bytes SampleBmp()
{
    Bytes bmp(14 + 8, 0);
    bmp[0] = 'B';
    bmp[1] = 'M';
    const std::uint32_t size = static_cast<std::uint32_t>(bmp.size());
    bmp[2] = static_cast<std::uint8_t>(size);
    bmp[3] = static_cast<std::uint8_t>(size >> 8);
    bmp[4] = static_cast<std::uint8_t>(size >> 16);
    bmp[5] = static_cast<std::uint8_t>(size >> 24);
    return bmp;
}

Bytes PackHeader(const char* magic)
{
    Bytes bytes(magic, magic + std::strlen(magic));
    bytes.resize(16, 0);
    return bytes;
}

void Append(Bytes& out, const Bytes& tail)
{
    out.insert(out.end(), tail.begin(), tail.end());
}

void AppendU16(Bytes& out, std::uint16_t value)
{
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void AppendU32(Bytes& out, std::uint32_t value)
{
    for(int i = 0; i < 4; ++i)
        out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}

struct PackOneGuard
{
    std::uint8_t b0, b1, b2;

    explicit PackOneGuard(std::uint32_t marker)
    {
        b0 = static_cast<std::uint8_t>(((marker >> 24) ^ marker) & 0xFF);
        b1 = static_cast<std::uint8_t>((marker >> 8) & 0xFF);
        b2 = static_cast<std::uint8_t>((marker >> 16) & 0xFF);
    }

    std::uint8_t Next()
    {
        std::uint8_t t = static_cast<std::uint8_t>(((unsigned)b0 << 1) ^ b0);
        std::uint8_t nb =
            static_cast<std::uint8_t>(((((t >> 2) ^ b2) >> 3) ^ b2) ^ t);
        std::uint8_t result = nb;
        b0 = b1;
        b1 = b2;
        b2 = nb;
        return result;
    }

    std::uint32_t Trailer() const
    {
        std::uint8_t c = static_cast<std::uint8_t>((b0 << 1) ^ b0);
        std::uint8_t d = static_cast<std::uint8_t>((b1 << 1) ^ b1);
        std::uint8_t e = static_cast<std::uint8_t>((b2 << 1) ^ b2);
        std::uint8_t ah = static_cast<std::uint8_t>((c >> 2) ^ b2);
        ah = static_cast<std::uint8_t>((ah >> 3) ^ b2);
        ah ^= c;
        std::uint8_t dl = static_cast<std::uint8_t>(d >> 2);
        dl ^= ah;
        dl = static_cast<std::uint8_t>((dl >> 3) ^ ah);
        dl ^= d;
        std::uint8_t bl = static_cast<std::uint8_t>(e >> 2);
        bl ^= dl;
        bl = static_cast<std::uint8_t>((bl >> 3) ^ dl);
        bl ^= e;
        return (static_cast<std::uint32_t>(ah) << 16) |
               (static_cast<std::uint32_t>(dl) << 8) | bl;
    }
};

constexpr std::uint32_t PackOneMarker = 0x00534A54u;

Bytes BuildOctetValueStream(std::size_t count, std::uint8_t fill)
{
    Bytes pack;
    PackOneGuard guard(PackOneMarker);
    pack.push_back(0x03);
    pack.push_back(guard.Next());
    AppendU32(pack, static_cast<std::uint32_t>(count));
    pack.insert(pack.end(), count, fill);
    AppendU32(pack, guard.Trailer());
    return pack;
}

Bytes LiteralOnlyLz4Block(const Bytes& source, std::size_t begin,
                          std::size_t end)
{
    Bytes block;
    const std::size_t count = end - begin;
    if(count < 15)
    {
        block.push_back(static_cast<std::uint8_t>(count << 4));
    }
    else
    {
        block.push_back(0xF0);
        std::size_t rest = count - 15;
        while(rest >= 255)
        {
            block.push_back(255);
            rest -= 255;
        }
        block.push_back(static_cast<std::uint8_t>(rest));
    }
    block.insert(block.end(), source.begin() + begin, source.begin() + end);
    return block;
}

void AppendLz4Block(Bytes& frame, const Bytes& block)
{
    AppendU16(frame, static_cast<std::uint16_t>(block.size()));
    Append(frame, block);
}

void AppendU64(Bytes& out, std::uint64_t value)
{
    for(int i = 0; i < 8; ++i)
        out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}

Bytes LegacyKsdCompressedPayload(const std::string& utf8Text)
{
    std::vector<std::uint8_t> utf16;
    for(unsigned char ch : utf8Text)
    {
        utf16.push_back(ch);
        utf16.push_back(0);
    }
    uLongf compressedSize = compressBound(static_cast<uLong>(utf16.size()));
    Bytes compressed(compressedSize);
    REQUIRE(compress2(compressed.data(), &compressedSize, utf16.data(),
                      static_cast<uLong>(utf16.size()), Z_BEST_COMPRESSION) ==
            Z_OK);
    compressed.resize(compressedSize);

    Bytes payload = {0xFE, 0xFE, 0x02, 0xFF, 0xFE};
    AppendU64(payload, compressed.size());
    AppendU64(payload, utf16.size());
    Append(payload, compressed);
    return payload;
}
} // namespace

TEST_CASE("DataPackImage detects JPEG PNG and BMP boundaries", "[datapack]")
{
    const Bytes jpeg = SampleJpeg();
    REQUIRE(tvp_datapack_image::JpegEnd(jpeg.data(), jpeg.size()) ==
            jpeg.size());
    REQUIRE(tvp_datapack_image::LeadingImageEnd(jpeg.data(), jpeg.size()) ==
            jpeg.size());
    REQUIRE(tvp_datapack_image::JpegEnd(jpeg.data(), jpeg.size() - 1) == 0);

    const Bytes png = SamplePng();
    REQUIRE(tvp_datapack_image::PngEnd(png.data(), png.size()) == png.size());
    REQUIRE(tvp_datapack_image::LeadingImageEnd(png.data(), png.size()) ==
            png.size());

    const Bytes bmp = SampleBmp();
    REQUIRE(tvp_datapack_image::BmpEnd(bmp.data(), bmp.size()) == bmp.size());
    REQUIRE(tvp_datapack_image::LeadingImageEnd(bmp.data(), bmp.size()) ==
            bmp.size());
}

TEST_CASE("DataPackImage locates packs after leading thumbnails", "[datapack]")
{
    for(const Bytes& image : {SampleJpeg(), SamplePng(), SampleBmp()})
    {
        Bytes kbad = image;
        Append(kbad, PackHeader("KBAD100"));
        REQUIRE(tvp_datapack_image::EmbeddedPackOffset(kbad.data(),
                                                       kbad.size()) ==
                image.size());

        Bytes ns0 = image;
        Append(ns0, PackHeader("TJS/ns0"));
        REQUIRE(tvp_datapack_image::EmbeddedPackOffset(ns0.data(),
                                                       ns0.size()) ==
                image.size());

        Bytes only = image;
        REQUIRE(tvp_datapack_image::EmbeddedPackOffset(only.data(),
                                                       only.size()) == 0);

        Bytes junk = image;
        Append(junk, PackHeader("notapack"));
        REQUIRE(tvp_datapack_image::EmbeddedPackOffset(junk.data(),
                                                       junk.size()) == 0);
    }

    const Bytes jpeg = SampleJpeg();
    REQUIRE(tvp_datapack_image::LeadingImageEnd(jpeg.data(), jpeg.size()) ==
            jpeg.size());
}

TEST_CASE("PackinOne v1 LZ4 blocks can reference earlier blocks", "[datapack]")
{
    const Bytes pack = BuildOctetValueStream(4200, 'A');
    REQUIRE(pack.size() == 4210);
    REQUIRE(std::all_of(pack.begin() + 4096, pack.begin() + 4206,
                        [](std::uint8_t b) { return b == 'A'; }));

    Bytes frame;
    AppendLz4Block(frame, LiteralOnlyLz4Block(pack, 0, 4096));

    // Match the remaining octet bytes from offset 1 (crossing into the
    // previous block's history), then finish with the pack trailer.
    const std::size_t matchLength = 4206 - 4096;
    const std::size_t encodedMatch = matchLength - 4;
    REQUIRE(encodedMatch >= 15);
    Bytes tail;
    tail.push_back(0x0F);
    tail.push_back(0x01);
    tail.push_back(0x00);
    tail.push_back(static_cast<std::uint8_t>(encodedMatch - 15));
    tail.push_back(0x40);
    tail.insert(tail.end(), pack.end() - 4, pack.end());
    AppendLz4Block(frame, tail);

    Bytes v1 = {'T', 'J', 'S', '/', '4', 's', '0', 0};
    AppendU32(v1, PackOneMarker);
    AppendU16(v1, 0);
    AppendU16(v1, 0);
    Append(v1, frame);

    tTJSVariant root = TJS::packone::ParsePack(v1.data(), v1.size());
    REQUIRE(root.Type() == tvtOctet);
    const tTJSVariantOctet* octet = root.AsOctetNoAddRef();
    REQUIRE(octet != nullptr);
    REQUIRE(octet->GetLength() == 4200);
    const tjs_uint8* data = octet->GetData();
    REQUIRE(std::all_of(data, data + 4200,
                        [](tjs_uint8 b) { return b == 'A'; }));
}


TEST_CASE("DataPackImage recognizes legacy KSD text payloads after thumbnails",
          "[datapack]")
{
    const std::string text = "(const) %[\n \"answer\" => 42\n]\n";
    const Bytes ksd = LegacyKsdCompressedPayload(text);
    REQUIRE(TJS::packone::LooksLikeLegacyText(ksd.data(), ksd.size()));
    REQUIRE(tvp_datapack_image::LooksLikeLegacyKsdText(ksd.data(), ksd.size()));
    REQUIRE(tvp_datapack_image::LooksLikeDataPack(ksd.data(), ksd.size()));

    std::string decoded;
    REQUIRE(TJS::packone::DecodeLegacyText(ksd.data(), ksd.size(), decoded));
    REQUIRE(decoded == text);

    for(const Bytes& image : {SampleJpeg(), SamplePng(), SampleBmp()})
    {
        Bytes compound = image;
        Append(compound, ksd);
        REQUIRE(tvp_datapack_image::EmbeddedPackOffset(compound.data(),
                                                       compound.size()) ==
                image.size());
    }

    std::string out;
    Bytes truncated = ksd;
    truncated.resize(20);
    REQUIRE_FALSE(TJS::packone::DecodeLegacyText(truncated.data(), truncated.size(),
                                                 out));
    REQUIRE(out.empty());
}

TEST_CASE("Legacy KSD text mode 1 swaps payload bits", "[datapack]")
{
    const std::string text = "(const) %[\"k\" => 1]";
    Bytes payload = {0xFE, 0xFE, 0x01, 0xFF, 0xFE};
    for(unsigned char ch : text)
    {
        std::uint16_t unit = ch;
        unit = static_cast<std::uint16_t>(((unit & 0xAAAA) >> 1) |
                                          ((unit & 0x5555) << 1));
        AppendU16(payload, unit);
    }
    std::string decoded;
    REQUIRE(TJS::packone::DecodeLegacyText(payload.data(), payload.size(),
                                           decoded));
    REQUIRE(decoded == text);
}
