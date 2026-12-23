// Keep 64-bit file offsets on 32-bit Android ABIs as well.
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif

#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformFile.h"
#include "Random.h"
#include "TVPMsg.h"
#include "TVPStorage.h"
#include "common/PlatformServices.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <sstream>
#include <string>

static inline uint64_t st_atime_sec(const struct stat& st)
{
#ifdef __APPLE__
    return static_cast<uint64_t>(st.st_atimespec.tv_sec);
#else
    return static_cast<uint64_t>(st.st_atim.tv_sec);
#endif
}
static inline uint64_t st_mtime_sec(const struct stat& st)
{
#ifdef __APPLE__
    return static_cast<uint64_t>(st.st_mtimespec.tv_sec);
#else
    return static_cast<uint64_t>(st.st_mtim.tv_sec);
#endif
}
static inline uint64_t st_ctime_sec(const struct stat& st)
{
#ifdef __APPLE__
    return static_cast<uint64_t>(st.st_ctimespec.tv_sec);
#else
    return static_cast<uint64_t>(st.st_ctim.tv_sec);
#endif
}

#include <vector>

namespace
{
ttstr TVPLocalExtractFilePath(const ttstr& name)
{
    // this extracts given path from given name under local filename rule
    const tjs_char* p = name.c_str();
    tjs_int i = name.GetLen() - 1;
    for (; i >= 0; i--)
    {
        if (p[i] == TJS_N(':') || p[i] == TJS_N('/') || p[i] == TJS_N('\\'))
            break;
    }
    return ttstr(p, i + 1);
}

bool TVPWriteDataToFile(const ttstr& filepath, const void* data, unsigned int len)
{
    int fd = ::open(filepath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return false;

    const char* p = static_cast<const char*>(data);
    size_t remaining = len;
    bool ok = true;
    while (remaining > 0)
    {
        ssize_t written = ::write(fd, p, remaining);
        if (written < 0)
        {
            if (errno == EINTR)
                continue;
            ok = false;
            break;
        }
        if (written == 0)
        {
            ok = false;
            break;
        }
        p += written;
        remaining -= static_cast<size_t>(written);
    }
    if (::close(fd) != 0)
        ok = false;
    return ok;
}

bool TVPCopyFolder(const std::string& from, const std::string& to)
{
    if (!TVPCheckExistentLocalFolder(from))
        return false;
    if (!TVPCheckExistentLocalFolder(to) && !TVPCreateFolders(to))
    {
        return false;
    }

    bool success = true;
    TVPListDir(from,
               [&](const std::string& _name, int mask)
               {
                   if (_name == "." || _name == "..")
                       return;
                   if (!success)
                       return;
                   if (mask & S_IFREG)
                   {
                       success = TVPCopyFile(from + "/" + _name, to + "/" + _name);
                   }
                   else if (mask & S_IFDIR)
                   {
                       success = TVPCopyFolder(from + "/" + _name, to + "/" + _name);
                   }
               });
    return success;
}

bool TVPRemoveDirectory(const std::string& path)
{
    std::string dirpath = path;
    if (!dirpath.empty() && dirpath.back() != '/' && dirpath.back() != '\\')
    {
        dirpath += '/';
    }

    DIR* dir = ::opendir(dirpath.c_str());
    if (!dir)
    {
        // 无法枚举时按文件/空目录尝试直接删除，保持原目录删除语义
        return ::remove(path.c_str()) == 0;
    }

    std::vector<std::string> files;
    std::vector<std::string> dirs;
    bool ok = true;
    for (;;)
    {
        struct dirent* entry = ::readdir(dir);
        if (!entry)
            break;
        const char* fname = entry->d_name;
        if (fname[0] == '.' && (fname[1] == '\0' || (fname[1] == '.' && fname[2] == '\0')))
            continue;

        std::string fullpath = dirpath + fname;
        struct stat st;
        if (::lstat(fullpath.c_str(), &st) != 0)
        {
            ok = false;
            break;
        }
        if (S_ISDIR(st.st_mode))
            dirs.push_back(std::move(fullpath));
        else
            files.push_back(std::move(fullpath));
    }
    ::closedir(dir);
    if (!ok)
        return false;

    for (const auto& subdir : dirs)
    {
        if (!TVPRemoveDirectory(subdir))
            return false;
    }
    for (const auto& file : files)
    {
        if (::unlink(file.c_str()) != 0)
            return false;
    }
    return ::remove(path.c_str()) == 0;
}
} // namespace

//---------------------------------------------------------------------------
// tTVPLocalFileStream — defined internally, header only exposes factory
//---------------------------------------------------------------------------
class tTVPLocalFileStream : public tTJSBinaryStream
{
private:
    int Handle;
    tTVPMemoryStream* MemBuffer = nullptr;
    bool AppendMode = false;
    ttstr FileName;

public:
    tTVPLocalFileStream(const ttstr& origname, const ttstr& localname, tjs_uint32 flag);
    ~tTVPLocalFileStream();

