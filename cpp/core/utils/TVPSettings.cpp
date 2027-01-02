#include "tjsCommHead.h"
#include "TVPSettings.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

#include "WindowIntf.h"

#include "TVPSystem.h"
#include "TVPStorage.h"
#include "TVPScript.h"
#include "TVPDebug.h"
#include "TVPMsg.h"
#include "Platform.h"
#include "PlatformView.h"
#include "PlatformFile.h"

TVPGlobalSettings TVPSettings;
static bool ParseFontScale(const std::string& value, double& scale)
{
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    double parsed;
    if (!(input >> std::noskipws >> parsed) || !input.eof() || !std::isfinite(parsed) ||
        parsed < 0.5 || parsed > 2.0)
        return false;
    scale = parsed;
    return true;
}

int TVPFontPixelHeight(int height)
{
    if (height == 0)
        return 0;
    if (TVPSettings.font_scale == 1.0)
        return height == std::numeric_limits<int>::min() ? std::numeric_limits<int>::max()
                                                         : std::abs(height);
    const double pixels = std::abs(static_cast<double>(height)) * TVPSettings.font_scale;
    // FreeType pixel sizes are unsigned 16-bit values.
    return static_cast<int>(std::lround(std::clamp(pixels, 1.0, 65535.0)));
}

static std::vector<ttstr> TVPProgramArguments;
static void TVPDumpOptions()
{
    std::vector<ttstr>::const_iterator i;
    ttstr options("(info) Specified option :");
    if (TVPProgramArguments.size())
    {
        for (i = TVPProgramArguments.begin(); i != TVPProgramArguments.end(); i++)
        {
            options += TJS_N(" ");
            options += *i;
        }
    }
    else
    {
        options += (const tjs_char*)TVPNone;
    }
    TVPAddImportantLog(options);
}
static ttstr TVPParseCommandLineOne(const ttstr& i)
{
    // value is specified
    const tjs_char *p, *o;
    p = o = i.c_str();
    p = TJS_strchr(p, '=');

    if (p == NULL)
    {
        return i + TJS_N("=yes");
    }

    p++;

    ttstr optname(o, (int)(p - o));
    // as a string
    return optname + p;
}
static bool TVPIsOptionName(const ttstr& arg)
{
    return arg.GetLen() > 0 && arg[0] == TJS_N('-');
}
static ttstr TVPNormalizeOptionName(const ttstr& name)
{
    if (name.GetLen() > 2 && name[0] == TJS_N('-') && name[1] == TJS_N('-'))
        return ttstr(TJS_N("-")) + ttstr(name.c_str() + 2);
    return name;
}
static void TVPInitProgramArguments(int tvp_argc, char* tvp_argv[])
{
    // find options from self executable image
    bool argument_stopped = false;
    int file_argument_count = 0;
    ttstr pending_option;
    for (tjs_int i = 1; i < tvp_argc; i++)
    {
        if (argument_stopped)
        {
            ttstr arg_name_and_value =
                TJS_N("-arg") + ttstr(file_argument_count) + TJS_N("=") + ttstr(tvp_argv[i]);
            file_argument_count++;
            TVPProgramArguments.push_back(arg_name_and_value);
        }
        else
        {
            ttstr value(tvp_argv[i]);
            if (!pending_option.IsEmpty())
            {
                if (!TVPIsOptionName(value))
                {
                    TVPProgramArguments.push_back(pending_option + TJS_N("=") + value);
                    pending_option.Clear();
                    continue;
                }
                TVPProgramArguments.push_back(pending_option + TJS_N("=yes"));
                pending_option.Clear();
            }

            if (TVPIsOptionName(value))
            {
                if (tvp_argv[i][1] == TJS_N('-') && tvp_argv[i][2] == 0)
                {
                    // argument stopper
                    argument_stopped = true;
                }
                else
                {
                    value = TVPNormalizeOptionName(value);
                    if (!TJS_strchr(value.c_str(), TJS_N('=')))
                    {
                        pending_option = value;
                        continue;
                    }
                    TVPProgramArguments.push_back(TVPParseCommandLineOne(value));
                }
            }
        }
    }
    if (!pending_option.IsEmpty())
        TVPProgramArguments.push_back(pending_option + TJS_N("=yes"));
}

