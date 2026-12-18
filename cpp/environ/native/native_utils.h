#pragma once

#include <android/log.h>
#include <cstdarg>

namespace krkrsdl3
{
namespace native
{
inline constexpr const char* kLogTag = "KRNative";

#if defined(__GNUC__) || defined(__clang__)
#define KR_NATIVE_PRINTF_FORMAT(fmt_index, arg_index) \
    __attribute__((format(printf, fmt_index, arg_index)))
#else
#define KR_NATIVE_PRINTF_FORMAT(fmt_index, arg_index)
#endif

void LogRaw(int priority, const char* message);
void LogV(int priority, const char* format, va_list args);
void LogInfo(const char* format, ...) KR_NATIVE_PRINTF_FORMAT(1, 2);
void LogWarn(const char* format, ...) KR_NATIVE_PRINTF_FORMAT(1, 2);
void LogError(const char* format, ...) KR_NATIVE_PRINTF_FORMAT(1, 2);

#undef KR_NATIVE_PRINTF_FORMAT
} // namespace native
} // namespace krkrsdl3
