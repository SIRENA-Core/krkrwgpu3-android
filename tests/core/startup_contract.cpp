#include "tjsCommHead.h"

#include "TVPScript.h"
#include "TVPStorage.h"
#include "PlatformFile.h"
#include "tjsNative.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "StartupContract failed: %s:%d: %s\n", file, line, expr);
    std::fflush(stderr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

void WriteText(const std::string& path, const std::string& content)
{
    std::ofstream out(path, std::ios::binary);
    CHECK(out.good());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    CHECK(out.good());
}

void MakeProject(const std::string& dir)
{
    CHECK(::mkdir(dir.c_str(), 0755) == 0 || errno == EEXIST);
    CHECK(::mkdir((dir + "/System").c_str(), 0755) == 0 || errno == EEXIST);
    WriteText(dir + "/System/Initialize.tjs",
              "global.fallbackRuns = (global.fallbackRuns || 0) + 1;\n"
              "global.kag = %[];\n");
}

tjs_int EvalInt(const char* expression)
{
    tTJSVariant result;
    TVPExecuteExpression(ttstr(expression), &result);
    return result.AsInteger();
}

void RunEmptyLoaderCase(const std::string& dir)
{
    WriteText(dir + "/patch.tjs",
              "global.patchSetting = 42;\n"
              "Scripts.execStorage = function() {};\n");
    WriteText(dir + "/startup.tjs",
              "global.startupRuns = (global.startupRuns || 0) + 1;\n"
              "Scripts.execStorage('System/Initialize.tjs');\n");
    WriteText(dir + "/System/Initialize.tjs",
              "global.fallbackRuns = (global.fallbackRuns || 0) + 1;\n"
              "global.settingAtInit = global.patchSetting;\n"
              "global.kag = %[];\n");

    TVPExecuteStartupScript();
    CHECK(TVPStartupSuccess);
    CHECK(EvalInt("startupRuns") == 1);
    CHECK(EvalInt("fallbackRuns") == 1);
    CHECK(EvalInt("settingAtInit") == 42);
}

void RunDeferredPatchCase(const std::string& dir)
{
    WriteText(dir + "/patch.tjs",
              "global.patchRuns = (global.patchRuns || 0) + 1;\n"
              "Scripts.execStorage = function() {};\n"
              "missingFrameworkFunction();\n"
              "global.patchCompleted = 1;\n");
    WriteText(dir + "/startup.tjs",
              "global.startupRuns = (global.startupRuns || 0) + 1;\n"
              "Scripts.execStorage('System/Initialize.tjs');\n");
    WriteText(dir + "/System/Initialize.tjs",
              "global.fallbackRuns = (global.fallbackRuns || 0) + 1;\n"
              "global.missingFrameworkFunction = function() {\n"
              "    global.frameworkCalls = (global.frameworkCalls || 0) + 1;\n"
              "};\n"
              "global.kag = %[];\n");

    TVPExecuteStartupScript();
    CHECK(TVPStartupSuccess);
    CHECK(EvalInt("patchRuns") == 2);
    CHECK(EvalInt("patchCompleted") == 1);
    CHECK(EvalInt("startupRuns") == 1);
    CHECK(EvalInt("fallbackRuns") == 1);
    CHECK(EvalInt("frameworkCalls") == 1);

    // The no-op loader left by the replay must be restored for later loads.
    TVPExecuteScript(ttstr(TJS_N("Scripts.execStorage('System/Initialize.tjs');")));
    CHECK(EvalInt("fallbackRuns") == 2);
}

void RunWrapperPreservedCase(const std::string& dir)
{
    WriteText(dir + "/patch.tjs",
              "global.patchSetting = 42;\n"
              "Scripts.originalExecStorage = Scripts.execStorage;\n"
              "Scripts.execStorage = function(name) {\n"
              "    global.wrapperCalls = (global.wrapperCalls || 0) + 1;\n"
              "    Scripts.originalExecStorage(name);\n"
              "};\n");
    WriteText(dir + "/startup.tjs",
              "Scripts.execStorage('System/Initialize.tjs');\n");
    WriteText(dir + "/System/Initialize.tjs",
              "global.fallbackRuns = (global.fallbackRuns || 0) + 1;\n"
              "global.kag = %[];\n");

    TVPExecuteStartupScript();
    CHECK(TVPStartupSuccess);
    CHECK(EvalInt("wrapperCalls") == 1);
    CHECK(EvalInt("fallbackRuns") == 1);
    TVPExecuteScript(ttstr(TJS_N("Scripts.execStorage('System/Initialize.tjs');")));
    CHECK(EvalInt("wrapperCalls") == 2);
    CHECK(EvalInt("fallbackRuns") == 2);
}

void CheckLayerFillRectIsNativeMethod()
{
    iTJSDispatch2* global = TVPGetScriptEngine()->GetGlobalNoAddRef();
    tTJSVariant layerValue;
    CHECK(TJS_SUCCEEDED(
        global->PropGet(TJS_IGNOREPROP, TJS_N("Layer"), nullptr, &layerValue, global)));
    CHECK(layerValue.Type() == tvtObject);
    iTJSDispatch2* layer = layerValue.AsObjectNoAddRef();
    tTJSVariant fillValue;
    CHECK(TJS_SUCCEEDED(
        layer->PropGet(TJS_IGNOREPROP, TJS_N("fillRect"), nullptr, &fillValue, layer)));
    CHECK(fillValue.Type() == tvtObject);
    CHECK(dynamic_cast<tTJSNativeClassMethod*>(fillValue.AsObjectNoAddRef()) != nullptr);
}

void RunLayerNoOpCase(const std::string& dir)
{
    WriteText(dir + "/patch.tjs", "Layer.fillRect = function() {};\n");
    WriteText(dir + "/startup.tjs", "global.startupRuns = 1;\n");

    TVPExecuteStartupScript();
    CHECK(TVPStartupSuccess);
    CHECK(EvalInt("startupRuns") == 1);
    CheckLayerFillRectIsNativeMethod();
}

void RunLayerOverrideCase(const std::string& dir)
{
    WriteText(dir + "/patch.tjs", "Layer.fillRect = function() { return 7; };\n");
    WriteText(dir + "/startup.tjs", "global.startupRuns = 1;\n");

    TVPExecuteStartupScript();
    CHECK(TVPStartupSuccess);
    CHECK(EvalInt("startupRuns") == 1);
    CHECK(EvalInt("Layer.fillRect()") == 7);
}

int RunCase(const std::string& name, const std::string& dir)
{
    MakeProject(dir);
    TVPNativeProjectDir = ttstr(dir + "/");
    TVPProjectDir = ttstr("file://." + dir + "/");
    TVPProjectData = TVPProjectDir;
    TVPDataPath = TVPProjectDir + TJS_N("savedata/");
    TVPStartupScriptName = TJS_N("startup.tjs");

    TVPInitScriptEngine();
    TVPSetCurrentDirectory(TVPProjectDir);
    TVPExecuteScript(ttstr(TJS_N("global.patchRuns=0; global.startupRuns=0; "
                                 "global.fallbackRuns=0; global.wrapperCalls=0; "
                                 "global.frameworkCalls=0; global.patchCompleted=0;")));

    if (name == "empty_loader")
        RunEmptyLoaderCase(dir);
    else if (name == "deferred_patch")
        RunDeferredPatchCase(dir);
    else if (name == "wrapper_preserved")
        RunWrapperPreservedCase(dir);
    else if (name == "layer_noop")
        RunLayerNoOpCase(dir);
    else if (name == "layer_override")
        RunLayerOverrideCase(dir);
    else
    {
        std::fprintf(stderr, "StartupContract unknown case: %s\n", name.c_str());
        return 2;
    }
    std::fflush(stdout);
    return 0;
}

void RunIsolated(const char* name, const std::string& dir)
{
    const pid_t pid = ::fork();
    CHECK(pid >= 0);
    if (pid == 0)
    {
        int rc = 0;
        try
        {
            rc = RunCase(name, dir);
        }
        catch (const TJS::eTJSScriptError& e)
        {
            std::fprintf(stderr, "StartupContract[%s] TJS script error: %s\n", name,
                         e.GetMessage().AsStdString().c_str());
            if (e.GetTrace().GetLen())
                std::fprintf(stderr, "%s\n", e.GetTrace().AsStdString().c_str());
            rc = 2;
        }
        catch (const TJS::eTJS& e)
        {
            std::fprintf(stderr, "StartupContract[%s] TJS error: %s\n", name,
                         e.GetMessage().AsStdString().c_str());
            rc = 2;
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "StartupContract[%s] error: %s\n", name, e.what());
            rc = 2;
        }
        std::fflush(nullptr);
        _exit(rc);
    }
    int status = 0;
    CHECK(::waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);
}
} // namespace

int main()
{
    const std::string base = "/data/local/tmp/startup_contract_" +
                             std::to_string(static_cast<long long>(::getpid()));
    CHECK(::mkdir(base.c_str(), 0755) == 0 || errno == EEXIST);
    struct Case
    {
        const char* name;
        const char* dir;
    };
    const Case cases[] = {
        {"empty_loader", "/empty_loader"},
        {"deferred_patch", "/deferred_patch"},
        {"wrapper_preserved", "/wrapper_preserved"},
        {"layer_noop", "/layer_noop"},
        {"layer_override", "/layer_override"},
    };
    for (const Case& item : cases)
    {
        const std::string dir = base + item.dir;
        RunIsolated(item.name, dir);
        ::unlink((dir + "/patch.tjs").c_str());
        ::unlink((dir + "/startup.tjs").c_str());
        ::unlink((dir + "/System/Initialize.tjs").c_str());
        ::rmdir((dir + "/System").c_str());
        ::rmdir(dir.c_str());
    }
    ::rmdir(base.c_str());
    std::printf("StartupContract passed\n");
    return 0;
}
