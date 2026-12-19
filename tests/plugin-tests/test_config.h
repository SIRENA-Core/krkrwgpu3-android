// Shared test fixture configuration for the ported kirikiroid2-web plugin
// tests. TEST_FILES_PATH is injected by tests/plugin-tests/CMakeLists.txt as
// the absolute path to tests/plugin-tests/files; fixture-backed tests can
// override the directory at runtime with KRKR2_TEST_FILES_DIR.
#pragma once

// Narrow-char host builds do not define the Win32 calling-convention marker.
#ifndef TJS_USERENTRY
#define TJS_USERENTRY
#endif

#include <cstdlib>
#include <string>

#ifndef TEST_FILES_PATH
#define TEST_FILES_PATH "tests/plugin-tests/files"
#endif

inline std::string krPluginTestFilesDir()
{
    const char* env = std::getenv("KRKR2_TEST_FILES_DIR");
    if (env && *env)
        return std::string(env);
    return std::string(TEST_FILES_PATH);
}

inline std::string krPluginTestFilePath(const std::string& relative)
{
    std::string root = krPluginTestFilesDir();
    if (!root.empty() && root.back() != '/')
        root += '/';
    if (!relative.empty() && relative.front() == '/')
        return root + relative.substr(1);
    return root + relative;
}
