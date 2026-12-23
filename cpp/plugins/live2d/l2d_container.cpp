// l2d_container.cpp
// .l2d zip 与 KTX1 的极简解析（Central Directory 定位 + zlib deflate），
// 按需读条目，避免引入 minizip 依赖；KTX1 仅解析头（上传交给渲染后端）。
#include "l2d_container.h"

#include <zlib.h>

#include <cstdlib>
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

namespace krkrwgpu3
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

// ---------------------------------------------------------------------------
// 极简 JSON 解析（只读，供 model3.json / 后续 motion3.json 结构提取）
// ---------------------------------------------------------------------------
namespace
{
struct JsonVal;
using JsonObj = std::vector<std::pair<std::string, JsonVal>>;

struct JsonVal
{
    enum Type
    {
        Null,
        String,
        Number,
        Bool,
        Object,
        Array
    } type = Null;
    std::string str;
    JsonObj obj;
    std::vector<JsonVal> arr;

    const JsonVal* Find(const std::string& key) const
    {
        if (type != Object)
            return nullptr;
        for (const auto& kv : obj)
            if (kv.first == key)
                return &kv.second;
        return nullptr;
    }
    const JsonVal* At(size_t index) const
    {
        return (type == Array && index < arr.size()) ? &arr[index] : nullptr;
    }
};

const JsonVal* SkipWs(const char*& p, const char* end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        ++p;
    return nullptr;
}

bool ParseStringValue(const char*& p, const char* end, std::string& out)
{
    if (p >= end || *p != '"')
        return false;
    ++p;
    out.clear();
    while (p < end)
    {
        char c = *p++;
        if (c == '"')
            return true;
        if (c == '\\' && p < end)
        {
            char e = *p++;
            switch (e)
            {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'u':
                {
                    // 仅透传 \uXXXX 原样（本项目 json 路径为 ASCII，出现处不做解码）
                    out += "\\u";
                    for (int i = 0; i < 4 && p < end; ++i)
                        out += *p++;
                    break;
                }
                default: out += e; break;
            }
        }
        else
        {
            out += c;
        }
    }
    return false;
}

bool ParseValue(const char*& p, const char* end, JsonVal& out);

bool ParseObject(const char*& p, const char* end, JsonObj& obj)
{
    if (p >= end || *p != '{')
        return false;
    ++p;
    for (;;)
    {
        SkipWs(p, end);
        if (p < end && *p == '}')
        {
            ++p;
            return true;
        }
        std::string key;
        if (!ParseStringValue(p, end, key))
            return false;
        SkipWs(p, end);
        if (p >= end || *p != ':')
            return false;
        ++p;
        JsonVal v;
        if (!ParseValue(p, end, v))
            return false;
        obj.emplace_back(std::move(key), std::move(v));
        SkipWs(p, end);
        if (p < end && *p == ',')
        {
            ++p;
            continue;
        }
        if (p < end && *p == '}')
        {
            ++p;
            return true;
        }
        return false;
    }
}

bool ParseArray(const char*& p, const char* end, JsonVal& out)
{
    if (p >= end || *p != '[')
        return false;
    ++p;
    for (;;)
    {
        SkipWs(p, end);
        if (p < end && *p == ']')
        {
            ++p;
            out.type = JsonVal::Array;
            return true;
        }
        JsonVal v;
        if (!ParseValue(p, end, v))
            return false;
        out.arr.push_back(std::move(v));
        SkipWs(p, end);
        if (p < end && *p == ',')
        {
            ++p;
            continue;
        }
        if (p < end && *p == ']')
        {
            ++p;
            out.type = JsonVal::Array;
            return true;
        }
        return false;
    }
}

bool ParseValue(const char*& p, const char* end, JsonVal& out)
{
    SkipWs(p, end);
    if (p >= end)
        return false;
    switch (*p)
    {
        case '{':
        {
            out.type = JsonVal::Object;
            return ParseObject(p, end, out.obj);
        }
        case '[':
            return ParseArray(p, end, out);
        case '"':
        {
            out.type = JsonVal::String;
            return ParseStringValue(p, end, out.str);
        }
        case 't':
            out.type = JsonVal::Bool;
            out.str = "true";
            p += 4;
            return true;
        case 'f':
            out.type = JsonVal::Bool;
            out.str = "false";
            p += 5;
            return true;
        case 'n':
            out.type = JsonVal::Null;
            p += 4;
            return true;
        default:
        {
            out.type = JsonVal::Number;
            const char* s = p;
            while (p < end && (*p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E' ||
                               (*p >= '0' && *p <= '9')))
                ++p;
            out.str.assign(s, p);
            return !out.str.empty();
        }
    }
}

bool ParseTopLevel(const char* json, size_t size, JsonVal& root)
{
    const char* p = json;
    const char* end = json + size;
    if (!ParseValue(p, end, root))
        return false;
    SkipWs(p, end);
    return p == end || std::string(p, end).find_first_not_of(" \t\r\n") == std::string::npos;
}
} // namespace

