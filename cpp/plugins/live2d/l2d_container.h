// l2d_container.h
// Live2D .l2d 容器（zip：moc3 + model3.json + motion3.json + KTX 贴图）解析与 KTX1 头解析。
// 不依赖 Cubism Core，可独立编译与验证；Core 接入后再把 moc3/model3.json 喂给 Core。
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace krkrwgpu3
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
        uint32_t internalFormat = 0; // 如 0x8e8c = GL_COMPRESSED_RGBA_BPTC_UNORM_EXT（BC7）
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

    // ---- model3.json（Cubism 4 模型描述）----
    struct ModelSetting
    {
        std::string mocFile;              // FileReferences.Moc
        std::vector<std::string> textures; // FileReferences.Textures（原始引用，*.png）
        std::vector<std::string> userData; // FileReferences.UserData
        std::vector<std::string> displayInfo; // FileReferences.DisplayInfo
        // 动作：分组名（可能为空串）→ 文件列表
        std::vector<std::pair<std::string, std::vector<std::string>>> motions;
    };
    // ---- cdi3.json（编辑器给参数/部件起的显示名）----
    // 游戏脚本（AffineSourceLive2D.tjs）以 cdi3 的 Name 作为参数/部件的键：
    // 场景里的 `$勃起`/`$舌1` 就是 cdi3 的 Name。缺 cdi3 或未取名的条目要回落到 Id。
    struct DisplayNames
    {
        std::vector<std::pair<std::string, std::string>> parameters; // Id → Name
        std::vector<std::pair<std::string, std::string>> parts;      // Id → Name
        const std::string* FindParameter(const std::string& id) const;
        const std::string* FindPart(const std::string& id) const;
    };
    static bool ParseCdi3Json(const char* json, size_t size, DisplayNames& out);

    // ---- userdata3.json（编辑器附加语义）----
    // 形如 {"UserData":[{"Target":"ArtMesh","Id":"ArtMesh417","Value":"mosaic"}...]}。
    // 本作把"马赛克遮罩区"的网格标成 Value="mosaic"：这些网格在 atlas 里只是
    // 纯色占位（ArtMesh417 是纯绿），真正的效果要由马赛克着色器按该区域做像素化。
    // 直接当普通美术画出来就会看到绿色色块，因此必须识别出来单独处理。
    struct UserDataEntry
    {
        std::string target; // 如 "ArtMesh"
        std::string id;     // 网格 Id（= drawable id）
        std::string value;  // 如 "mosaic"
    };
    static bool ParseUserData3Json(const char* json, size_t size,
                                   std::vector<UserDataEntry>& out);

    struct MotionCurve
    {
        std::string id;
        std::vector<float> segments;
    };
    struct MotionData
    {
        float duration = 0.0f;
        bool loop = false;
        std::vector<MotionCurve> curves;
    };
    // 解析 model3.json；成功后 iOS 的 texture 引用 png→ktx 映射由调用方用 MapTextureRef 处理。
    static bool ParseModel3Json(const char* json, size_t size, ModelSetting& out);
    static bool ParseMotion3Json(const char* json, size_t size, MotionData& out);
    // 将 model3.json 的纹理引用（如 "xxx.4096/texture_00.png"）映射为 zip 内实际条目名（.ktx）
    static std::string MapTextureRef(const std::string& ref, size_t pngExtPos);
    // 便捷：容器内查找模型/纹理/运动文件
    const std::vector<uint8_t>* FindMoc3() const;
};
} // namespace krkrwgpu3
