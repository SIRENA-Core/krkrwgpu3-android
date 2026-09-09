// l2d_container.h
// Live2D .l2d 容器（zip：moc3 + model3.json + motion3.json + KTX 贴图）解析与 KTX1 头解析。
// 不依赖 Cubism Core，可独立编译与验证；Core 接入后再把 moc3/model3.json 喂给 Core。
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace krkrsdl3
{
struct Live2DContainer
{
    // 内部条目：小写化名字 → 解压后数据（用于在 Core 接入前验证/定位资源）
    std::map<std::string, std::vector<uint8_t>> entries;

    // 解析 .l2d（zip 文件体）。成功返回 true。
    bool Load(const uint8_t* data, size_t size);

    const std::vector<uint8_t>* Entry(const std::string& lowerName) const;

    // ---- KTX1 ----
    struct KTXInfo
    {
        uint32_t internalFormat = 0; // 如 0x8e8c = GL_COMPRESSED_RGB8_ETC2
        uint32_t glFormat = 0;       // 0 = 压缩
        uint32_t glType = 0;         // 0 = 压缩
        uint32_t pixelWidth = 0;
        uint32_t pixelHeight = 0;
        uint32_t mipLevels = 0;
        size_t texBodyOffset = 0; // 纹理体（各 mip 4 字节对齐）
        size_t texBodySize = 0;
    };
    // data 指向整个 .ktx 文件。成功返回 true。
    static bool ParseKTX1(const uint8_t* data, size_t size, KTXInfo& info);
};
} // namespace krkrsdl3