const std::vector<uint8_t>* Live2DContainer::Entry(const std::string& lowerName) const
{
    auto it = entries.find(lowerName);
    return it == entries.end() ? nullptr : &it->second;
}

const std::vector<uint8_t>* Live2DContainer::FindMoc3() const
{
    for (const auto& kv : entries)
    {
        const std::string& n = kv.first;
        if (n.size() >= 5 && n.compare(n.size() - 5, 5, ".moc3") == 0)
            return &kv.second;
    }
    return nullptr;
}

std::string Live2DContainer::MapTextureRef(const std::string& ref, size_t pngExtPos)
{
    // "xxx.4096/texture_00.png" → "xxx.4096/texture_00.ktx"（zip 内实际条目）
    if (pngExtPos == std::string::npos || pngExtPos + 4 > ref.size() ||
        ref.compare(pngExtPos, 4, ".png") != 0)
        return ref;
    return ref.substr(0, pngExtPos) + ".ktx";
}

bool Live2DContainer::ParseModel3Json(const char* json, size_t size, ModelSetting& out)
{
    if (!json || size == 0)
        return false;
    JsonVal root;
    if (!ParseTopLevel(json, size, root) || root.type != JsonVal::Object)
        return false;
    const JsonVal* fr = root.Find("FileReferences");
    if (!fr || fr->type != JsonVal::Object)
        return false;
    const JsonVal* moc = fr->Find("Moc");
    if (moc && moc->type == JsonVal::String)
        out.mocFile = moc->str;
    const JsonVal* tex = fr->Find("Textures");
    if (tex && tex->type == JsonVal::Array)
    {
        for (size_t i = 0; i < tex->arr.size(); ++i)
            if (tex->arr[i].type == JsonVal::String)
                out.textures.push_back(tex->arr[i].str);
    }
    const JsonVal* ud = fr->Find("UserData");
    if (ud && ud->type == JsonVal::String)
        out.userData.push_back(ud->str);
    const JsonVal* di = fr->Find("DisplayInfo");
    if (di && di->type == JsonVal::String)
        out.displayInfo.push_back(di->str);
    const JsonVal* ms = fr->Find("Motions");
    if (ms && ms->type == JsonVal::Object)
    {
        for (const auto& kv : ms->obj)
        {
            std::vector<std::string> files;
            for (size_t i = 0; i < kv.second.arr.size(); ++i)
            {
                const JsonVal* f = kv.second.arr[i].Find("File");
                if (f && f->type == JsonVal::String)
                    files.push_back(f->str);
            }
            out.motions.emplace_back(kv.first, std::move(files));
        }
    }
    return !out.mocFile.empty();
}

