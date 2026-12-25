#include "ncbind/ncbind.hpp"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

#define NCB_MODULE_NAME TJS_N("getLangName.dll")

namespace
{

std::string NormalizeLanguageCode(std::string locale)
{
    while (!locale.empty() &&
           (locale.back() == ' ' || locale.back() == '\t' || locale.back() == '\r' ||
            locale.back() == '\n'))
    {
        locale.pop_back();
    }

    const size_t dot = locale.find('.');
    if (dot != std::string::npos)
        locale.resize(dot);
    const size_t at = locale.find('@');
    if (at != std::string::npos)
        locale.resize(at);

    std::string lang;
    for (char ch : locale)
    {
        if (ch == '_' || ch == '-')
            break;
        lang.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return lang;
}

std::string DetectLocaleString()
{
    const char* env = std::getenv("LC_ALL");
    if (!env || !*env)
        env = std::getenv("LC_MESSAGES");
    if (!env || !*env)
        env = std::getenv("LANG");
    if (env && *env)
        return env;

#ifdef __ANDROID__
    char value[PROP_VALUE_MAX] = {};
    int length = __system_property_get("persist.sys.locale", value);
    if (length <= 0)
        length = __system_property_get("ro.product.locale", value);
    if (length > 0)
        return std::string(value, static_cast<size_t>(length));
#endif

    return "ja_JP";
}

// Match Windows GetLocaleInfoW(..., LOCALE_SENGLANGUAGE, ...) output from getLangName.dll.
const char* MapLangCodeToEnglishName(const std::string& code)
{
    struct LangEntry
    {
        const char* code;
        const char* name;
    };
    static constexpr LangEntry kTable[] = {
        { "ja", "Japanese" },     { "jpn", "Japanese" },   { "en", "English" },
        { "eng", "English" },     { "zh", "Chinese" },     { "zho", "Chinese" },
        { "chi", "Chinese" },     { "ko", "Korean" },      { "kor", "Korean" },
        { "fr", "French" },       { "fra", "French" },     { "fre", "French" },
        { "de", "German" },       { "deu", "German" },     { "ger", "German" },
        { "es", "Spanish" },      { "spa", "Spanish" },    { "it", "Italian" },
        { "ita", "Italian" },     { "pt", "Portuguese" },  { "por", "Portuguese" },
        { "ru", "Russian" },      { "rus", "Russian" },    { "ar", "Arabic" },
        { "ara", "Arabic" },      { "th", "Thai" },        { "tha", "Thai" },
        { "vi", "Vietnamese" },   { "vie", "Vietnamese" }, { "id", "Indonesian" },
        { "ind", "Indonesian" },  { "ms", "Malay" },       { "msa", "Malay" },
        { "tr", "Turkish" },      { "tur", "Turkish" },    { "pl", "Polish" },
        { "pol", "Polish" },      { "nl", "Dutch" },       { "nld", "Dutch" },
        { "sv", "Swedish" },      { "swe", "Swedish" },    { "da", "Danish" },
        { "dan", "Danish" },      { "fi", "Finnish" },     { "fin", "Finnish" },
        { "nb", "Norwegian" },    { "nn", "Norwegian" },   { "no", "Norwegian" },
        { "cs", "Czech" },        { "ces", "Czech" },      { "hu", "Hungarian" },
        { "hun", "Hungarian" },   { "el", "Greek" },       { "ell", "Greek" },
        { "he", "Hebrew" },       { "iw", "Hebrew" },      { "uk", "Ukrainian" },
        { "ukr", "Ukrainian" },   { "ro", "Romanian" },    { "ron", "Romanian" },
        { "bg", "Bulgarian" },    { "bul", "Bulgarian" },  { "hi", "Hindi" },
        { "hin", "Hindi" },
    };

    if (code.empty() || code == "c" || code == "posix")
        return "Japanese";

    for (const LangEntry& entry : kTable)
    {
        if (code == entry.code)
            return entry.name;
    }
    return "Japanese";
}

ttstr GetEnglishLanguageName()
{
    const std::string code = NormalizeLanguageCode(DetectLocaleString());
    return ttstr(MapLangCodeToEnglishName(code));
}

tjs_error GetCurrentUILangNameCallback(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis)
{
    (void)numparams;
    (void)param;
    (void)objthis;
    if (result)
        *result = GetEnglishLanguageName();
    return TJS_S_OK;
}

tjs_error GetCurrentLocaleNameCallback(tTJSVariant* result,
                                       tjs_int numparams,
                                       tTJSVariant** param,
                                       iTJSDispatch2* objthis)
{
    (void)numparams;
    (void)param;
    (void)objthis;
    if (result)
        *result = GetEnglishLanguageName();
    return TJS_S_OK;
}

} // namespace

NCB_ATTACH_FUNCTION(getCurrentUILangName, System, GetCurrentUILangNameCallback);
NCB_ATTACH_FUNCTION(getCurrentLocaleName, System, GetCurrentLocaleNameCallback);
