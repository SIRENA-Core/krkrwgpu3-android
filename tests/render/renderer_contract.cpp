// Standalone Android test. Check the host-facing renderer selection contract.
#include "tjsCommHead.h"
#include "TVPSettings.h"
#include "PlatformView.h"

#include <algorithm>
#include <cstdio>
#include <string>

int main(int argc, char** argv)
{
    struct Case
    {
        const char* option;
        const char* expected;
    };
#if defined(KR_CONTRACT_VULKAN)
    if (argc != 2 || (std::string(argv[1]) != "default" && std::string(argv[1]) != "vulkan"))
        return 2;
    const auto drivers = TVPListAllRenderBackend();
    auto has = [&](const char* name)
    {
        return std::find(drivers.begin(), drivers.end(), name) != drivers.end();
    };
    const char* gl = has("opengl") || has("opengles2") ? "opengl" : "software";
    const char* vk = std::string(argv[1]) == "vulkan" ? "vulkan" : "software";
    const Case cases[] = {{nullptr, gl},       {"gl", gl},           {"gpu", gl},
                          {"opengl", gl},      {"sw", "software"},   {"software", "software"},
                          {"vulkan", vk},      {"wgpu", "software"}, {"unknown", "software"}};
#elif defined(KR_CONTRACT_WGPU)
    if (argc > 2 || (argc == 2 && std::string(argv[1]) != "default"))
        return 2;
    const Case cases[] = {{nullptr, "wgpu"},      {"wgpu", "wgpu"},     {"sw", "software"},
                          {"software", "software"}, {"gl", "wgpu"},     {"gpu", "wgpu"},
                          {"opengl", "wgpu"},     {"vulkan", "wgpu"},   {"unknown", "wgpu"}};
#else
    if (argc > 2 || (argc == 2 && std::string(argv[1]) != "default"))
        return 2;
    const Case cases[] = {{nullptr, "software"},  {"wgpu", "software"}, {"sw", "software"},
                          {"software", "software"}, {"gl", "software"}, {"gpu", "software"},
                          {"opengl", "software"}, {"vulkan", "software"}, {"unknown", "software"}};
#endif
    for (const auto& test : cases)
    {
        if (test.option)
            TVPSetCommandLine(TJS_N("-render"), ttstr(test.option));
        TVPSelectRenderer();
        std::printf("%s -> %s\n", test.option ? test.option : "(unset)",
                    TVPSettings.renderer.c_str());
        if (TVPSettings.renderer != test.expected)
            return 1;
    }
    return 0;
}