bool Live2DContainer::ParseMotion3Json(const char* json, size_t size, MotionData& out)
{
    if (!json || size == 0)
        return false;
    JsonVal root;
    if (!ParseTopLevel(json, size, root) || root.type != JsonVal::Object)
        return false;
    const JsonVal* meta = root.Find("Meta");
    if (meta && meta->type == JsonVal::Object)
    {
        const JsonVal* duration = meta->Find("Duration");
        if (duration && duration->type == JsonVal::Number)
            out.duration = std::strtof(duration->str.c_str(), nullptr);
        const JsonVal* loop = meta->Find("Loop");
        if (loop && loop->type == JsonVal::Bool)
            out.loop = loop->str == "true";
    }
    const JsonVal* curves = root.Find("Curves");
    if (!curves || curves->type != JsonVal::Array)
        return false;
    for (const JsonVal& curve : curves->arr)
    {
        if (curve.type != JsonVal::Object)
            continue;
        const JsonVal* id = curve.Find("Id");
        const JsonVal* segments = curve.Find("Segments");
        if (!id || id->type != JsonVal::String || !segments ||
            segments->type != JsonVal::Array)
            continue;
        MotionCurve parsed;
        parsed.id = id->str;
        parsed.segments.reserve(segments->arr.size());
        for (const JsonVal& point : segments->arr)
            if (point.type == JsonVal::Number)
                parsed.segments.push_back(std::strtof(point.str.c_str(), nullptr));
        if (parsed.segments.size() >= 2)
            out.curves.push_back(std::move(parsed));
    }
    return !out.curves.empty();
}

const std::string* Live2DContainer::DisplayNames::FindParameter(const std::string& id) const
{
    for (const auto& kv : parameters)
        if (kv.first == id)
            return &kv.second;
    return nullptr;
}

const std::string* Live2DContainer::DisplayNames::FindPart(const std::string& id) const
{
    for (const auto& kv : parts)
        if (kv.first == id)
            return &kv.second;
    return nullptr;
}

// cdi3.json：{ "Parameters":[{"Id","GroupId","Name"}...], "Parts":[...] }
// 游戏以 Name 为键（场景里的 `$勃起`/`$舌1` 即 cdi3 的 Name）；
// 缺 Name 时保留空串，由调用方回退到 Id。
bool Live2DContainer::ParseCdi3Json(const char* json, size_t size, DisplayNames& out)
{
    if (!json || size == 0)
        return false;
    JsonVal root;
    if (!ParseTopLevel(json, size, root) || root.type != JsonVal::Object)
        return false;
    auto collect = [](const JsonVal* arr, std::vector<std::pair<std::string, std::string>>& dst) {
        if (!arr || arr->type != JsonVal::Array)
            return;
        for (const JsonVal& item : arr->arr)
        {
            if (item.type != JsonVal::Object)
                continue;
            const JsonVal* id = item.Find("Id");
            if (!id || id->type != JsonVal::String)
                continue;
            const JsonVal* name = item.Find("Name");
            dst.emplace_back(id->str,
                             (name && name->type == JsonVal::String) ? name->str : std::string());
        }
    };
    collect(root.Find("Parameters"), out.parameters);
    collect(root.Find("Parts"), out.parts);
    return !out.parameters.empty() || !out.parts.empty();
}

// userdata3.json：{ "UserData":[ {"Target","Id","Value"} ... ] }
// 本作用它标记马赛克区：{"Target":"ArtMesh","Id":"ArtMesh417","Value":"mosaic"}。
// 这些网格的 atlas 区域只是纯色占位（ArtMesh417 为纯绿），必须识别后单独处理，
// 不能当普通美术绘制。
bool Live2DContainer::ParseUserData3Json(const char* json, size_t size,
                                         std::vector<UserDataEntry>& out)
{
    if (!json || size == 0)
        return false;
    JsonVal root;
    if (!ParseTopLevel(json, size, root) || root.type != JsonVal::Object)
        return false;
    const JsonVal* arr = root.Find("UserData");
    if (!arr || arr->type != JsonVal::Array)
        return false;
    for (const JsonVal& item : arr->arr)
    {
        if (item.type != JsonVal::Object)
            continue;
        const JsonVal* target = item.Find("Target");
        const JsonVal* id = item.Find("Id");
        const JsonVal* value = item.Find("Value");
        if (!id || id->type != JsonVal::String)
            continue;
        UserDataEntry e;
        e.id = id->str;
        if (target && target->type == JsonVal::String)
            e.target = target->str;
        if (value && value->type == JsonVal::String)
            e.value = value->str;
        out.push_back(std::move(e));
    }
    return !out.empty();
}
} // namespace krkrwgpu3
