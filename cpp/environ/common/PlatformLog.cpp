#include "PlatformServices.h"

#include "tjsCommHead.h"
#include "Platform.h"

#include <cstdio>
#include <vector>

namespace krkrwgpu3
{
namespace native
{
void LogRaw(int priority, const char* message)
{
    if (!message)
        return;
#ifdef __ANDROID__
    __android_log_write(priority, kLogTag, message);
#else
    (void)priority;
    std::fprintf(stderr, "[KRKRWGPU3] %s\n", message);
    std::fflush(stderr);
#endif
}

void LogV(int priority, const char* format, va_list args)
{
    if (!format)
        return;
#ifdef __ANDROID__
    __android_log_vprint(priority, kLogTag, format, args);
#else
    (void)priority;
    std::fprintf(stderr, "[KRKRWGPU3] ");
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    std::fflush(stderr);
#endif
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
} // namespace krkrwgpu3

// Weak default: without a host adapter there is no Activity to receive the
// URL. A/B builds keep this fallback; the standalone native host overrides it
// with a JNI implementation in android/native/native_jni.cpp.
extern "C" {
#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak))
#endif
bool kr_platform_open_url(const char* url)
{
    (void)url;
    return false;
}
}

void TVPConsoleLog(const tjs_char* format, ...)
{
    if (!format)
        return;

    // Printf-style formatting into a stack buffer first; longer messages get
    // an exact-sized dynamic buffer so truncated output never loses UTF-8
    // text (Chinese/Japanese bytes pass through vsnprintf unchanged).
    char stackBuffer[2048];
    va_list args;
    va_start(args, format);
    const int written = vsnprintf(stackBuffer, sizeof(stackBuffer), format, args);
    va_end(args);
    if (written < 0)
        return;

    if (static_cast<size_t>(written) < sizeof(stackBuffer))
    {
        krkrwgpu3::native::LogRaw(ANDROID_LOG_INFO, stackBuffer);
        return;
    }

    std::vector<char> buffer(static_cast<size_t>(written) + 1);
    va_start(args, format);
    vsnprintf(buffer.data(), buffer.size(), format, args);
    va_end(args);
    krkrwgpu3::native::LogRaw(ANDROID_LOG_INFO, buffer.data());
}
