#include "native_utils.h"

#include "tjsCommHead.h"

#include "PlatformFile.h"

#include <sys/stat.h>

namespace krkrsdl3
{
namespace native
{
void LogRaw(int priority, const char* message)
{
    if (!message)
        return;
    __android_log_write(priority, kLogTag, message);
}

void LogV(int priority, const char* format, va_list args)
{
    if (!format)
        return;
    __android_log_vprint(priority, kLogTag, format, args);
}

void LogInfo(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    LogV(ANDROID_LOG_INFO, format, args);
    va_end(args);
}

void LogWarn(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    LogV(ANDROID_LOG_WARN, format, args);
    va_end(args);
}

void LogError(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    LogV(ANDROID_LOG_ERROR, format, args);
    va_end(args);
}
} // namespace native
} // namespace krkrsdl3

bool TVP_stat(const char* name, tTVP_stat& s)
{
    if (!name)
        return false;

    struct stat st;
    if (::stat(name, &st) != 0)
        return false;

    s.tvp_isdir = S_ISDIR(st.st_mode);
    s.tvp_size = static_cast<uint64_t>(st.st_size);
    s.tvp_atime = static_cast<uint64_t>(st.st_atim.tv_sec);
    s.tvp_mtime = static_cast<uint64_t>(st.st_mtim.tv_sec);
    s.tvp_ctime = static_cast<uint64_t>(st.st_ctim.tv_sec);

    return true;
}
