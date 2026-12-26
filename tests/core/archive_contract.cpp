#include "tjsCommHead.h"

#include "PlatformFile.h"
#include "TVPArchive.h"
#include "TVPStorage.h"
#include "XP3Archive.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

namespace
{
using Bytes = std::vector<std::uint8_t>;

void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "ArchiveContract failed: %s:%d: %s\n", file, line, expr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

void AppendLE(Bytes& bytes, std::uint64_t value, unsigned width)
{
    for (unsigned i = 0; i < width; ++i)
        bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}

void AppendAsciiName(Bytes& bytes, const std::string& name)
{
    AppendLE(bytes, name.size(), 2);
    for (unsigned char ch : name)
        AppendLE(bytes, ch, 2);
}

void AppendUtf16Name(Bytes& bytes, const std::u16string& name, bool includeTerminator)
{
    AppendLE(bytes, name.size() + (includeTerminator ? 1 : 0), 2);
    for (char16_t ch : name)
        AppendLE(bytes, static_cast<std::uint16_t>(ch), 2);
    AppendLE(bytes, 0, 2);
}

void AppendChunk(Bytes& bytes, const char* tag, const Bytes& content)
{
    bytes.insert(bytes.end(), tag, tag + 4);
    AppendLE(bytes, content.size(), 8);
    bytes.insert(bytes.end(), content.begin(), content.end());
}

void AppendFile(Bytes& archive,
                Bytes& files,
                const std::string& name,
                std::uint32_t hash,
                const Bytes& payload)
{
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
    AppendLE(checksum, hash, 4);

    Bytes item;
    AppendChunk(item, "info", info);
    AppendChunk(item, "segm", segment);
    AppendChunk(item, "adlr", checksum);
    AppendChunk(files, "File", item);

    archive.insert(archive.end(), payload.begin(), payload.end());
}

Bytes MakeRawIndex(const Bytes& content, bool continued)
{
    Bytes result{static_cast<std::uint8_t>(continued ? 0x80 : 0x00)};
    AppendLE(result, content.size(), 8);
    result.insert(result.end(), content.begin(), content.end());
    return result;
}

void FinishArchiveHeader(Bytes& archive, std::uint64_t indexOffset)
{
    for (unsigned i = 0; i < 8; ++i)
        archive[11 + i] = static_cast<std::uint8_t>(indexOffset >> (i * 8));
}

Bytes StartArchive()
{
    Bytes archive{'X', 'P', '3', 13, 10, 32, 10, 26, 0x8b, 0x67, 1};
    archive.resize(19);
    return archive;
}

void WriteArchive(const std::string& path, const Bytes& bytes)
{
    std::ofstream out(path, std::ios::binary);
    CHECK(out.good());
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    CHECK(out.good());
}

std::unique_ptr<tTJSBinaryStream> OpenLocal(const std::string& path)
{
    std::unique_ptr<tTJSBinaryStream> stream(
        TVPCreateLocalFileStream(ttstr(path), ttstr(path), TJS_BS_READ));
    CHECK(stream != nullptr);
    return stream;
}

std::string ReadOne(tTJSBinaryStream* stream)
{
    CHECK(stream != nullptr);
    CHECK(stream->GetSize() == 1);
    char ch = 0;
    CHECK(stream->Read(&ch, 1) == 1);
    return std::string(1, ch);
}

void TestHnfnMappings(const std::string& dir)
{
    Bytes archive = StartArchive();
    Bytes files;
    AppendFile(archive, files, "opaque-1", 0x11111111u, {'1'});
    AppendFile(archive, files, "opaque-2", 0x11111111u, {'2'});
    AppendFile(archive, files, "opaque-3", 0x22222222u, {'3'});

    // hnfn chunks may follow the File chunks in the same index block.
    Bytes mappings;
    Bytes first;
    AppendLE(first, 0x11111111u, 4);
    AppendAsciiName(first, "chara/a.txt");
    AppendChunk(mappings, "hnfn", first);
    Bytes second;
    AppendLE(second, 0x11111111u, 4);
    AppendAsciiName(second, "chara/b.txt");
    AppendChunk(mappings, "hnfn", second);
    Bytes third;
    AppendLE(third, 0x22222222u, 4);
    AppendAsciiName(third, "startup.tjs");
    AppendChunk(mappings, "hnfn", third);

    files.insert(files.end(), mappings.begin(), mappings.end());
    const std::uint64_t indexOffset = archive.size();
    const Bytes index = MakeRawIndex(files, false);
    archive.insert(archive.end(), index.begin(), index.end());
    FinishArchiveHeader(archive, indexOffset);

    const std::string path = dir + "/hnfn.xp3";
    WriteArchive(path, archive);
    tTVPXP3Archive opened(ttstr(path), OpenLocal(path).release(), -1, true);
    CHECK(opened.GetCount() == 3);
    CHECK(!opened.IsExistent(TJS_N("opaque-1")));
    CHECK(!opened.IsExistent(TJS_N("opaque-2")));
    CHECK(!opened.IsExistent(TJS_N("opaque-3")));
    CHECK(ReadOne(opened.CreateStream(TJS_N("chara/a.txt"))) == "1");
    CHECK(ReadOne(opened.CreateStream(TJS_N("chara/b.txt"))) == "2");
    CHECK(ReadOne(opened.CreateStream(TJS_N("startup.tjs"))) == "3");
}

void TestEliFDigests(const std::string& dir)
{
    Bytes archive = StartArchive();
    Bytes files;
    AppendFile(archive, files, "STARTUP.TJS", 0, {'?'});
    AppendFile(archive, files, "9dc21133ca92fb9688def93e4f119d92", 0, {'A'});
    AppendFile(archive, files, "D09B15E74C06935873A0D5706D086018", 0, {'B'});
    AppendFile(archive, files, "plain.txt", 0, {'C'});

    Bytes paths;
    Bytes startup;
    AppendLE(startup, 0, 4);
    AppendUtf16Name(startup, u"startup.tjs", false);
    AppendChunk(paths, "eliF", startup);
    Bytes unicode;
    AppendLE(unicode, 0, 4);
    AppendUtf16Name(unicode, u"UI/音声.txt", true);
    AppendChunk(paths, "eliF", unicode);

    const std::uint64_t indexOffset = archive.size();
    const Bytes first = MakeRawIndex(files, true);
    archive.insert(archive.end(), first.begin(), first.end());
    AppendLE(archive, archive.size() + 8, 8);
    const Bytes second = MakeRawIndex(paths, false);
    archive.insert(archive.end(), second.begin(), second.end());
    FinishArchiveHeader(archive, indexOffset);

    const std::string path = dir + "/elif.xp3";
    WriteArchive(path, archive);

    tTVPXP3Archive normalized(ttstr(path), OpenLocal(path).release(), -1, true);
    CHECK(normalized.GetCount() == 3);
    CHECK(ReadOne(normalized.CreateStream(TJS_N("startup.tjs"))) == "B");
    CHECK(ReadOne(normalized.CreateStream(TJS_N("ui/音声.txt"))) == "A");
    CHECK(ReadOne(normalized.CreateStream(TJS_N("plain.txt"))) == "C");
    // Stored path digests remain usable as lookup aliases.
    CHECK(ReadOne(normalized.CreateStream(TJS_N("d09b15e74c06935873a0d5706d086018"))) == "B");
    CHECK(ReadOne(normalized.CreateStream(TJS_N("9dc21133ca92fb9688def93e4f119d92"))) == "A");

    tTVPXP3Archive original(ttstr(path), OpenLocal(path).release(), -1, false);
    CHECK(original.GetCount() == 3);
    CHECK(original.GetName(0) == TJS_N("UI/音声.txt"));
    CHECK(ReadOne(original.CreateStream(TJS_N("ui/音声.txt"))) == "A");
}

void TestRootAutoPathPriority(const std::string& dir)
{
    const std::string patchPath = dir + "/patch.xp3";
    const std::string dataPath = dir + "/data.xp3";
    {
        Bytes archive = StartArchive();
        Bytes files;
        AppendFile(archive, files, "same.txt", 1, {'P'});
        AppendFile(archive, files, "tools/startup.tjs", 2, {'X'});
        const std::uint64_t indexOffset = archive.size();
        const Bytes index = MakeRawIndex(files, false);
        archive.insert(archive.end(), index.begin(), index.end());
        FinishArchiveHeader(archive, indexOffset);
        WriteArchive(patchPath, archive);
    }
    {
        Bytes archive = StartArchive();
        Bytes files;
        AppendFile(archive, files, "same.txt", 3, {'D'});
        AppendFile(archive, files, "startup.tjs", 4, {'R'});
        const std::uint64_t indexOffset = archive.size();
        const Bytes index = MakeRawIndex(files, false);
        archive.insert(archive.end(), index.begin(), index.end());
        FinishArchiveHeader(archive, indexOffset);
        WriteArchive(dataPath, archive);
    }

    TVPClearAllAutoPath();
    TVPClearStorageCaches();
    TVPClearArchiveCache();
    TVPSetCurrentDirectory(ttstr("file://" + dir + "/"));
    TVPAddAutoPath(ttstr("file://" + patchPath + TVPArchiveDelimiter));
    TVPAddAutoPath(ttstr("file://" + dataPath + TVPArchiveDelimiter));

    const ttstr placed = TVPGetPlacedPath(TJS_N("startup.tjs"));
    CHECK(placed.AsStdString().find("data.xp3>startup.tjs") != std::string::npos);
    CHECK(placed.AsStdString().find("patch.xp3") == std::string::npos);

    std::unique_ptr<tTJSBinaryStream> startup(TVPCreateStream(TJS_N("startup.tjs")));
    CHECK(ReadOne(startup.get()) == "R");
    // Root entries of patch archives still win over data archive root entries.
    std::unique_ptr<tTJSBinaryStream> same(TVPCreateStream(TJS_N("same.txt")));
    CHECK(ReadOne(same.get()) == "P");
    // The nested helper remains addressable through its archive-qualified name.
    std::unique_ptr<tTJSBinaryStream> nested(
        TVPCreateStream(ttstr("file://" + patchPath + ">tools/startup.tjs")));
    CHECK(ReadOne(nested.get()) == "X");

    TVPClearAllAutoPath();
    TVPClearStorageCaches();
    TVPClearArchiveCache();
}

void TestAutoPathPathQualifiedGuard(const std::string& dir)
{
    const std::string archivePath = dir + "/nested.xp3";
    {
        Bytes archive = StartArchive();
        Bytes files;
        AppendFile(archive, files, "root.tjs", 1, {'R'});
        AppendFile(archive, files, "system/texttagconverter.tjs", 2, {'T'});
        AppendFile(archive, files, "main/title_bg.png", 3, {'I'});
        const std::uint64_t indexOffset = archive.size();
        const Bytes index = MakeRawIndex(files, false);
        archive.insert(archive.end(), index.begin(), index.end());
        FinishArchiveHeader(archive, indexOffset);
        WriteArchive(archivePath, archive);
    }

    TVPClearAllAutoPath();
    TVPClearStorageCaches();
    TVPClearArchiveCache();
    TVPSetCurrentDirectory(ttstr("file://" + dir + "/"));
    TVPAddAutoPath(ttstr("file://" + archivePath + TVPArchiveDelimiter));

    // Bare names still resolve nested archive scripts for KAG loading.
    const ttstr bare = TVPGetPlacedPath(TJS_N("TextTagConverter.tjs"));
    CHECK(bare.AsLowerCase().AsStdString().find("nested.xp3>system/texttagconverter.tjs") !=
          std::string::npos);
    // Relative archive paths resolve exact nested entries.
    const ttstr relative = TVPGetPlacedPath(TJS_N("system/TextTagConverter.tjs"));
    CHECK(relative.AsLowerCase().AsStdString().find("nested.xp3>system/texttagconverter.tjs") !=
          std::string::npos);
    const ttstr wrongDir = TVPGetPlacedPath(TJS_N("other/TextTagConverter.tjs"));
    CHECK(wrongDir.IsEmpty());
    const ttstr relativeDot = TVPGetPlacedPath(TJS_N("./TextTagConverter.tjs"));
    CHECK(relativeDot.AsLowerCase().AsStdString().find(
              "nested.xp3>system/texttagconverter.tjs") != std::string::npos);
    const ttstr relativeDotWrongDir = TVPGetPlacedPath(TJS_N("./other/TextTagConverter.tjs"));
    CHECK(relativeDotWrongDir.IsEmpty());
    // Path-qualified probes must not match nested archive entries by basename.
    const ttstr absoluteNested = TVPGetPlacedPath(ttstr("file://" + dir + "/TextTagConverter.tjs"));
    CHECK(absoluteNested.IsEmpty());
    const ttstr absoluteNestedPng = TVPGetPlacedPath(ttstr("file://" + dir + "/main/title_bg.png"));
    CHECK(absoluteNestedPng.IsEmpty());
    // Top-level archive entries keep Kirikiri's basename fallback behavior.
    const ttstr absoluteRoot = TVPGetPlacedPath(ttstr("file://" + dir + "/root.tjs"));
    CHECK(absoluteRoot.AsStdString().find("nested.xp3>root.tjs") != std::string::npos);
    const ttstr relativeNestedPng = TVPGetPlacedPath(TJS_N("main/title_bg.png"));
    CHECK(relativeNestedPng.AsLowerCase().AsStdString().find("nested.xp3>main/title_bg.png") !=
          std::string::npos);
    // Archive-qualified short names (UI overrides) retain basename fallback.
    const ttstr archiveQualified =
        TVPGetPlacedPath(ttstr("file://" + archivePath + ">TextTagConverter.tjs"));
    CHECK(archiveQualified.AsLowerCase().AsStdString().find(
              "nested.xp3>system/texttagconverter.tjs") != std::string::npos);

    TVPClearAllAutoPath();
    TVPClearStorageCaches();
    TVPClearArchiveCache();
}
void TestPackedProjectFolderAlias(const std::string& dir)
{
    const std::string dataPath = dir + "/data.xp3";
    {
        Bytes archive = StartArchive();
        Bytes files;
        AppendFile(archive, files, "root.tjs", 1, {'R'});
        AppendFile(archive, files, "scenario/DB/Output/stand_info.ks", 2, {'S'});
        const std::uint64_t indexOffset = archive.size();
        const Bytes index = MakeRawIndex(files, false);
        archive.insert(archive.end(), index.begin(), index.end());
        FinishArchiveHeader(archive, indexOffset);
        WriteArchive(dataPath, archive);
    }

    TVPClearAllAutoPath();
    TVPClearStorageCaches();
    TVPClearArchiveCache();
    const ttstr savedProjectDir = TVPProjectDir;
    const ttstr projectRoot = TVPNormalizeStorageName(ttstr("file://." + dir + "/"));
    TVPProjectDir = projectRoot;
    TVPSetCurrentDirectory(projectRoot);
    TVPAddAutoPath(ttstr("file://" + dataPath + TVPArchiveDelimiter));

    // System.exePath + "/data/..." maps to data.xp3>... for packed data folders.
    const ttstr projectQuery = ttstr(projectRoot + "data/scenario/DB/Output/stand_info.ks");
    const ttstr placed = TVPGetPlacedPath(projectQuery);
    CHECK(placed.AsLowerCase().AsStdString().find(
              "data.xp3>scenario/db/output/stand_info.ks") != std::string::npos);
    std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(projectQuery));
    CHECK(ReadOne(stream.get()) == "S");

