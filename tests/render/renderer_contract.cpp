// Standalone Android test. Check selection against compiled drivers without opening a window.
#include "tjsCommHead.h"
#include "TVPSettings.h"
#include "PlatformView.h"

#include <algorithm>
#include <cstdio>

int main(int argc, char** argv)
{
    if (argc != 2 || (std::string(argv[1]) != "default" && std::string(argv[1]) != "vulkan"))
        return 2;

    const auto drivers = TVPListAllRenderBackend();
    auto has = [&](const char* name)
    {
        return std::find(drivers.begin(), drivers.end(), name) != drivers.end();
    };
    const char* gl = has("opengl") || has("opengles2") ? "opengl" : "software";
    const char* vk = std::string(argv[1]) == "vulkan" ? "vulkan" : "software";
    struct Case
    {
        const char* option;
        const char* expected;
    };
    const Case cases[] = {{nullptr, gl},       {"gl", gl},           {"gpu", gl},
                          {"opengl", gl},      {"sw", "software"},   {"software", "software"},
                          {"vulkan", vk},      {"wgpu", "software"}, {"unknown", "software"}};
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
