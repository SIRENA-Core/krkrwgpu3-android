#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformFile.h"
#include "PlatformServices.h"

#include <sys/stat.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

#include <cstdlib>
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

bool TVP_stat(const char* name, tTVP_stat& s)
{
    if (!name)
        return false;

    struct stat st;
    if (::stat(name, &st) != 0)
        return false;

    s.tvp_isdir = S_ISDIR(st.st_mode);
    s.tvp_size = static_cast<uint64_t>(st.st_size);
    s.tvp_atime = static_cast<uint64_t>(st_atime_sec(st));
    s.tvp_mtime = static_cast<uint64_t>(st_mtime_sec(st));
    s.tvp_ctime = static_cast<uint64_t>(st_ctime_sec(st));

    return true;
}

ttstr TVPGetPlatformName()
{
#ifdef __ANDROID__
    return ttstr(TJS_N("Android"));
#elif defined(__APPLE__)
    return ttstr(TJS_N("macOS"));
#else
    return ttstr(TJS_N("Unix"));
#endif
}

std::string TVPGetCurrentLanguage()
{
    std::string locale;
#ifdef __ANDROID__
    char value[PROP_VALUE_MAX] = {};
    int length = __system_property_get("persist.sys.locale", value);
    if (length <= 0)
        length = __system_property_get("ro.product.locale", value);
    if (length > 0)
        locale.assign(value, static_cast<size_t>(length));
#else
    const char* env = std::getenv("LC_ALL");
    if (!env || !*env)
        env = std::getenv("LC_MESSAGES");
    if (!env || !*env)
        env = std::getenv("LANG");
    if (env)
        locale = env;
    const size_t dot = locale.find('.');
    if (dot != std::string::npos)
        locale.resize(dot);
    const size_t at = locale.find('@');
    if (at != std::string::npos)
        locale.resize(at);
#endif
    if (locale.empty())
        return "en_US";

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
    static const char url[] = "https://zeas2.github.io/Kirikiroid2_patch/patch";
    if (kr_platform_open_url(url))
        return;
    krkrwgpu3::native::LogError("TVPOpenPatchLibUrl: no host activity (cannot open %s)", url);
}
