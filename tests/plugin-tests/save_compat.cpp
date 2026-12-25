#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "TVPStorage.h"

namespace {
using Bytes = std::vector<std::uint8_t>;

struct TempDir {
    std::string path;

    explicit TempDir(const char* tag)
    {
        path = "/tmp/krkrwgpu3_" + std::string(tag) + "_" + std::to_string(getpid());
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }

    ~TempDir() { std::filesystem::remove_all(path); }
};

void WriteBytes(const std::string& path, const std::string& bytes)
{
    std::ofstream out(path, std::ios::binary);
    REQUIRE(out.good());
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

std::string ReadAll(tTJSBinaryStream& stream)
{
    std::string out(static_cast<size_t>(stream.GetSize()), '\0');
    if(!out.empty())
        stream.ReadBuffer(&out[0], static_cast<tjs_uint>(out.size()));
    return out;
}

void AppendLE(Bytes& bytes, std::uint64_t value, unsigned width)
{
    for(unsigned i = 0; i < width; ++i)
        bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}

void AppendAsciiName(Bytes& bytes, const std::string& name)
{
    AppendLE(bytes, name.size(), 2);
    for(unsigned char ch : name)
        AppendLE(bytes, ch, 2);
}

void AppendChunk(Bytes& bytes, const char* tag, const Bytes& content)
{
    bytes.insert(bytes.end(), tag, tag + 4);
    AppendLE(bytes, content.size(), 8);
    bytes.insert(bytes.end(), content.begin(), content.end());
}

Bytes BuildXp3(const std::vector<std::pair<std::string, std::string>>& files)
{
    Bytes archive = {'X', 'P', '3', 13, 10, 32, 10, 26, 0x8b, 0x67, 1};
    archive.resize(19);
    Bytes index;
    std::uint32_t hash = 1;
    for(const auto& file : files)
    {
        const std::string& name = file.first;
        const std::string& payload = file.second;
        Bytes info;
        AppendLE(info, 0, 4);
        AppendLE(info, payload.size(), 8);
        AppendLE(info, payload.size(), 8);
        AppendAsciiName(info, name);

        Bytes segment;
        AppendLE(segment, 0, 4);
        AppendLE(segment, archive.size(), 8);
        AppendLE(segment, payload.size(), 8);
        AppendLE(segment, payload.size(), 8);

        Bytes checksum;
        AppendLE(checksum, hash++, 4);

        Bytes item;
        AppendChunk(item, "info", info);
        AppendChunk(item, "segm", segment);
        AppendChunk(item, "adlr", checksum);
        AppendChunk(index, "File", item);

        archive.insert(archive.end(), payload.begin(), payload.end());
    }
    const std::uint64_t indexOffset = archive.size();
    Bytes indexBlock{0x00};
    AppendLE(indexBlock, index.size(), 8);
    indexBlock.insert(indexBlock.end(), index.begin(), index.end());
    archive.insert(archive.end(), indexBlock.begin(), indexBlock.end());
    for(unsigned i = 0; i < 8; ++i)
        archive[11 + i] = static_cast<std::uint8_t>(indexOffset >> (i * 8));
    return archive;
}

void ResetStorage()
{
    TVPClearAllAutoPath();
    TVPClearStorageCaches();
    TVPClearArchiveCache();
    TVPSetCurrentDirectory(TJS_N("file://./"));
}
} // namespace

TEST_CASE("Savedata thumbnail lookup falls back to a legacy BMP suffix", "[storage]")
{
    TempDir tmp("save_compat");
    const std::string saveDir = tmp.path + "/savedata_fhd";
    const std::string otherDir = tmp.path + "/other";
    std::filesystem::create_directories(saveDir);
    std::filesystem::create_directories(otherDir);
    WriteBytes(saveDir + "/data0.bmp", "OLD_BMP");
    WriteBytes(saveDir + "/data1.jpg", "NEW_JPG");
    WriteBytes(saveDir + "/data_bad.bmp", "BAD");
    WriteBytes(otherDir + "/data0.bmp", "OTHER");

    ResetStorage();
    const std::string legacyRequest = "file://" + saveDir + "/data0.jpg";
    const ttstr placed = TVPGetPlacedPath(ttstr(legacyRequest.c_str()));
    REQUIRE(placed.AsStdString().find("data0.bmp") != std::string::npos);
    {
        std::unique_ptr<tTJSBinaryStream> stream(
            TVPCreateStream(ttstr(legacyRequest.c_str()), TJS_BS_READ));
        REQUIRE(stream != nullptr);
        REQUIRE(ReadAll(*stream) == "OLD_BMP");
    }

    const ttstr direct = TVPGetPlacedPath(ttstr(("file://" + saveDir + "/data1.jpg").c_str()));
    REQUIRE(direct.AsStdString().find("data1.jpg") != std::string::npos);
    {
        std::unique_ptr<tTJSBinaryStream> stream(
            TVPCreateStream(ttstr(("file://" + saveDir + "/data1.jpg").c_str()),
                            TJS_BS_READ));
        REQUIRE(stream != nullptr);
        REQUIRE(ReadAll(*stream) == "NEW_JPG");
    }

    REQUIRE(TVPGetPlacedPath(ttstr(("file://" + otherDir + "/data0.jpg").c_str())).IsEmpty());
    REQUIRE(TVPGetPlacedPath(ttstr(("file://" + saveDir + "/data_bad.jpg").c_str())).IsEmpty());
    ResetStorage();
}

TEST_CASE("AutoPath resolves nested archive entry beside same-named root file", "[storage]")
{
    TempDir tmp("autopath_nested");
    const std::string launcher = tmp.path + "/@fhd_launcher.xp3";
    const std::string data = tmp.path + "/data_fhd.xp3";
    const Bytes launcherBytes = BuildXp3({{"system/initialize.tjs", "S"}});
    const Bytes dataBytes = BuildXp3({{"initialize.tjs", "R"}});
    WriteBytes(launcher, std::string(launcherBytes.begin(), launcherBytes.end()));
    WriteBytes(data, std::string(dataBytes.begin(), dataBytes.end()));

    ResetStorage();
    TVPSetCurrentDirectory(ttstr(("file://" + tmp.path + "/").c_str()));
    TVPAddAutoPath(ttstr(("file://" + launcher + ">").c_str()));
    TVPAddAutoPath(ttstr(("file://" + data + ">").c_str()));

    const ttstr root = TVPGetPlacedPath(TJS_N("initialize.tjs"));
    REQUIRE(root.AsStdString().find("data_fhd.xp3>initialize.tjs") != std::string::npos);
    {
        std::unique_ptr<tTJSBinaryStream> stream(
            TVPCreateStream(TJS_N("initialize.tjs"), TJS_BS_READ));
        REQUIRE(stream != nullptr);
        REQUIRE(ReadAll(*stream) == "R");
    }

    for(const tjs_char* request : {TJS_N("system/initialize.tjs"),
                                   TJS_N("system/Initialize.tjs")})
    {
        const ttstr nested = TVPGetPlacedPath(request);
        REQUIRE(nested.AsStdString().find("@fhd_launcher.xp3>system/initialize.tjs") !=
                std::string::npos);
        std::unique_ptr<tTJSBinaryStream> stream(
            TVPCreateStream(request, TJS_BS_READ));
        REQUIRE(stream != nullptr);
        REQUIRE(ReadAll(*stream) == "S");
    }
    REQUIRE(TVPGetPlacedPath(TJS_N("other/initialize.tjs")).IsEmpty());
    ResetStorage();
}
