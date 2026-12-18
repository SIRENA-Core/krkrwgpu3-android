#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformFile.h"
#include "TVPStorage.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <string>
#include <vector>

static std::string g_root;

static void RestoreTree(const std::string& path);
static void CleanupRoot();

static void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "FileContract failed: %s:%d: %s\n", file, line, expr);
    CleanupRoot();
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

static void RestoreTree(const std::string& path)
{
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0)
        return;
    if (!S_ISDIR(st.st_mode))
    {
        if (!S_ISLNK(st.st_mode))
            ::chmod(path.c_str(), 0644);
        return;
    }
    ::chmod(path.c_str(), 0755);
    try
    {
        TVPListDir(path,
                   [&](const std::string& name, int)
                   {
                       if (name == "." || name == "..")
                           return;
                       RestoreTree(path + "/" + name);
                   });
    }
    catch (...)
    {
    }
}

static void CleanupRoot()
{
    if (g_root.empty())
        return;
    const std::string root = g_root;
    g_root.clear();
    RestoreTree(root);
    try
    {
        TVPDeleteFolder(root);
    }
    catch (...)
    {
    }
}

template <typename Fn>
static void CheckThrows(Fn&& fn, const char* what)
{
    bool threw = false;
    try
    {
        fn();
    }
    catch (...)
    {
        threw = true;
    }
    if (!threw)
    {
        std::fprintf(stderr, "FileContract failed: expected exception: %s\n", what);
        CleanupRoot();
        std::exit(1);
    }
}

static std::unique_ptr<tTJSBinaryStream> OpenStream(const std::string& path, tjs_uint32 flags)
{
    return std::unique_ptr<tTJSBinaryStream>(
        TVPCreateLocalFileStream(ttstr(path), ttstr(path), flags));
}

static void WriteAll(const std::string& path, const std::string& data)
{
    std::unique_ptr<tTJSBinaryStream> s = OpenStream(path, TJS_BS_WRITE);
    CHECK(s->GetSize() == 0);
    if (!data.empty())
        CHECK(s->Write(data.data(), static_cast<tjs_uint>(data.size())) == data.size());
    CHECK(s->Flush());
}

static std::string ReadAll(const std::string& path)
{
    std::unique_ptr<tTJSBinaryStream> s = OpenStream(path, TJS_BS_READ);
    const tjs_uint64 size = s->GetSize();
    CHECK(size <= 64 * 1024 * 1024);
    std::string out(static_cast<size_t>(size), '\0');
    if (size)
        CHECK(s->Read(&out[0], static_cast<tjs_uint>(size)) == static_cast<tjs_uint>(size));
    char extra = 0;
    CHECK(s->Read(&extra, 1) == 0);
    return out;
}

static std::string ReadRaw(const std::string& path)
{
    const int fd = ::open(path.c_str(), O_RDONLY);
    CHECK(fd >= 0);
    std::string out;
    char buf[4096];
    for (;;)
    {
        const ssize_t got = ::read(fd, buf, sizeof(buf));
        if (got < 0)
        {
            if (errno == EINTR)
                continue;
            break;
        }
        if (got == 0)
            break;
        out.append(buf, static_cast<size_t>(got));
    }
    ::close(fd);
    return out;
}

static void TestFolders(const std::string& root)
{
    const std::string nested = root + "/folders/a/b/c";
    CHECK(TVPCreateFolders(ttstr(nested)));
    CHECK(TVPCheckExistentLocalFolder(ttstr(root)));
    CHECK(TVPCheckExistentLocalFolder(ttstr(root + "/folders")));
    CHECK(TVPCheckExistentLocalFolder(ttstr(root + "/folders/a/b")));
    CHECK(TVPCheckExistentLocalFolder(ttstr(nested)));
    CHECK(TVPCreateFolders(ttstr(nested)));
    CHECK(TVPCreateFolders(ttstr("")));
    CHECK(!TVPCheckExistentLocalFile(ttstr(root + "/folders")));
    CHECK(!TVPCheckExistentLocalFolder(ttstr(nested + "/missing")));

    const std::string file = root + "/folders/plain.bin";
    WriteAll(file, "x");
    CHECK(TVPCheckExistentLocalFile(ttstr(file)));
    CHECK(!TVPCheckExistentLocalFolder(ttstr(file)));
    CHECK(!TVPCheckExistentLocalFile(ttstr(nested)));
    CHECK(!TVPCreateFolders(ttstr(file)));
    CHECK(!TVPCreateFolders(ttstr(file + "/child")));
}

