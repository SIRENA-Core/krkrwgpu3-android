#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformView.h"
#include "cpu_types.h"
#include "native_utils.h"

#include "RenderManager.h"
#include "TVPDebug.h"
#include "TVPEvent.h"

#include <sys/system_properties.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

//---------------------------------------------------------------------------
void TVPExitApplication(int code)
{
    // clear some static data for memory leak detect
    TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_MAX);
    if (!TVPIsSoftwareRenderManager())
        iTVPTexture2D::RecycleProcess();
    // Android 上不要用 exit()：它会在 Activity 仍在销毁（surface 拆除、HWUI RenderThread
    // 仍在线）时运行全局/静态析构，销毁某个仍被 RenderThread 加锁的共享 mutex，触发
    // "FORTIFY: pthread_mutex_lock called on a destroyed mutex" -> SIGABRT（hwuiTask1）。
    // 用 _exit() 立即终止、跳过全局析构，避免与渲染线程的销毁竞态。
    _exit(code);
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
#if defined(__GNUC__) || defined(__clang__)
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif
#endif
static tjs_uint32 TVPCPUType = 0;
static tjs_uint32 TVPCPUFeatures = 0;
static char TVPCPUVendor[16] = {};
static char TVPCPUName[64] = {};
static bool TVPCPUChecked = false;
//---------------------------------------------------------------------------
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#define TVP_CPU_ARCH_X86
#endif
#ifdef TVP_CPU_ARCH_X86
static void TVPGetCPUId(int leaf, int subleaf, unsigned int regs[4])
{
#if defined(_MSC_VER) || defined(_MSC_EXTENSIONS)
    __cpuidex((int*)regs, leaf, subleaf);
#elif defined(__GNUC__) || defined(__clang__)
    unsigned int eax, ebx, ecx, edx;
    __cpuid_count(leaf, subleaf, eax, ebx, ecx, edx);
    regs[0] = eax;
    regs[1] = ebx;
    regs[2] = ecx;
    regs[3] = edx;
#endif
}
#endif
static void TVPDetectVendorAndBrand()
{
#ifdef TVP_CPU_ARCH_X86
    unsigned int regs[4] = {};

    // vendor
    TVPGetCPUId(0, 0, regs);
    memcpy(TVPCPUVendor + 0, &regs[1], 4);
    memcpy(TVPCPUVendor + 4, &regs[3], 4);
    memcpy(TVPCPUVendor + 8, &regs[2], 4);
    TVPCPUVendor[12] = '\0';

    // brand
    for (int leaf = 0x80000002; leaf <= 0x80000004; leaf++)
    {
        TVPGetCPUId(leaf, 0, regs);
        memcpy(TVPCPUName + (leaf - 0x80000002) * 16, regs, 16);
    }
    TVPCPUName[63] = '\0';
    // trim
    for (int i = 63; i >= 0; i--)
    {
        if (TVPCPUName[i] == ' ')
            TVPCPUName[i] = '\0';
        else if (TVPCPUName[i])
            break;
    }

    // vendor constant
    if (std::strcmp(TVPCPUVendor, "GenuineIntel") == 0)
        TVPCPUType |= TVP_CPU_IS_INTEL;
    else if (std::strcmp(TVPCPUVendor, "AuthenticAMD") == 0)
        TVPCPUType |= TVP_CPU_IS_AMD;
    else
        TVPCPUType |= TVP_CPU_IS_UNKNOWN;

    // CPU family
    TVPGetCPUId(1, 0, regs);
    unsigned int family = (regs[0] >> 8) & 0x0f;
    if (family == 0x0f)
        family = ((regs[0] >> 20) & 0xff) + 0x0f;
    TVPCPUType |= (family << 8);

#if defined(_M_X64) || defined(__x86_64__)
    TVPCPUType |= TVP_CPU_FAMILY_X64;
#else
    TVPCPUType |= TVP_CPU_FAMILY_X86;
#endif
#else
    // ARM
    TVPCPUType |= TVP_CPU_FAMILY_ARM;
#if defined(__aarch64__) || defined(_M_ARM64)
    std::strcpy(TVPCPUVendor, "ARM64");
#else
    std::strcpy(TVPCPUVendor, "ARM");
#endif
    std::strcpy(TVPCPUName, TVPCPUVendor);
    // Try to get detailed CPU name from /proc/cpuinfo (Linux/Android)
    FILE* fp = fopen("/proc/cpuinfo", "r");
    if (fp)
    {
        char line[256];
        const char* keys[] = {"Hardware", "model name", "Processor"};
        while (fgets(line, sizeof(line), fp))
        {
            for (int k = 0; k < 3; k++)
            {
                size_t klen = std::strlen(keys[k]);
                if (std::strncmp(line, keys[k], klen) == 0 && line[klen] == ':')
                {
                    const char* val = line + klen + 1;
                    while (*val == ' ' || *val == '\t')
                        val++;
                    char* end = TVPCPUName + std::strlen(TVPCPUName);
                    if (end < TVPCPUName + 60)
                        *end++ = ' ';
                    std::strncpy(end, val, TVPCPUName + 63 - end);
                    TVPCPUName[63] = '\0';
                    size_t nlen = std::strlen(TVPCPUName);
                    while (nlen > 0 &&
                           (TVPCPUName[nlen - 1] == '\n' || TVPCPUName[nlen - 1] == '\r'))
                        TVPCPUName[--nlen] = '\0';
                    break;
                }
            }
        }
        fclose(fp);
    }
#endif
}
//---------------------------------------------------------------------------
static int TVPGetLogicalCpuCores()
{
    unsigned int count = std::thread::hardware_concurrency();
    if (count == 0)
    {
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
        if (online > 0)
            count = static_cast<unsigned int>(online);
    }
    return count > 0 ? static_cast<int>(count) : 1;
}
//---------------------------------------------------------------------------
static unsigned long TVPGetSystemRamMB()
{
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || pageSize <= 0)
        return 0;
    const uint64_t bytes = static_cast<uint64_t>(pages) * static_cast<uint64_t>(pageSize);
    return static_cast<unsigned long>(bytes / (1024ull * 1024ull));
}
//---------------------------------------------------------------------------
void TVPDetectCPU()
{
    if (TVPCPUChecked)
        return;
    TVPCPUChecked = true;

    TVPDetectVendorAndBrand();

#ifdef TVP_CPU_ARCH_X86
    {
        unsigned int regs[4] = {};
        TVPGetCPUId(1, 0, regs);
        const unsigned int ecx = regs[2];
        const unsigned int edx = regs[3];
        if (edx & (1u << 23))
            TVPCPUFeatures |= TVP_CPU_HAS_MMX;
        if (edx & (1u << 25))
            TVPCPUFeatures |= TVP_CPU_HAS_SSE;
        if (edx & (1u << 26))
            TVPCPUFeatures |= TVP_CPU_HAS_SSE2;
        if (ecx & (1u << 0))
            TVPCPUFeatures |= TVP_CPU_HAS_SSE3;
        if (ecx & (1u << 19))
            TVPCPUFeatures |= TVP_CPU_HAS_SSE41;
        if (ecx & (1u << 20))
            TVPCPUFeatures |= TVP_CPU_HAS_SSE42;
        if (ecx & (1u << 28))
            TVPCPUFeatures |= TVP_CPU_HAS_AVX;
        TVPGetCPUId(7, 0, regs);
        if (regs[1] & (1u << 5))
            TVPCPUFeatures |= TVP_CPU_HAS_AVX2;
    }
#else
#if defined(__aarch64__) || defined(_M_ARM64) || defined(__ARM_NEON) || defined(__ARM_NEON__)
    TVPCPUFeatures |= TVP_CPU_HAS_NEON;
#endif
#endif

    TVPCPUFeatures |= TVP_CPU_HAS_FPU;
    TVPCPUFeatures |= TVP_CPU_HAS_CMOV;
    TVPCPUFeatures |= TVP_CPU_HAS_TSC;

    TVPCPUType = (TVPCPUType & ~TVP_CPU_FEATURE_MASK) | (TVPCPUFeatures & TVP_CPU_FEATURE_MASK);

    ttstr log(TJS_N("CPU Vendor: "));
    log += ttstr(TVPCPUVendor);
    if (TVPCPUName[0])
        log += TJS_N(" / ") + ttstr(TVPCPUName);
    TVPAddImportantLog(log);
    log = TJS_N("CPU cores: ") + ttstr(TVPGetLogicalCpuCores());
    TVPAddImportantLog(log);
    log = TJS_N("CPU RAM: ") + ttstr(static_cast<int>(TVPGetSystemRamMB() / 1024)) + TJS_N("GB");
    TVPAddImportantLog(log);

    log = TJS_N("CPU features:");
#define LOG_FLAG(f, n) \
    if (TVPCPUFeatures & f) \
    log += TJS_N(" ") TJS_N(n)
    LOG_FLAG(TVP_CPU_HAS_MMX, "MMX");
    LOG_FLAG(TVP_CPU_HAS_SSE, "SSE");
    LOG_FLAG(TVP_CPU_HAS_SSE2, "SSE2");
    LOG_FLAG(TVP_CPU_HAS_SSE3, "SSE3");
    LOG_FLAG(TVP_CPU_HAS_SSE41, "SSE4.1");
    LOG_FLAG(TVP_CPU_HAS_SSE42, "SSE4.2");
    LOG_FLAG(TVP_CPU_HAS_AVX, "AVX");
    LOG_FLAG(TVP_CPU_HAS_AVX2, "AVX2");
    LOG_FLAG(TVP_CPU_HAS_NEON, "NEON");
    LOG_FLAG(TVP_CPU_HAS_FPU, "FPU");
    LOG_FLAG(TVP_CPU_HAS_CMOV, "CMOV");
    LOG_FLAG(TVP_CPU_HAS_TSC, "TSC");
#undef LOG_FLAG
    TVPAddImportantLog(log);
}
tjs_uint32 TVPGetCPUType()
{
    TVPDetectCPU();
    return TVPCPUType;
}

