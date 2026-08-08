#include "ncbind.hpp"
#include <set>

#ifdef _KRKRSDL3_ANDROID
#include <android/log.h>
#define NCBIND_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "krkrsdl3-ncbind", __VA_ARGS__)
#else
#define NCBIND_LOGI(...)
#endif

//---------------------------------------------------------------------------
// static変数の実体

// auto register 先頭ポインタ
ncbAutoRegister::ThisClassT const* ncbAutoRegister::_top[ncbAutoRegister::LINE_COUNT] =
    NCB_INNER_AUTOREGISTER_LINES_INSTANCE;

std::set<ttstr> TVPRegisteredPlugins;

std::map<ttstr, ncbAutoRegister::INTERNAL_PLUGIN_LISTS> ncbAutoRegister::_internal_plugins;

bool ncbAutoRegister::LoadModule(const ttstr& _name)
{
    ttstr name = _name.AsLowerCase();
    if (TVPRegisteredPlugins.find(name) != TVPRegisteredPlugins.end())
        return false;
    auto it = _internal_plugins.find(name);
    if (it != _internal_plugins.end())
    {
        NCBIND_LOGI("LoadModule(%s) found, lines=%d", name.AsStdString().c_str(), (int)LINE_COUNT);
        for (int line = 0; line < ncbAutoRegister::LINE_COUNT; ++line)
        {
            const std::list<ncbAutoRegister const*>& plugin_list = it->second.lists[line];
            NCBIND_LOGI("  line %d: %d items", line, (int)plugin_list.size());
            for (auto i = plugin_list.begin(); i != plugin_list.end(); ++i)
            {
                try
                {
                    NCBIND_LOGI("    Regist() line=%d", line);
                    (*i)->Regist();
                }
                catch (const std::exception& e)
                {
                    NCBIND_LOGI("    Regist() line=%d EXCEPTION: %s", line, e.what());
                }
                catch (...)
                {
                    NCBIND_LOGI("    Regist() line=%d EXCEPTION (unknown)", line);
                }
            }
        }
        TVPRegisteredPlugins.insert(name);
        return true;
    }
    NCBIND_LOGI("LoadModule(%s) NOT FOUND in _internal_plugins (size=%d)",
                name.AsStdString().c_str(), (int)_internal_plugins.size());
    return false;
}