    const ttstr relativeAlias =
        TVPGetPlacedPath(TJS_N("data/scenario/DB/Output/stand_info.ks"));
    CHECK(relativeAlias.AsLowerCase().AsStdString().find(
              "data.xp3>scenario/db/output/stand_info.ks") != std::string::npos);
    const ttstr wrongFolder =
        TVPGetPlacedPath(ttstr(projectRoot + "data/other/stand_info.ks"));
    CHECK(wrongFolder.IsEmpty());
    // Unrelated project-absolute nested entries remain rejected by the guard.
    const ttstr absoluteNested =
        TVPGetPlacedPath(ttstr(projectRoot + "scenario/DB/Output/stand_info.ks"));
    CHECK(absoluteNested.IsEmpty());

    TVPProjectDir = savedProjectDir;
    TVPClearAllAutoPath();
    TVPClearStorageCaches();
    TVPClearArchiveCache();
}
} // namespace

int main()
{
    const std::string dir = "/data/local/tmp/archive_contract_" +
                            std::to_string(static_cast<long long>(::getpid()));
    TVPCreateFolders(ttstr(dir));
    try
    {
        TestHnfnMappings(dir);
        TestEliFDigests(dir);
        TestRootAutoPathPriority(dir);
        TestAutoPathPathQualifiedGuard(dir);
        TestPackedProjectFolderAlias(dir);
    }
    catch (const TJS::eTJS& e)
    {
        std::fprintf(stderr, "ArchiveContract TJS error: %s\n",
                     e.GetMessage().AsStdString().c_str());
        return 2;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "ArchiveContract error: %s\n", e.what());
        return 2;
    }

    for (const std::string& name : {"hnfn.xp3", "elif.xp3", "patch.xp3", "data.xp3", "nested.xp3"})
        TVPDeleteFile(dir + "/" + name);
    TVPDeleteFolder(dir);

    std::printf("ArchiveContract passed\n");
    return 0;
}