bool TVPParseArguments(int argc, char* argv[])
{
    // exeName
    TVPNativeExeName = argv[0];
    TVPNativeExeDir = TVPExtractStoragePath(TVPNativeExeName);
    TVPAddImportantLog(TVPFormatMessage("(info) Exe path : %1", TVPNativeExeName));
    TVPInitProgramArguments(argc, argv);
    // datas
    TVPNativeProjectData = argv[1];
    if (TVPCheckExistentLocalFolder(TVPNativeProjectData))
    {
        TVPNativeProjectDir = TVPNativeProjectData;
    }
    else if (TVPCheckExistentLocalFile(TVPNativeProjectData))
    {
        TVPNativeProjectDir = TVPExtractStoragePath(TVPNativeProjectData);
        // 直接传入非归档文件（如 startup.tjs）时：若它不是合法归档，
        // 则将其视为启动脚本、其所在目录作为项目目录，让引擎自行按文件名定位，
        // 避免依赖外部传入精确的 xp3 路径
        if (TVPCheckArchive(TVPNativeProjectData) == 0)
        {
            TVPStartupScriptName = TVPExtractStorageName(TVPNativeProjectData);
        }
    }
    else
    {
        TVPAddImportantLog(TVPFormatMessage("%1 not found.", TVPNativeProjectData));
        return false;
    }
    // TVPNormalizeStorageName->file://
    TVPProjectData = TVPNormalizeStorageName(TVPNativeProjectData);
    TVPProjectDir = TVPNormalizeStorageName(TVPNativeProjectDir);
    TVPAddImportantLog(TVPFormatMessage("(info) Game path : %1", TVPProjectData));

    // savedata path
    tTJSVariant save_dir_opt;
    if (TVPGetCommandLine(TJS_N("-savedir"), &save_dir_opt) ||
        TVPGetCommandLine(TJS_N("-save-dir"), &save_dir_opt))
    {
        ttstr native_save_dir(save_dir_opt);
        if (!native_save_dir.IsEmpty() && native_save_dir != TJS_N("yes"))
        {
            if (native_save_dir[native_save_dir.GetLen() - 1] != TJS_N('/'))
                native_save_dir += TJS_N("/");
            TVPDataPath = TVPNormalizeStorageName(native_save_dir);
        }
        else
        {
            TVPDataPath = TVPProjectDir + TJS_N("savedata/");
        }
    }
    else
    {
        TVPDataPath = TVPProjectDir + TJS_N("savedata/");
    }
    TVPNativeDataPath = TVPGetLocallyAccessibleName(TVPDataPath);
    TVPAddImportantLog(TVPFormatMessage("(info) Savedata path : %1", TVPDataPath));

    // set log output directory
    TVPSetLogLocation(TVPNativeDataPath);

    TVPSettings.font_scale = 1.0;
    tTJSVariant scale;
    if (TVPGetCommandLine(TJS_N("-font-scale"), &scale) &&
        !ParseFontScale(ttstr(scale).AsStdString(), TVPSettings.font_scale))
        TVPAddImportantLog(TJS_N("Invalid font scale, using 1.0"));

    // Consume the host-only path before logging or exposing options to scripts.
    tTJSVariant font;
    TVPSettings.default_font.clear();
    if (TVPGetCommandLine(TJS_N("-default-font"), &font))
    {
        TVPSettings.default_font = ttstr(font).AsStdString();
        if (TVPSettings.default_font.empty())
            TVPAddImportantLog(TJS_N("Ignoring empty default font option"));
        for (auto& arg : TVPProgramArguments)
        {
            if (arg.IndexOf(TJS_N("-default-font=")) == 0)
                arg = TJS_N("-default-font=<redacted>");
        }
    }
    TVPDumpOptions();

    // check CPU type
    TVPDetectCPU();

    // 渲染器由 TVPSelectRenderer() 在启动参数解析后确定；原生宿主只开放 wgpu/software。
    TVPSettings.renderer = "software";

    // 其他设置
    TVPSettings.ogl_accurate_render = false;
    TVPSettings.force_default_font = false;
    TVPSettings.software_draw_thread = 0;

    return true;
}