tjs_int TVPGetProcessorNum(void)
{
    static tjs_int processor_num = 0;
    if (!processor_num)
    {
        processor_num = TVPGetLogicalCpuCores();
        tjs_char tmp[34];
        TVPAddLog(ttstr(TJS_N("Detected CPU core(s): ")) + TJS_tTVInt_to_str(processor_num, tmp));
    }
    return processor_num;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// Screen size: native host reports the current Surface/window size
//---------------------------------------------------------------------------
static int TVPWindowWidth()
{
    int w = 0;
    int h = 0;
    TVPGetWindowSize(&w, &h);
    return w > 0 ? w : 1280;
}

static int TVPWindowHeight()
{
    int w = 0;
    int h = 0;
    TVPGetWindowSize(&w, &h);
    return h > 0 ? h : 720;
}

int tTVPScreen::GetWidth()
{
    return TVPWindowWidth();
}

int tTVPScreen::GetHeight()
{
    return TVPWindowHeight();
}

int tTVPScreen::GetDesktopLeft()
{
    return 0;
}

int tTVPScreen::GetDesktopTop()
{
    return 0;
}

int tTVPScreen::GetDesktopWidth()
{
    return tTVPScreen::GetWidth();
}

int tTVPScreen::GetDesktopHeight()
{
    return tTVPScreen::GetHeight();
}

//---------------------------------------------------------------------------
// Logging / platform / locale / ticks
//---------------------------------------------------------------------------
void TVPConsoleLog(const tjs_char* format, ...)
{
    if (!format)
        return;

    char stackBuffer[2048];
    va_list args;
    va_start(args, format);
    const int written = vsnprintf(stackBuffer, sizeof(stackBuffer), format, args);
    va_end(args);
    if (written < 0)
        return;

    if (static_cast<size_t>(written) < sizeof(stackBuffer))
    {
        krkrsdl3::native::LogRaw(ANDROID_LOG_INFO, stackBuffer);
        return;
    }

    std::vector<char> buffer(static_cast<size_t>(written) + 1);
    va_start(args, format);
    vsnprintf(buffer.data(), buffer.size(), format, args);
    va_end(args);
    krkrsdl3::native::LogRaw(ANDROID_LOG_INFO, buffer.data());
}

ttstr TVPGetPlatformName()
{
    return ttstr(TJS_N("Android"));
}

std::string TVPGetCurrentLanguage()
{
    char value[PROP_VALUE_MAX] = {};
    int length = __system_property_get("persist.sys.locale", value);
    if (length <= 0)
        length = __system_property_get("ro.product.locale", value);
    if (length <= 0)
        return "en_US";

    std::string locale(value, static_cast<size_t>(length));
    while (!locale.empty() &&
           (locale.back() == ' ' || locale.back() == '\t' || locale.back() == '\r' ||
            locale.back() == '\n'))
        locale.pop_back();

    std::vector<std::string> parts;
    std::string current;
    for (char ch : locale)
    {
        if (ch == '-' || ch == '_')
        {
            if (!current.empty())
                parts.push_back(current);
            current.clear();
        }
        else
        {
            current.push_back(ch);
        }
    }
    if (!current.empty())
        parts.push_back(current);
    if (parts.empty())
        return "en_US";

    std::string result = parts.front();
    if (parts.size() > 1)
        result += "_" + parts.back();
    else
        result += "_ANY";
    return result;
}

void TVPOpenPatchLibUrl()
{
    krkrsdl3::native::LogInfo("Open patch library URL is not available in the native host");
}

tjs_uint64 TVPGetRoughTickCount()
{
    using clock = std::chrono::steady_clock;
    static const clock::time_point start = clock::now();
    const auto elapsed = clock::now() - start;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    return ms > 0 ? static_cast<tjs_uint64>(ms) : 0;
}
