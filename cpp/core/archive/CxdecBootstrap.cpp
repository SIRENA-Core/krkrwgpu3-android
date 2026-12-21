#include "CxdecBootstrap.h"

#include "TVPStorage.h"
#include "TVPDebug.h"

#include <mutex>
#include <vector>

namespace CxdecBootstrap
{
namespace
{
std::mutex g_mutex;
KrCxdecScheme* g_scheme = nullptr;
std::string g_project_dir;
std::vector<KrCxdecScheme*> g_retired_schemes;
} // namespace

KrCxdecScheme* ProjectScheme()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    const std::string dir = TVPNativeProjectDir.AsStdString();
    if (dir.empty())
        return nullptr;
    if (g_scheme && g_project_dir == dir)
        return g_scheme;
    // Keep old schemes alive for archives that may still reference them; they
    // are released together in Reset().
    if (g_scheme)
        g_retired_schemes.push_back(g_scheme);
    g_scheme = nullptr;
    std::string err;
    g_scheme = Cxdec::Runtime::OpenHxv4Scheme(dir, &err);
    g_project_dir = dir;
    if (g_scheme)
        TVPAddLog(TJS_N("[cxdec] Hxv4 project scheme ready"));
    else
        TVPAddLog(ttstr(TJS_N("[cxdec] no Hxv4 project scheme: ")) + ttstr(err));
    return g_scheme;
}

bool GetStartupTjs(const uint8_t** data, size_t* len)
{
    KrCxdecScheme* scheme = ProjectScheme();
    if (!scheme)
        return false;
    size_t size = 0;
    const uint8_t* ptr = Cxdec::Runtime::StartupTjs(scheme, &size);
    if (!ptr || size == 0)
        return false;
    if (data)
        *data = ptr;
    if (len)
        *len = size;
    return true;
}

bool HashPath(const std::string& name, uint8_t outHash[8])
{
    KrCxdecScheme* scheme = ProjectScheme();
    return scheme && Cxdec::Runtime::HashPath(scheme, name, outHash);
}

bool HashFile(const std::string& name, uint8_t outHash[32])
{
    KrCxdecScheme* scheme = ProjectScheme();
    return scheme && Cxdec::Runtime::HashFile(scheme, name, outHash);
}

void Reset()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_scheme)
    {
        Cxdec::Runtime::FreeScheme(g_scheme);
        g_scheme = nullptr;
    }
    for (KrCxdecScheme* old : g_retired_schemes)
        Cxdec::Runtime::FreeScheme(old);
    g_retired_schemes.clear();
    g_project_dir.clear();
}
} // namespace CxdecBootstrap