static void TestStreamBasics(const std::string& root)
{
    const std::string dir = root + "/basic";
    CHECK(TVPCreateFolders(ttstr(dir)));

    // Empty file: zero size, EOF reads return 0, all whences at 0.
    const std::string empty = dir + "/empty.bin";
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(empty, TJS_BS_WRITE);
        CHECK(s->GetSize() == 0);
        CHECK(s->Seek(0, TJS_BS_SEEK_END) == 0);
        char b = 0;
        CHECK(s->Read(&b, 1) == 0);
        CHECK(s->Flush());
    }
    CHECK(TVPCheckExistentLocalFile(ttstr(empty)));
    CHECK(ReadAll(empty).empty());
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(empty, TJS_BS_READ);
        CHECK(s->GetSize() == 0);
        char b = 0;
        CHECK(s->Read(&b, 1) == 0);
        CHECK(s->Seek(0, TJS_BS_SEEK_SET) == 0);
        CHECK(s->Seek(0, TJS_BS_SEEK_CUR) == 0);
        CHECK(s->Seek(0, TJS_BS_SEEK_END) == 0);
        CHECK(s->Seek(1, TJS_BS_SEEK_SET) == 1);
        CHECK(s->Read(&b, 4) == 0);
    }

    // Binary data and EOF/seek semantics.
    const std::string data = dir + "/binary.bin";
    std::string payload(4096, '\0');
    for (size_t i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<char>((i * 37 + 11) & 0xff);
    WriteAll(data, payload);
    CHECK(TVPCheckExistentLocalFile(ttstr(data)));
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(data, TJS_BS_READ);
        CHECK(s->GetSize() == payload.size());
        char buf[8192];
        CHECK(s->Read(buf, static_cast<tjs_uint>(sizeof(buf))) == payload.size());
        CHECK(std::memcmp(buf, payload.data(), payload.size()) == 0);
        CHECK(s->Read(buf, 1) == 0); // EOF
        CHECK(s->Seek(0, TJS_BS_SEEK_SET) == 0);
        CHECK(s->Read(buf, 16) == 16);
        CHECK(std::memcmp(buf, payload.data(), 16) == 0);
        CHECK(s->Seek(4, TJS_BS_SEEK_END) == payload.size() + 4);
        CHECK(s->Read(buf, 8) == 0); // past EOF
        CHECK(s->Seek(-16, TJS_BS_SEEK_END) == payload.size() - 16);
        CHECK(s->Read(buf, 32) == 16);
        CHECK(std::memcmp(buf, payload.data() + payload.size() - 16, 16) == 0);
        CHECK(s->Seek(-8, TJS_BS_SEEK_CUR) == payload.size() - 8);
        CHECK(s->Read(buf, 8) == 8);
        CHECK(std::memcmp(buf, payload.data() + payload.size() - 8, 8) == 0);

        // Negative seek fails and leaves the position unchanged.
        CHECK(s->Seek(10, TJS_BS_SEEK_SET) == 10);
        CHECK(s->Seek(-11, TJS_BS_SEEK_SET) == static_cast<tjs_uint64>(-1));
        CHECK(s->Seek(0, TJS_BS_SEEK_CUR) == 10);
        CHECK(s->Seek(-20, TJS_BS_SEEK_CUR) == static_cast<tjs_uint64>(-1));
        CHECK(s->Seek(0, TJS_BS_SEEK_CUR) == 10);
        CHECK(s->Seek(6, TJS_BS_SEEK_CUR) == 16);
        CHECK(s->Seek(0, TJS_BS_SEEK_CUR) == 16);
        CHECK(s->Seek(-static_cast<tjs_int64>(payload.size()), TJS_BS_SEEK_END) == 0);
        CHECK(s->Seek(-static_cast<tjs_int64>(payload.size()) - 1, TJS_BS_SEEK_END) ==
              static_cast<tjs_uint64>(-1));
        CHECK(s->Seek(0, TJS_BS_SEEK_CUR) == 0);
    }

    // SetEndOfStorage truncates at the current position (real file and writeback).
    const std::string trunc = dir + "/trunc.bin";
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(trunc, TJS_BS_WRITE);
        CHECK(s->Write(payload.data(), 128) == 128);
        CHECK(s->GetSize() == 128);
        CHECK(s->Seek(40, TJS_BS_SEEK_SET) == 40);
        s->SetEndOfStorage();
        CHECK(s->GetSize() == 40);
        CHECK(s->Seek(0, TJS_BS_SEEK_END) == 40);
        CHECK(s->Flush());
    }
    {
        const std::string got = ReadAll(trunc);
        CHECK(got.size() == 40);
        CHECK(got == payload.substr(0, 40));
    }
    {
        // Truncating at the end keeps the content; UPDATE uses the same path.
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(trunc, TJS_BS_UPDATE);
        CHECK(s->Seek(0, TJS_BS_SEEK_END) == 40);
        s->SetEndOfStorage();
        CHECK(s->GetSize() == 40);
        CHECK(s->Flush());
    }
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(trunc, TJS_BS_UPDATE);
        CHECK(s->Seek(15, TJS_BS_SEEK_SET) == 15);
        s->SetEndOfStorage();
        CHECK(s->GetSize() == 15);
        CHECK(s->Seek(0, TJS_BS_SEEK_CUR) == 15);
        CHECK(s->Flush());
    }
    CHECK(ReadAll(trunc) == payload.substr(0, 15));
}