    tjs_uint64 Seek(tjs_int64 offset, tjs_int whence);
    tjs_uint Read(void* buffer, tjs_uint read_size);
    tjs_uint Write(const void* buffer, tjs_uint write_size);
    bool Flush();
    void SetEndOfStorage();
    tjs_uint64 GetSize();
    const std::string GetFileName() { return FileName.AsStdString(); }
    void* GetHandle() const { return nullptr; }
};

tTJSBinaryStream* TVPCreateLocalFileStream(const ttstr& origname,
                                           const ttstr& localname,
                                           tjs_uint32 flag)
{
    return new tTVPLocalFileStream(origname, localname, flag);
}

//---------------------------------------------------------------------------
// tTVPLocalFileStream implementation
//---------------------------------------------------------------------------
tTVPLocalFileStream::tTVPLocalFileStream(const ttstr& origname,
                                         const ttstr& localname,
                                         tjs_uint32 flag)
  : FileName(localname),
    Handle(-1)
{
    const tjs_uint32 access = flag & TJS_BS_ACCESS_MASK;
    AppendMode = (access == TJS_BS_APPEND);
    if (access == TJS_BS_WRITE)
    {
        if (!TVPCheckExistentLocalFile(localname))
        {
            ttstr dirpath = TVPLocalExtractFilePath(localname);
            const tjs_char* p = dirpath.c_str();
            tjs_int i = dirpath.GetLen();
            if (i > 0 && (p[i - 1] == TJS_N('/') || p[i - 1] == TJS_N('\\')))
                i--;
            dirpath = dirpath.SubString(0, i);
            if (!TVPCheckExistentLocalFolder(dirpath) && !TVPCreateFolders(dirpath))
            {
                TVPThrowExceptionMessage(TVPCannotOpenStorage, origname);
            }
        }
    }

    int openFlags = -1;
    switch (access)
    {
        case TJS_BS_READ:
            openFlags = O_RDONLY;
            break;
        case TJS_BS_WRITE:
            openFlags = O_RDWR | O_CREAT | O_TRUNC;
            break;
        case TJS_BS_APPEND:
            openFlags = O_RDWR | O_CREAT | O_APPEND;
            break;
        case TJS_BS_UPDATE:
            openFlags = O_RDWR;
            break;
        default:
            break;
    }

    if (openFlags >= 0)
        Handle = ::open(localname.c_str(), openFlags, 0666);

    if (Handle < 0)
    {
        if (access == TJS_BS_APPEND || access == TJS_BS_UPDATE)
        {
            // 只读存储（例如只读挂载或受限目录）上的小文件写入：
            // 先读入内存缓冲，析构时写回，保持原有小文件回退语义。
            int readFd = ::open(localname.c_str(), O_RDONLY);
            if (readFd >= 0)
            {
                struct stat st;
                if (::fstat(readFd, &st) == 0 && st.st_size > 0 &&
                    st.st_size < 4 * 1024 * 1024)
                {
                    const tjs_uint size = static_cast<tjs_uint>(st.st_size);
                    tTVPMemoryStream* buffer = new tTVPMemoryStream();
                    buffer->SetSize(size);
                    char* dst = static_cast<char*>(buffer->GetInternalBuffer());
                    size_t total = 0;
                    bool readOk = true;
                    while (total < size)
                    {
                        ssize_t got = ::read(readFd, dst + total, size - total);
                        if (got < 0)
                        {
                            if (errno == EINTR)
                                continue;
                            readOk = false;
                            break;
                        }
                        if (got == 0)
                            break;
                        total += static_cast<size_t>(got);
                    }
                    if (readOk && total == size)
                        MemBuffer = buffer;
                    else
                        delete buffer;
                }
                ::close(readFd);
            }
            if (!MemBuffer)
                TVPThrowExceptionMessage(TVPCannotOpenStorage, origname);
        }
        else
        {
            // READ/WRITE 模式打开失败：显式抛「无法打开存储」，
            // 避免后续 Read/Write/Seek/GetSize 在无效句柄上静默返回。
            TVPThrowExceptionMessage(TVPCannotOpenStorage, origname);
        }
    }

    // push current tick as an environment noise
    uint64_t tick = TVPGetRoughTickCount();
    TVPPushEnvironNoise(&tick, sizeof(tick));
}
//---------------------------------------------------------------------------
tTVPLocalFileStream::~tTVPLocalFileStream()
{
    if (MemBuffer)
    {
        if (!TVPWriteDataToFile(FileName,
                                MemBuffer->GetInternalBuffer(),
                                static_cast<unsigned int>(MemBuffer->GetSize())))
        {
            // 析构中不抛异常（原实现 free(this) 后抛出会触发终止）；
            // 记录错误并继续释放资源，正常路径语义不变。
            krkrwgpu3::native::LogError("File Writing Error: %s", FileName.c_str());
        }
        delete MemBuffer;
        MemBuffer = nullptr;
    }
    if (Handle >= 0)
    {
        ::close(Handle);
        Handle = -1;
    }

    // push current tick as an environment noise
    uint64_t tick = TVPGetRoughTickCount();
    TVPPushEnvironNoise(&tick, sizeof(tick));
}
//---------------------------------------------------------------------------
tjs_uint64 tTVPLocalFileStream::Seek(tjs_int64 offset, tjs_int whence)
{
    if (MemBuffer)
    {
        return MemBuffer->Seek(offset, whence);
    }
    if (Handle < 0)
        return static_cast<tjs_uint64>(-1);

    int posixWhence;
    switch (whence)
    {
        case TJS_BS_SEEK_SET:
            posixWhence = SEEK_SET;
            break;
        case TJS_BS_SEEK_CUR:
            posixWhence = SEEK_CUR;
            break;
        case TJS_BS_SEEK_END:
            posixWhence = SEEK_END;
            break;
        default:
            posixWhence = SEEK_SET;
            break;
    }
    return static_cast<tjs_uint64>(::lseek(Handle, static_cast<off_t>(offset), posixWhence));
}
//---------------------------------------------------------------------------
tjs_uint tTVPLocalFileStream::Read(void* buffer, tjs_uint read_size)
{
    if (MemBuffer)
    {
        return MemBuffer->Read(buffer, read_size);
    }
    if (Handle < 0 || read_size == 0)
        return 0;

    char* dst = static_cast<char*>(buffer);
    size_t total = 0;
    while (total < read_size)
    {
        ssize_t got = ::read(Handle, dst + total, read_size - total);
        if (got < 0)
        {
            if (errno == EINTR)
                continue;
            break;
        }
        if (got == 0)
            break;
        total += static_cast<size_t>(got);
    }
    return static_cast<tjs_uint>(total);
}
//---------------------------------------------------------------------------
tjs_uint tTVPLocalFileStream::Write(const void* buffer, tjs_uint write_size)
{
    if (MemBuffer)
    {
        // Keep O_APPEND semantics for the memory fallback: writes always go
        // to the end even after seeking to another position.
        if (AppendMode)
            MemBuffer->Seek(0, TJS_BS_SEEK_END);
        return MemBuffer->Write(buffer, write_size);
    }
    if (Handle < 0 || write_size == 0)
        return 0;

    const char* src = static_cast<const char*>(buffer);
    size_t total = 0;
    while (total < write_size)
    {
        ssize_t written = ::write(Handle, src + total, write_size - total);
        if (written < 0)
        {
            if (errno == EINTR)
                continue;
            break;
        }
        if (written == 0)
            break;
        total += static_cast<size_t>(written);
    }
    return static_cast<tjs_uint>(total);
}
//---------------------------------------------------------------------------
bool tTVPLocalFileStream::Flush()
{
    if (MemBuffer)
    {
        return MemBuffer->Flush();
    }
    if (Handle < 0)
        return false;
    return ::fsync(Handle) == 0;
}
//---------------------------------------------------------------------------
void tTVPLocalFileStream::SetEndOfStorage()
{
    if (MemBuffer)
    {
        MemBuffer->SetEndOfStorage();
        return;
    }
    if (Handle < 0)
        return;

    // Truncate the storage at the current position, matching tTVPMemoryStream.
    const off_t pos = ::lseek(Handle, 0, SEEK_CUR);
    if (pos < 0 || ::ftruncate(Handle, pos) != 0)
        TVPThrowExceptionMessage(TVPWriteError);
}
//---------------------------------------------------------------------------
tjs_uint64 tTVPLocalFileStream::GetSize()
{
    if (MemBuffer)
    {
        return MemBuffer->GetSize();
    }
    if (Handle < 0)
        return 0;
    struct stat st;
    if (::fstat(Handle, &st) != 0 || st.st_size < 0)
        return 0;
    return static_cast<tjs_uint64>(st.st_size);
}
//---------------------------------------------------------------------------

std::string TVPGetDefaultFileDir()
{
    std::vector<char> buffer(4096);
    for (;;)
    {
        if (::getcwd(buffer.data(), buffer.size()))
            return std::string(buffer.data());
        if (errno != ERANGE)
            return std::string();
        buffer.resize(buffer.size() * 2);
    }
}

std::vector<std::string> TVPGetAppStoragePath()
{
    std::vector<std::string> ret;
    ret.emplace_back(TVPGetDefaultFileDir());
    return ret;
}

bool TVPCheckExistentLocalFile(const ttstr& name)
{
    if (name.IsEmpty())
        return false;

    struct stat st;
    if (::stat(name.c_str(), &st) != 0)
        return false;
    return S_ISREG(st.st_mode);
}

bool TVPCheckExistentLocalFolder(const ttstr& name)
{
    if (name.IsEmpty())
        return false;

    struct stat st;
    if (::stat(name.c_str(), &st) != 0)
        return false;
    return S_ISDIR(st.st_mode);
}

std::string TVPSearchPath(const std::string& filename, const std::string& searchpath)
{
    std::vector<std::string> paths;
    const char* envPath = std::getenv("PATH");
    std::string pathStr = searchpath.empty() ? (envPath ? envPath : "") : searchpath;
    if (pathStr.empty())
        return "";

    std::stringstream ss(pathStr);
    std::string p;
    while (std::getline(ss, p, ';'))
    {
        if (!p.empty())
            paths.push_back(p);
    }

    for (const auto& path : paths)
    {
        std::string fullpath = path;
        if (!fullpath.empty() && fullpath.back() != '/' && fullpath.back() != '\\')
        {
#ifdef _KRKRWGPU3_WINDOWS
            fullpath += '\\';
#else
            fullpath += '/';
#endif
        }
        fullpath += filename;

        struct stat st;
        if (::stat(fullpath.c_str(), &st) == 0 && S_ISREG(st.st_mode))
        {
            return fullpath;
        }
    }
    return "";
}

bool TVPDeleteFile(const std::string& filename)
{
    return ::remove(filename.c_str()) == 0;
}

bool TVPDeleteFolder(const std::string& foldername)
{
    return TVPRemoveDirectory(foldername);
}

bool TVPRenameFile(const std::string& from, const std::string& to)
{
    return ::rename(from.c_str(), to.c_str()) == 0;
}

bool TVPCopyFile(const std::string& from, const std::string& to)
{
    struct stat st;
    if (::stat(from.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
    {
        return TVPCopyFolder(from, to);
    }
    int src = ::open(from.c_str(), O_RDONLY);
    if (src < 0)
    {
        return false;
    }
    int dst = ::open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (dst < 0)
    {
        ::close(src);
        return false;
    }

    const int bufSize = 1 * 1024 * 1024;
    std::vector<char> buffer(bufSize);
    bool ok = true;
    for (;;)
    {
        ssize_t bytesRead = ::read(src, buffer.data(), buffer.size());
        if (bytesRead < 0)
        {
            if (errno == EINTR)
                continue;
            ok = false;
            break;
        }
        if (bytesRead == 0)
            break;

        const char* p = buffer.data();
        size_t remaining = static_cast<size_t>(bytesRead);
        while (remaining > 0)
        {
            ssize_t written = ::write(dst, p, remaining);
            if (written < 0)
            {
                if (errno == EINTR)
                    continue;
                ok = false;
                break;
            }
            if (written == 0)
            {
                ok = false;
                break;
            }
            p += written;
            remaining -= static_cast<size_t>(written);
        }
        if (!ok)
            break;
    }

    if (::close(src) != 0)
        ok = false;
    if (::close(dst) != 0)
        ok = false;
    return ok;
}

void TVPListDir(const std::string& folder, std::function<void(const std::string&, int)> cb)
{
    std::string dirpath = folder;
    if (!dirpath.empty() && dirpath.back() != '/' && dirpath.back() != '\\')
    {
        dirpath += '/';
    }

    DIR* dir = ::opendir(dirpath.c_str());
    if (!dir)
        return;

    try
    {
        for (;;)
        {
            struct dirent* entry = ::readdir(dir);
            if (!entry)
                break;
            const char* fname = entry->d_name;
            if (fname[0] == '.' &&
                (fname[1] == '\0' || (fname[1] == '.' && fname[2] == '\0')))
                continue;

            std::string fullpath = dirpath + fname;
            struct stat st;
            int mode = 0;
            if (::stat(fullpath.c_str(), &st) == 0)
            {
                mode = S_ISDIR(st.st_mode) ? S_IFDIR : S_IFREG;
            }
            cb(std::string(fname), mode);
        }
    }
    catch (...)
    {
        ::closedir(dir);
        throw;
    }
    ::closedir(dir);
}

void TVPGetLocalFileListAt(const ttstr& name,
                           const std::function<void(const ttstr&, tTVPLocalFileInfo*)>& cb)
{
    std::string dirpath = name.AsStdString();
    if (!dirpath.empty() && dirpath.back() != '/' && dirpath.back() != '\\')
    {
        dirpath += '/';
    }

    DIR* dir = ::opendir(dirpath.c_str());
    if (!dir)
        return;

    try
    {
        for (;;)
        {
            struct dirent* entry = ::readdir(dir);
            if (!entry)
                break;
            const char* fname = entry->d_name;
            if (fname[0] == '.' &&
                (fname[1] == '\0' || (fname[1] == '.' && fname[2] == '\0')))
                continue;

            std::string fullpath = dirpath + fname;
            struct stat st;
            if (::stat(fullpath.c_str(), &st) != 0)
                continue;

            tTVPLocalFileInfo fileinfo;
            fileinfo.NativeName = fname;
            fileinfo.Mode = S_ISDIR(st.st_mode) ? S_IFDIR : S_IFREG;
            fileinfo.Size = static_cast<tjs_uint64>(st.st_size);
            fileinfo.AccessTime = static_cast<time_t>(st_atime_sec(st));
            fileinfo.ModifyTime = static_cast<time_t>(st_mtime_sec(st));
            fileinfo.CreationTime = static_cast<time_t>(st_ctime_sec(st));

            ttstr lowerFilename(fname);
            // Lowercase the filename for case-insensitive auto-path lookup.
            // NormalizePathName lowercases all lookup keys, so stored keys must match.
            {
                tjs_char* p = lowerFilename.Independ();
                while (*p)
                {
                    if (*p >= TJS_N('A') && *p <= TJS_N('Z'))
                        *p += TJS_N('a') - TJS_N('A');
                    p++;
                }
            }

            ttstr lowered(lowerFilename.AsStdString());
            cb(lowered, &fileinfo);
        }
    }
    catch (...)
    {
        ::closedir(dir);
        throw;
    }
    ::closedir(dir);
}

bool TVPCreateFolders(const ttstr& folderttstr)
{
    std::string folder = folderttstr.AsStdString();
    if (folder.empty())
        return true;

    struct stat st;
    if (::stat(folder.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
    {
        return true;
    }

    // 递归创建父目录
    size_t pos = folder.find_last_of("/\\");
    if (pos != std::string::npos && pos > 0)
    {
        std::string parent = folder.substr(0, pos);
        // 如果是盘符（如 C:）则跳过
        if (!(parent.size() == 2 && parent[1] == ':'))
        {
            if (!TVPCreateFolders(parent))
            {
                return false;
            }
        }
    }

    if (::mkdir(folder.c_str(), 0777) == 0)
        return true;
    return errno == EEXIST && ::stat(folder.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
