#pragma once

#ifdef __ANDROID__
#include <android/log.h>
#else
enum
{
    ANDROID_LOG_UNKNOWN = 0,
    ANDROID_LOG_DEFAULT,
    ANDROID_LOG_VERBOSE,
    ANDROID_LOG_DEBUG,
    ANDROID_LOG_INFO,
    ANDROID_LOG_WARN,
    ANDROID_LOG_ERROR,
    ANDROID_LOG_FATAL,
    ANDROID_LOG_SILENT
};
#endif
#include <cstdarg>

namespace krkrwgpu3
{
namespace native
{
// Unified logcat tag shared by the SDL (A/B) and standalone native (C) hosts.
inline constexpr const char* kLogTag = "KRKRWGPU3";

#if defined(__GNUC__) || defined(__clang__)
#define KR_PLATFORM_PRINTF_FORMAT(fmt_index, arg_index) \
    __attribute__((format(printf, fmt_index, arg_index)))
#else
#define KR_PLATFORM_PRINTF_FORMAT(fmt_index, arg_index)
#endif

void LogRaw(int priority, const char* message);
void LogV(int priority, const char* format, va_list args);
void LogInfo(const char* format, ...) KR_PLATFORM_PRINTF_FORMAT(1, 2);
void LogWarn(const char* format, ...) KR_PLATFORM_PRINTF_FORMAT(1, 2);
void LogError(const char* format, ...) KR_PLATFORM_PRINTF_FORMAT(1, 2);

#undef KR_PLATFORM_PRINTF_FORMAT
} // namespace native
} // namespace krkrwgpu3

// Optional host UI hook used by TVPOpenPatchLibUrl. The weak default in
// PlatformLog.cpp fails explicitly when no host is available; the standalone
// Android native host (native_jni.cpp) overrides it to launch ACTION_VIEW on
// the currently attached Activity.
extern "C" bool kr_platform_open_url(const char* url);
