#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformFile.h"
#include "PlatformServices.h"

#include <sys/stat.h>
#include <sys/system_properties.h>

#include <string>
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
    s.tvp_atime = static_cast<uint64_t>(st.st_atim.tv_sec);
    s.tvp_mtime = static_cast<uint64_t>(st.st_mtim.tv_sec);
    s.tvp_ctime = static_cast<uint64_t>(st.st_ctim.tv_sec);

    return true;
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
    static const char url[] = "https://zeas2.github.io/Kirikiroid2_patch/patch";
    if (kr_platform_open_url(url))
        return;
    krkrsdl3::native::LogError("TVPOpenPatchLibUrl: no host activity (cannot open %s)", url);
}