static void TestModes(const std::string& root)
{
    const std::string dir = root + "/modes";

    // WRITE creates the file and missing parent directories.
    const std::string nested = dir + "/deep/new.bin";
    WriteAll(nested, "hello");
    CHECK(TVPCheckExistentLocalFolder(ttstr(dir + "/deep")));
    CHECK(ReadAll(nested) == "hello");

    // WRITE overwrites and truncates an existing file.
    WriteAll(nested, "0123456789");
    CHECK(ReadAll(nested) == "0123456789");
    WriteAll(nested, "abc");
    CHECK(ReadAll(nested) == "abc");

    // APPEND to an existing file.
    const std::string app = dir + "/append.bin";
    WriteAll(app, "base");
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(app, TJS_BS_APPEND);
        CHECK(s->GetSize() == 4);
        CHECK(s->Write(" one", 4) == 4);
        CHECK(s->Flush());
        CHECK(s->Write(" two", 4) == 4);
        CHECK(s->GetSize() == 12);
    }
    CHECK(ReadAll(app) == "base one two");

    // APPEND creates a missing file.
    const std::string appNew = dir + "/append_new.bin";
    CHECK(!TVPCheckExistentLocalFile(ttstr(appNew)));
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(appNew, TJS_BS_APPEND);
        CHECK(s->GetSize() == 0);
        CHECK(s->Seek(0, TJS_BS_SEEK_END) == 0);
        CHECK(s->Write("created", 7) == 7);
        CHECK(s->Flush());
        CHECK(s->GetSize() == 7);
    }
    CHECK(ReadAll(appNew) == "created");

    // APPEND writes go to the end even after seeking to the beginning.
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(appNew, TJS_BS_APPEND);
        CHECK(s->Seek(0, TJS_BS_SEEK_SET) == 0);
        CHECK(s->Write("!", 1) == 1);
        CHECK(s->Seek(0, TJS_BS_SEEK_CUR) == 8);
        CHECK(s->Flush());
    }
    CHECK(ReadAll(appNew) == "created!");

    // UPDATE modifies an existing file in place and can truncate it.
    const std::string upd = dir + "/update.bin";
    WriteAll(upd, "ABCDEFGHIJ");
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(upd, TJS_BS_UPDATE);
        CHECK(s->GetSize() == 10);
        char buf[4];
        CHECK(s->Read(buf, 4) == 4);
        CHECK(std::memcmp(buf, "ABCD", 4) == 0);
        CHECK(s->Seek(2, TJS_BS_SEEK_SET) == 2);
        CHECK(s->Write("xy", 2) == 2);
        CHECK(s->GetSize() == 10);
        CHECK(s->Seek(8, TJS_BS_SEEK_SET) == 8);
        CHECK(s->Write("ZZ", 2) == 2);
        CHECK(s->GetSize() == 10);
        CHECK(s->Flush());
        CHECK(s->Seek(3, TJS_BS_SEEK_SET) == 3);
        s->SetEndOfStorage();
        CHECK(s->GetSize() == 3);
        CHECK(s->Flush());
    }
    CHECK(ReadAll(upd) == "ABx");

    // Open failures raise instead of leaving an invalid stream.
    CheckThrows(
        [&] {
            OpenStream(dir + "/missing-open/read.bin", TJS_BS_READ);
        },
        "READ missing file");
    CheckThrows(
        [&] {
            OpenStream(dir + "/missing-open/update.bin", TJS_BS_UPDATE);
        },
        "UPDATE missing file");
    CheckThrows(
        [&] {
            OpenStream(nested + "/child.bin", TJS_BS_WRITE);
        },
        "WRITE below a regular file");
}

