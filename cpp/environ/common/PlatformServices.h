#pragma once

#include <android/log.h>
#include <cstdarg>

namespace krkrsdl3
{
namespace native
{
// Unified logcat tag shared by the SDL (A/B) and standalone native (C) hosts.
inline constexpr const char* kLogTag = "KRSDL3";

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
} // namespace krkrsdl3

// Optional host UI hook used by TVPOpenPatchLibUrl. The weak default in
// PlatformLog.cpp fails explicitly when no host is available; the standalone
// Android native host (native_jni.cpp) overrides it to launch ACTION_VIEW on
// the currently attached Activity.
extern "C" bool kr_platform_open_url(const char* url);
