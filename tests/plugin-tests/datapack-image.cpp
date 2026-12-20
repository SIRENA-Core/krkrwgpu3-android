#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <vector>

#include "DataPackImage.h"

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