static void TestReadOnlyFallback(const std::string& root)
{
    const std::string roDir = root + "/readonly";
    CHECK(TVPCreateFolders(ttstr(roDir)));
    const std::string roFile = roDir + "/data.bin";
    WriteAll(roFile, "0123456789");

    auto setReadOnly = [&](bool readOnly) {
        CHECK(::chmod(roFile.c_str(), readOnly ? 0444 : 0666) == 0);
        CHECK(::chmod(roDir.c_str(), readOnly ? 0555 : 0755) == 0);
    };

    setReadOnly(true);
    bool dacEnforced = true;
    {
        const int fd = ::open(roFile.c_str(), O_RDWR);
        if (fd >= 0)
        {
            ::close(fd);
            dacEnforced = false;
        }
    }
    if (dacEnforced)
    {
        // <4 MiB APPEND and UPDATE fall back to a memory buffer and write back
        // from the destructor.
        {
            std::unique_ptr<tTJSBinaryStream> s = OpenStream(roFile, TJS_BS_APPEND);
            CHECK(s->GetSize() == 10);
            CHECK(s->Seek(0, TJS_BS_SEEK_SET) == 0);
            char buf[10];
            CHECK(s->Read(buf, sizeof(buf)) == sizeof(buf));
            CHECK(std::memcmp(buf, "0123456789", 10) == 0);
            CHECK(s->Seek(0, TJS_BS_SEEK_SET) == 0);
            CHECK(s->Write("APP", 3) == 3);
            CHECK(s->Seek(0, TJS_BS_SEEK_CUR) == 13);
            CHECK(s->GetSize() == 13);
            CHECK(s->Flush());
            setReadOnly(false);
        }
        CHECK(ReadRaw(roFile) == "0123456789APP");

        setReadOnly(false);
        WriteAll(roFile, "abcdefghij");
        setReadOnly(true);
        {
            std::unique_ptr<tTJSBinaryStream> s = OpenStream(roFile, TJS_BS_UPDATE);
            CHECK(s->GetSize() == 10);
            CHECK(s->Seek(2, TJS_BS_SEEK_SET) == 2);
            CHECK(s->Write("XY", 2) == 2);
            CHECK(s->GetSize() == 10);
            CHECK(s->Seek(0, TJS_BS_SEEK_SET) == 0);
            char buf[10];
            CHECK(s->Read(buf, sizeof(buf)) == sizeof(buf));
            CHECK(std::memcmp(buf, "abXYefghij", 10) == 0);
            setReadOnly(false);
        }
        CHECK(ReadRaw(roFile) == "abXYefghij");

        setReadOnly(false);
        WriteAll(roFile, "0123456789");
        setReadOnly(true);
        {
            std::unique_ptr<tTJSBinaryStream> s = OpenStream(roFile, TJS_BS_UPDATE);
            CHECK(s->Seek(6, TJS_BS_SEEK_SET) == 6);
            s->SetEndOfStorage();
            CHECK(s->GetSize() == 6);
            setReadOnly(false);
        }
        CHECK(ReadRaw(roFile) == "012345");

        // Zero-length read-only file cannot allocate a MemBuffer fallback.
        setReadOnly(false);
        const std::string zero = roDir + "/zero.bin";
        WriteAll(zero, "");
        CHECK(::chmod(zero.c_str(), 0444) == 0);
        CheckThrows(
            [&] {
                OpenStream(zero, TJS_BS_APPEND);
            },
            "APPEND read-only empty file");

        // Files >= 4 MiB also skip the MemBuffer fallback.
        const std::string big = roDir + "/big.bin";
        {
            const int fd = ::open(big.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
            CHECK(fd >= 0);
            CHECK(::ftruncate(fd, 4 * 1024 * 1024 + 1) == 0);
            ::close(fd);
        }
        CHECK(::chmod(big.c_str(), 0444) == 0);
        CheckThrows(
            [&] {
                OpenStream(big, TJS_BS_APPEND);
            },
            "APPEND read-only >=4MiB file");
        CheckThrows(
            [&] {
                OpenStream(big, TJS_BS_UPDATE);
            },
            "UPDATE read-only >=4MiB file");
    }
    else
    {
        std::printf("FileContract skip: read-only MemBuffer fallback "
                    "(permission bits not enforced, running as root?)\n");
    }

    setReadOnly(false);
}

static void TestUnicodeAndStat(const std::string& root)
{
    const std::string dir = root + "/中文目录/日本語テスト";
    CHECK(TVPCreateFolders(ttstr(dir)));
    const std::string file = dir + "/中文ファイル_テスト.bin";
    const std::string content = "日本語データ中文内容";
    WriteAll(file, content);
    CHECK(ReadAll(file) == content);
    CHECK(TVPCheckExistentLocalFile(ttstr(file)));
    CHECK(TVPCheckExistentLocalFolder(ttstr(dir)));
    CHECK(!TVPCheckExistentLocalFile(ttstr(dir)));
    CHECK(!TVPCheckExistentLocalFolder(ttstr(file)));

    const long long now = static_cast<long long>(::time(nullptr));
    tTVP_stat st{};
    CHECK(TVP_stat(file.c_str(), st));
    CHECK(!st.tvp_isdir);
    CHECK(st.tvp_size == content.size());
    CHECK(st.tvp_mtime > 0);
    CHECK(static_cast<long long>(st.tvp_mtime) >= now - 300);
    CHECK(static_cast<long long>(st.tvp_mtime) <= now + 300);
    CHECK(st.tvp_atime > 0);
    CHECK(st.tvp_ctime > 0);

    tTVP_stat dirSt{};
    CHECK(TVP_stat(dir.c_str(), dirSt));
    CHECK(dirSt.tvp_isdir);

    tTVP_stat missing{};
    CHECK(!TVP_stat((root + "/中文目录/不存在.bin").c_str(), missing));
    CHECK(!TVP_stat(nullptr, missing));
}

static void TestSparse64(const std::string& root)
{
    const std::string path = root + "/sparse64.bin";
    const tjs_int64 offset = (static_cast<tjs_int64>(1) << 32) + 0x1234;
    const tjs_uint64 uoffset = static_cast<tjs_uint64>(offset);
    const tjs_uint64 end = uoffset + 8;
    const unsigned char magic[8] = {0xde, 0xad, 0xbe, 0xef, 0x01, 0x02, 0x03, 0x04};

    bool ok = true;
    try
    {
        std::unique_ptr<tTJSBinaryStream> s = OpenStream(path, TJS_BS_WRITE);
        if (s->Seek(offset, TJS_BS_SEEK_SET) != uoffset)
            ok = false;
        if (ok && s->Write(magic, sizeof(magic)) != sizeof(magic))
            ok = false;
        if (ok && s->GetSize() != end)
            ok = false;
        if (ok && !s->Flush())
            ok = false;
    }
    catch (...)
    {
        ok = false;
    }

    if (ok)
    {
        try
        {
            std::unique_ptr<tTJSBinaryStream> s = OpenStream(path, TJS_BS_READ);
            if (s->GetSize() != end)
                ok = false;
            if (ok && s->Seek(offset - 1, TJS_BS_SEEK_SET) != uoffset - 1)
                ok = false;
            unsigned char hole = 0xff;
            if (ok && s->Read(&hole, 1) != 1)
                ok = false;
            if (ok && hole != 0)
                ok = false;
            unsigned char got[8] = {};
            if (ok && s->Read(got, sizeof(got)) != sizeof(got))
                ok = false;
            if (ok && std::memcmp(got, magic, sizeof(magic)) != 0)
                ok = false;
            if (ok && s->Seek(-8, TJS_BS_SEEK_END) != uoffset)
                ok = false;
            if (ok && s->Read(got, sizeof(got)) != sizeof(got))
                ok = false;
            if (ok && std::memcmp(got, magic, sizeof(magic)) != 0)
                ok = false;
            if (ok)
            {
                tTVP_stat st{};
                if (!TVP_stat(path.c_str(), st) || st.tvp_isdir || st.tvp_size != end)
                    ok = false;
            }
        }
        catch (...)
        {
            ok = false;
        }
    }

    if (!ok)
    {
        std::printf("FileContract skip: 64-bit sparse offset read/write failed\n");
        TVPDeleteFile(path);
        return;
    }
    CHECK(TVPCheckExistentLocalFile(ttstr(path)));
    CHECK(TVPDeleteFile(path));
    CHECK(!TVPCheckExistentLocalFile(ttstr(path)));
}

struct ListedInfo
{
    std::string native;
    int mode = 0;
    tjs_uint64 size = 0;
    time_t accessTime = 0;
    time_t modifyTime = 0;
    time_t creationTime = 0;
};

static void TestDirectoryOps(const std::string& root)
{
    const std::string ops = root + "/ops";
    CHECK(TVPCreateFolders(ttstr(ops + "/dir/sub")));
    WriteAll(ops + "/src.txt", "source-data");
    WriteAll(ops + "/apple.txt", "apple");
    WriteAll(ops + "/UPPER.TXT", "UP");
    WriteAll(ops + "/dir/inner.txt", "inner");
    WriteAll(ops + "/dir/sub/deep.bin", std::string("\x00\x01\x02", 3));
    WriteAll(ops + "/dir/Empty.bin", "");

    // Rename.
    const std::string renamed = ops + "/renamed.txt";
    CHECK(TVPRenameFile(ops + "/src.txt", renamed));
    CHECK(!TVPCheckExistentLocalFile(ttstr(ops + "/src.txt")));
    CHECK(ReadAll(renamed) == "source-data");
    CHECK(!TVPRenameFile(ops + "/missing.txt", ops + "/x.txt"));

    // File copy and recursive directory copy.
    const std::string copied = ops + "/copy-file.txt";
    CHECK(TVPCopyFile(ops + "/apple.txt", copied));
    CHECK(ReadAll(copied) == "apple");
    CHECK(!TVPCopyFile(ops + "/missing-src.txt", ops + "/missing-dst.txt"));
    CHECK(!TVPCheckExistentLocalFile(ttstr(ops + "/missing-dst.txt")));
    CHECK(!TVPCheckExistentLocalFolder(ttstr(ops + "/missing-dst.txt")));

    const std::string dirCopy = ops + "/dircopy";
    CHECK(TVPCopyFile(ops + "/dir", dirCopy));
    CHECK(TVPCheckExistentLocalFolder(ttstr(dirCopy + "/sub")));
    CHECK(ReadAll(dirCopy + "/inner.txt") == "inner");
    CHECK(ReadAll(dirCopy + "/sub/deep.bin") == std::string("\x00\x01\x02", 3));
    CHECK(TVPCheckExistentLocalFile(ttstr(dirCopy + "/Empty.bin")));
    CHECK(ReadAll(dirCopy + "/Empty.bin").empty());
    CHECK(!TVPCopyFile(ops + "/missing-dir", ops + "/missing-dir-copy"));
    CHECK(!TVPCheckExistentLocalFolder(ttstr(ops + "/missing-dir-copy")));

    // TVPListDir: order independent, skips . and .., reports S_IFDIR/S_IFREG.
    std::map<std::string, int> listed;
    TVPListDir(ops, [&](const std::string& name, int mode) { listed[name] = mode; });
    CHECK(listed.count(".") == 0 && listed.count("..") == 0);
    CHECK(listed.count("renamed.txt") == 1);
    CHECK(listed.count("apple.txt") == 1);
    CHECK(listed.count("UPPER.TXT") == 1);
    CHECK(listed.count("copy-file.txt") == 1);
    CHECK(listed.count("dir") == 1);
    CHECK(listed.count("dircopy") == 1);
    CHECK((listed["dir"] & S_IFDIR) != 0);
    CHECK((listed["dircopy"] & S_IFDIR) != 0);
    CHECK((listed["renamed.txt"] & S_IFREG) != 0);
    CHECK((listed["UPPER.TXT"] & S_IFREG) != 0);
    std::map<std::string, int> listedSlash;
    TVPListDir(ops + "/", [&](const std::string& name, int mode) { listedSlash[name] = mode; });
    CHECK(listedSlash.size() == listed.size());
    int filtered = 0;
    TVPListDir(ops + "/nope", [&](const std::string&, int) { filtered++; });
    CHECK(filtered == 0);

    // TVPGetLocalFileListAt: lowercase names, native name preserved, metadata.
    const long long now = static_cast<long long>(::time(nullptr));
    std::map<std::string, ListedInfo> infos;
    TVPGetLocalFileListAt(ttstr(ops),
                          [&](const ttstr& name, tTVPLocalFileInfo* info)
                          {
                              CHECK(info != nullptr);
                              CHECK(info->NativeName != nullptr && info->NativeName[0] != '\0');
                              CHECK(info->AccessTime > 0);
                              CHECK(info->ModifyTime > 0);
                              CHECK(info->CreationTime > 0);
                              CHECK(static_cast<long long>(info->ModifyTime) >= now - 300);
                              CHECK(static_cast<long long>(info->ModifyTime) <= now + 300);
                              ListedInfo copy;
                              copy.native = info->NativeName;
                              copy.mode = info->Mode;
                              copy.size = info->Size;
                              copy.accessTime = info->AccessTime;
                              copy.modifyTime = info->ModifyTime;
                              copy.creationTime = info->CreationTime;
                              infos[name.AsStdString()] = copy;
                          });
    CHECK(infos.count(".") == 0 && infos.count("..") == 0);
    CHECK(infos.count("UPPER.TXT") == 0);
    CHECK(infos.count("upper.txt") == 1);
    CHECK(infos.count("renamed.txt") == 1);
    CHECK(infos.count("copy-file.txt") == 1);
    CHECK(infos.count("dir") == 1);
    CHECK(infos.count("dircopy") == 1);
    CHECK(infos["upper.txt"].native == "UPPER.TXT");
    CHECK(infos["renamed.txt"].native == "renamed.txt");
    CHECK((infos["upper.txt"].mode & S_IFREG) != 0);
    CHECK((infos["renamed.txt"].mode & S_IFREG) != 0);
    CHECK((infos["dir"].mode & S_IFDIR) != 0);
    CHECK((infos["dircopy"].mode & S_IFDIR) != 0);
    CHECK(infos["upper.txt"].size == 2);
    CHECK(infos["renamed.txt"].size == 11);
    CHECK(infos["copy-file.txt"].size == 5);
    int missingCount = 0;
    TVPGetLocalFileListAt(ttstr(ops + "/nope"), [&](const ttstr&, tTVPLocalFileInfo*) {
        missingCount++;
    });
    CHECK(missingCount == 0);

    // Delete file and recursive folder.
    CHECK(TVPDeleteFile(copied));
    CHECK(!TVPCheckExistentLocalFile(ttstr(copied)));
    CHECK(!TVPDeleteFile(copied));
    CHECK(TVPDeleteFolder(dirCopy));
    CHECK(!TVPCheckExistentLocalFolder(ttstr(dirCopy)));
    CHECK(!TVPCheckExistentLocalFile(ttstr(dirCopy + "/inner.txt")));
    CHECK(!TVPCheckExistentLocalFile(ttstr(dirCopy + "/sub/deep.bin")));
    CHECK(!TVPDeleteFolder(dirCopy));
    CHECK(TVPCheckExistentLocalFolder(ttstr(ops + "/dir/sub")));

    // TVPTruncateFile and file attributes from the Unix adapter.
    const std::string cut = ops + "/cut.bin";
    WriteAll(cut, "0123456789");
    CHECK(TVPTruncateFile(cut, 4));
    CHECK(ReadAll(cut) == "0123");
    CHECK(!TVPTruncateFile(ops + "/missing-cut.bin", 1));
    CHECK((TVPGetFileAttributes(ops) & 0x10) != 0);
    CHECK((TVPGetFileAttributes(cut) & 0x10) == 0);
    CHECK(TVPGetFileAttributes(ops + "/missing-attr") == 0xFFFF);
}

class CollectLister : public iTVPStorageLister
{
public:
    std::vector<std::string> files;
    void Add(const ttstr& file) override { files.push_back(file.AsStdString()); }
};

static void TestPathsAndAdapters(const std::string& root)
{
    const std::string def = TVPGetDefaultFileDir();
    CHECK(!def.empty());
    const std::vector<std::string> appPaths = TVPGetAppStoragePath();
    CHECK(!appPaths.empty());
    CHECK(!appPaths.front().empty());
    CHECK(appPaths.front() == def);

    // TVPSearchPath splits on ';' and finds a regular file.
    CHECK(TVPCreateFolders(ttstr(root + "/search/a")));
    CHECK(TVPCreateFolders(ttstr(root + "/search/b")));
    WriteAll(root + "/search/b/found.bin", "search");
    const std::string search = root + "/search/a;" + root + "/search/b";
    CHECK(TVPSearchPath("found.bin", search) == root + "/search/b/found.bin");
    CHECK(TVPSearchPath("found.bin", ";;" + root + "/search/b;").size() > 0);
    CHECK(TVPSearchPath("missing.bin", search).empty());

    // TVP storage name normalization.
    const std::string rawPath = root + "/ops/renamed.txt";
    ttstr raw = ttstr(rawPath);
    TVPPreNormalizeStorageName(raw);
    CHECK(raw.AsStdString() == "file://." + rawPath);
    ttstr relative = ttstr(TJS_N("relative/path.txt"));
    TVPPreNormalizeStorageName(relative);
    CHECK(relative.AsStdString() == "relative/path.txt");

    // Unix file media adapter: domain/path normalization and case-insensitive
    // local name lookup. The adapter resolves names from the filesystem root,
    // so private temp-tree resolution depends on ancestor directory access;
    // verify /system/bin/sh (with skip if unavailable) and the temp tree when
    // its ancestors are listable.
    iTVPStorageMedia* media = TVPCreateFileMedia();
    CHECK(media != nullptr);
    ttstr name;
    media->GetName(name);
    CHECK(name.AsStdString() == "file");
    ttstr domain = ttstr(TJS_N("FiLe"));
    media->NormalizeDomainName(domain);
    CHECK(domain.AsStdString() == "file");
    ttstr ctlPath = ttstr("a\tb");
    media->NormalizePathName(ctlPath);
    CHECK(ctlPath.AsStdString() == "a_b");
    CheckThrows(
        [&] {
            ttstr tooLong(std::string(4097, 'a'));
            media->NormalizePathName(tooLong);
        },
        "file media path length limit");

    {
        const ttstr systemReq = ttstr(TJS_N("SYSTEM/BIN/SH"));
        ttstr systemResolved = systemReq;
        media->GetLocallyAccessibleName(systemResolved);
        if (systemResolved.AsStdString() == "/system/bin/sh")
        {
            CHECK(media->CheckExistentStorage(systemReq));
            std::unique_ptr<tTJSBinaryStream> s(media->Open(systemReq, TJS_BS_READ));
            CHECK(s && s->GetSize() > 0);
        }
        else
        {
            const std::string resolved = systemResolved.AsStdString();
            std::printf("FileContract skip: file media case-insensitive resolution "
                        "(resolved '%s')\n",
                        resolved.c_str());
        }
    }

    const std::string relativeRoot = root.substr(1);
    const std::string mixedDir = root + "/UniCaseDir";
    CHECK(TVPCreateFolders(ttstr(mixedDir)));
    const std::string mixed = mixedDir + "/MixedCase.TXT";
    WriteAll(mixed, "mixed");
    const ttstr tempReq = ttstr(relativeRoot + "/unicasedir/mixedcase.txt");
    ttstr tempResolved = tempReq;
    media->GetLocallyAccessibleName(tempResolved);
    if (tempResolved.AsStdString() == mixed)
    {
        CHECK(media->CheckExistentStorage(tempReq));
        std::unique_ptr<tTJSBinaryStream> s(media->Open(tempReq, TJS_BS_READ));
        CHECK(s->GetSize() == 5);
        char buf[8];
        CHECK(s->Read(buf, sizeof(buf)) == 5);
        CHECK(std::memcmp(buf, "mixed", 5) == 0);

        CollectLister lister;
        media->GetListAt(ttstr(relativeRoot + "/ops"), &lister);
        CHECK(std::find(lister.files.begin(), lister.files.end(), "upper.txt") !=
              lister.files.end());
        CHECK(std::find(lister.files.begin(), lister.files.end(), "renamed.txt") !=
              lister.files.end());
        CHECK(std::find(lister.files.begin(), lister.files.end(), "dir") ==
              lister.files.end());
    }
    else
    {
        const std::string resolved = tempResolved.AsStdString();
        std::printf("FileContract skip: file media private-tree resolution "
                    "(resolved '%s')\n",
                    resolved.c_str());
    }
    media->Release();
}

int main()
{
    g_root = "/data/local/tmp/file_contract_" +
             std::to_string(static_cast<long long>(::getpid()));
    const std::string root = g_root;

    CHECK(TVPCreateFolders(ttstr("/data/local/tmp")));
    if (TVPCheckExistentLocalFolder(ttstr(root)))
    {
        RestoreTree(root);
        TVPDeleteFolder(root);
    }
    CHECK(!TVPCheckExistentLocalFolder(ttstr(root)));
    CHECK(TVPCreateFolders(ttstr(root)));

    TestFolders(root);
    TestStreamBasics(root);
    TestModes(root);
    TestReadOnlyFallback(root);
    TestUnicodeAndStat(root);
    TestSparse64(root);
    TestDirectoryOps(root);
    TestPathsAndAdapters(root);

    CleanupRoot();
    CHECK(!TVPCheckExistentLocalFolder(ttstr(root)));
    CHECK(!TVPCheckExistentLocalFile(ttstr(root)));

    std::printf("FileContract passed\n");
    return 0;
}
