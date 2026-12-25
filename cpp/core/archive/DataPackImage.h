#pragma once

// Legacy KiriKiri save files may start with a JPEG/PNG/BMP thumbnail followed
// by a serialized data pack.  These helpers locate the image end and an
// embedded pack after it without decoding the image.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tvp_datapack_image {

inline std::size_t JpegEnd(const std::uint8_t* data, std::size_t size)
{
    if (size < 4 || data[0] != 0xFF || data[1] != 0xD8)
        return 0;
    std::size_t pos = 2;
    while (pos < size)
    {
        if (data[pos] != 0xFF)
        {
            ++pos;
            continue;
        }
        while (pos < size && data[pos] == 0xFF)
            ++pos;
        if (pos >= size)
            return 0;
        const std::uint8_t marker = data[pos++];
        if (marker == 0x00 || marker == 0x01 ||
            (marker >= 0xD0 && marker <= 0xD8))
            continue;
        if (marker == 0xD9)
            return pos;
        if (pos + 2 > size)
            return 0;
        const std::size_t length =
            (static_cast<std::size_t>(data[pos]) << 8) | data[pos + 1];
        if (length < 2 || pos + length > size)
            return 0;
        pos += length;
        if (marker != 0xDA)
            continue;
        while (pos < size)
        {
            if (data[pos] == 0xFF)
            {
                if (pos + 1 >= size)
                    return 0;
                const std::uint8_t next = data[pos + 1];
                if (next == 0x00 || (next >= 0xD0 && next <= 0xD7))
                {
                    pos += 2;
                    continue;
                }
                if (next == 0xFF)
                {
                    ++pos;
                    continue;
                }
                break;
            }
            ++pos;
        }
    }
    return 0;
}

inline std::size_t PngEnd(const std::uint8_t* data, std::size_t size)
{
    static const std::uint8_t signature[8] = {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (size < 8 || std::memcmp(data, signature, 8) != 0)
        return 0;
    std::size_t pos = 8;
    while (pos + 12 <= size)
    {
        const std::size_t length =
            (static_cast<std::size_t>(data[pos]) << 24) |
            (static_cast<std::size_t>(data[pos + 1]) << 16) |
            (static_cast<std::size_t>(data[pos + 2]) << 8) |
            data[pos + 3];
        if (length > size - pos - 12)
            return 0;
        const bool iend = data[pos + 4] == 'I' && data[pos + 5] == 'E' &&
                          data[pos + 6] == 'N' && data[pos + 7] == 'D';
        pos += 12 + length;
        if (iend)
            return pos;
    }
    return 0;
}

inline std::size_t BmpEnd(const std::uint8_t* data, std::size_t size)
{
    if (size < 14 || data[0] != 'B' || data[1] != 'M')
        return 0;
    const std::size_t imageSize =
        static_cast<std::size_t>(data[2]) |
        (static_cast<std::size_t>(data[3]) << 8) |
        (static_cast<std::size_t>(data[4]) << 16) |
        (static_cast<std::size_t>(data[5]) << 24);
    return imageSize >= 14 && imageSize <= size ? imageSize : 0;
}

inline std::size_t LeadingImageEnd(const std::uint8_t* data, std::size_t size)
{
    if (!data || size == 0)
        return 0;
    std::size_t end = JpegEnd(data, size);
    if (end)
        return end;
    end = PngEnd(data, size);
    if (end)
        return end;
    return BmpEnd(data, size);
}

inline bool LooksLikeLegacyKsdText(const std::uint8_t* data, std::size_t size)
{
    return data && size >= 5 && data[0] == 0xFE && data[1] == 0xFE &&
           data[2] <= 2 && data[3] == 0xFF && data[4] == 0xFE;
}

inline bool LooksLikeDataPack(const std::uint8_t* data, std::size_t size)
{
    if (!data)
        return false;
    if (LooksLikeLegacyKsdText(data, size))
        return true;
    if (size < 8)
        return false;
    if (std::memcmp(data, "KBAD100\0", 8) == 0)
        return true;
    if (std::memcmp(data, "TJS/", 4) == 0 &&
        (data[4] == 'n' || data[4] == '4') && data[5] == 's' &&
        data[6] == '0' && data[7] == 0)
        return true;
    return false;
}

inline std::size_t EmbeddedPackOffset(const std::uint8_t* data, std::size_t size)
{
    const std::size_t end = LeadingImageEnd(data, size);
    if (end == 0 || end >= size)
        return 0;
    return LooksLikeDataPack(data + end, size - end) ? end : 0;
}

} // namespace tvp_datapack_image
