// l2d_container.cpp
// .l2d zip 与 KTX1 的极简解析（Central Directory 定位 + zlib deflate），
// 按需读条目，避免引入 minizip 依赖；KTX1 仅解析头（上传交给渲染后端）。
#include "l2d_container.h"

#include <zlib.h>

#include <cstring>
#include <string>

namespace
{
uint16_t RdU16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t RdU32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

std::string Lower(std::string s)
{
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z')
            c = (char)(c + ('a' - 'A'));
    return s;
}

bool InflateRaw(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& dst, size_t expected)
{
    dst.resize(expected);
    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -15) != Z_OK) // raw deflate
        return false;
    zs.next_in = const_cast<uint8_t*>(src);
    zs.avail_in = (uInt)(srcSize > 0xFFFFFFFFu ? 0xFFFFFFFFu : srcSize);
    zs.next_out = dst.data();
    zs.avail_out = (uInt)(expected > 0xFFFFFFFFu ? 0xFFFFFFFFu : expected);
    int ret = inflate(&zs, Z_FINISH);
    inflateEnd(&zs);
    return ret == Z_STREAM_END;
}
} // namespace

namespace krkrsdl3
{
bool Live2DContainer::Load(const uint8_t* data, size_t size)
{
    entries.clear();
    if (!data || size < 22)
        return false;

    // 1) 定位 EOCD（最后 64KB 内）
    const size_t scanStart = size >= 22 + 0x10000 ? size - (22 + 0x10000) : 0;
    const uint8_t* eocd = nullptr;
    for (size_t i = size - 22 + 1; i-- > scanStart;)
    {
        if (RdU32(data + i) == 0x06054b50u)
        {
            eocd = data + i;
            break;
        }
    }
    if (!eocd)
        return false;

    const uint32_t cdCount = RdU16(eocd + 10);
    const uint32_t cdSize = RdU32(eocd + 12);
    const uint32_t cdOffset = RdU32(eocd + 16);
    if (cdOffset + cdSize > size)
        return false;

    // 2) 遍历 Central Directory
    size_t pos = cdOffset;
    for (uint32_t i = 0; i < cdCount; ++i)
    {
        if (pos + 46 > size)
            return false;
        if (RdU32(data + pos) != 0x02014b50u)
            return false; // 中心目录损坏
        const uint16_t method = RdU16(data + pos + 10);
        const uint32_t compSize = RdU32(data + pos + 20);
        const uint32_t uncompSize = RdU32(data + pos + 24);
        const uint16_t nameLen = RdU16(data + pos + 28);
        const uint16_t extraLen = RdU16(data + pos + 30);
        const uint16_t commentLen = RdU16(data + pos + 32);
        const uint32_t localOffset = RdU32(data + pos + 42);
        const uint8_t* name = data + pos + 46;

        // 3) 本地文件头 → 数据区起点
        if (localOffset + 30 > size)
            return false;
        const uint32_t localDataOfs = localOffset + 30 + RdU16(data + localOffset + 26) +
                                      RdU16(data + localOffset + 28);
        if (localDataOfs + compSize > size)
            return false;
        const uint8_t* src = data + localDataOfs;

        std::string key = Lower(std::string((const char*)name, nameLen));
        std::vector<uint8_t>& out = entries[key];
        if (method == 0)
        {
            out.assign(src, src + compSize);
        }
        else if (method == 8)
        {
            if (!InflateRaw(src, compSize, out, uncompSize))
                out.clear();
        }
        else
        {
            out.clear();
        }
        pos += 46 + nameLen + extraLen + commentLen;
    }
    return !entries.empty();
}

const std::vector<uint8_t>* Live2DContainer::Entry(const std::string& lowerName) const
{
    auto it = entries.find(lowerName);
    return it == entries.end() ? nullptr : &it->second;
}

bool Live2DContainer::ParseKTX1(const uint8_t* data, size_t size, KTXInfo& info)
{
    static const uint8_t kktxMagic[12] = {0xab, 0x4b, 0x54, 0x58, 0x20, 0x31,
                                          0x31, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a};
    if (!data || size < 64 || std::memcmp(data, kktxMagic, 12) != 0)
        return false;
    info.glType = RdU32(data + 16);
    info.glFormat = RdU32(data + 24);
    info.internalFormat = RdU32(data + 28);
    info.pixelWidth = RdU32(data + 36);
    info.pixelHeight = RdU32(data + 40);
    const uint32_t depth = RdU32(data + 44);
    const uint32_t arrayElems = RdU32(data + 48);
    const uint32_t faces = RdU32(data + 52);
    info.mipLevels = RdU32(data + 56);
    const uint32_t kvDataBytes = RdU32(data + 60);
    if (depth != 0 || arrayElems != 0 || faces != 1 || info.mipLevels == 0)
        return false;
    info.texBodyOffset = 64 + kvDataBytes;
    if (info.texBodyOffset > size)
        return false;
    info.texBodySize = size - info.texBodyOffset;
    return true;
}
} // namespace krkrsdl3