void TVPSelectRenderer()
{
    tTJSVariant opt;
    bool has_render = false;
#ifdef KR_ENABLE_VULKAN
    // Experimental SDL_GPU build keeps its comparison contract.
    std::vector<std::string> backends = TVPListAllRenderBackend();
    TVPSettings.renderer = "software"; // 软渲染保底
    has_render = TVPGetCommandLine(TJS_N("-render"), &opt);
    if (has_render)
    {
        ttstr str(opt);
        if (str == TJS_N("opengl") || str == TJS_N("gl") || str == TJS_N("gpu"))
        {
            if (std::find(backends.begin(), backends.end(), "opengl") != backends.end())
                TVPSettings.renderer = "opengl";
            else if (std::find(backends.begin(), backends.end(), "opengles2") != backends.end())
                TVPSettings.renderer = "opengl";
        }
        else if (str == TJS_N("vulkan"))
            TVPSettings.renderer = "vulkan";
        else if (str == TJS_N("software") || str == TJS_N("sw"))
            TVPSettings.renderer = "software";
        else
            TVPAddImportantLog(ttstr(TJS_N("Unknown renderer '")) + str +
                               TJS_N("', using default '") + ttstr(TVPSettings.renderer) +
                               TJS_N("'"));
    }
    else // 看看能不能opengl渲染
    {
        if (std::find(backends.begin(), backends.end(), "opengl") != backends.end())
            TVPSettings.renderer = "opengl";
        else if (std::find(backends.begin(), backends.end(), "opengles2") != backends.end())
            TVPSettings.renderer = "opengl";
    }
#else
    // Host-facing contract: only wgpu (when compiled in) and software are offered.
#if defined(KR_ENABLE_WGPU)
    static const char* const default_renderer = "wgpu";
#else
    static const char* const default_renderer = "software";
#endif
    TVPSettings.renderer = default_renderer;
    has_render = TVPGetCommandLine(TJS_N("-render"), &opt);
    if (has_render)
    {
        ttstr str(opt);
        if (str == TJS_N("software") || str == TJS_N("sw"))
            TVPSettings.renderer = "software";
#if defined(KR_ENABLE_WGPU)
        else if (str == TJS_N("wgpu"))
            TVPSettings.renderer = "wgpu";
#endif
        else
            TVPAddImportantLog(ttstr(TJS_N("Unsupported renderer '")) + str +
                               TJS_N("', using default '") + ttstr(default_renderer) +
                               TJS_N("'"));
    }
#endif
    ttstr requested_text(TJS_N("(none)"));
    if (has_render)
        requested_text = ttstr(opt);
    TVPAddImportantLog(ttstr(TJS_N("Render selection: requested=")) + requested_text +
                       TJS_N(" effective=") + TVPSettings.renderer);
    TVPAddImportantLog(ttstr("Selected Render: ") + TVPSettings.renderer);
}
bool TVPGetCommandLine(const tjs_char* name, tTJSVariant* value)
{
    tjs_int namelen = (tjs_int)TJS_strlen(name);
    std::vector<ttstr>::const_iterator i;
    for (i = TVPProgramArguments.begin(); i != TVPProgramArguments.end(); i++)
    {
        if (!TJS_strncmp(i->c_str(), name, namelen))
        {
            if (i->c_str()[namelen] == TJS_N('='))
            {
                // value is specified
                const tjs_char* p = i->c_str() + namelen + 1;
                if (value)
                    *value = p;
                return true;
            }
            else if (i->c_str()[namelen] == 0)
            {
                // value is not specified
                if (value)
                    *value = TJS_N("yes");
                return true;
            }
        }
    }
    return false;
}
void TVPSetCommandLine(const tjs_char* name, const ttstr& value)
{
    tjs_int namelen = (tjs_int)TJS_strlen(name);
    std::vector<ttstr>::iterator i;
    for (i = TVPProgramArguments.begin(); i != TVPProgramArguments.end(); i++)
    {
        if (!TJS_strncmp(i->c_str(), name, namelen))
        {
            if (i->c_str()[namelen] == TJS_N('=') || i->c_str()[namelen] == 0)
            {
                // value found
                *i = ttstr(i->c_str(), namelen) + TJS_N("=") + value;
                return;
            }
        }
    }

    // value not found; insert argument into front
    TVPProgramArguments.insert(TVPProgramArguments.begin(), ttstr(name) + TJS_N("=") + value);
}
