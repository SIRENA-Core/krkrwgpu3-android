#pragma once

#include <jni.h>
#include <cstdint>
#include <string>
#include <vector>

namespace krhost
{
// Each thread obtains its own JNIEnv. Only a thread that attached itself
// detaches on destruction; the engine thread keeps one instance for its whole
// lifetime so temporary ScopedEnv objects never detach it.
class ScopedEnv
{
    JavaVM* vm_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool attached_ = false;

public:
    ScopedEnv();
    ~ScopedEnv();
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

    JNIEnv* get() const { return env_; }
    explicit operator bool() const { return env_ != nullptr; }
};

// Active host generation (>0 while an Activity is attached and not destroyed).
uint64_t CurrentGeneration();
bool IsGenerationActive(uint64_t generation);

// Java string conversion helpers (UTF-8 <-> JNI modified UTF-8).
std::string JavaStringToUtf8(JNIEnv* env, jstring value);

// Calls into the attached Activity. Safe from any thread; every helper checks
// the generation and returns false when the host is gone, the cached method is
// missing or the JNI call raised an exception.
bool CallJavaShowInputBox(uint64_t generation,
                          int64_t request,
                          const std::string& title,
                          const std::string& prompt,
                          const std::string& text,
                          const std::vector<std::string>& buttons);
bool CallJavaShowMessageBox(uint64_t generation,
                            int64_t request,
                            const std::string& title,
                            const std::string& text,
                            const std::vector<std::string>& buttons);
bool CallJavaShowMenu(uint64_t generation,
                      int64_t request,
                      int x,
                      int y,
                      const std::vector<std::string>& captions,
                      const std::vector<int>& types,
                      const std::vector<bool>& checked);
bool CallJavaShowFileDialog(uint64_t generation,
                            int64_t request,
                            int mode,
                            const std::string& title,
                            const std::string& initial);
bool CallJavaShowIme(uint64_t generation, bool show);
bool CallJavaRequestSoftwareOutput(uint64_t generation);
bool CallJavaCancelAll(uint64_t generation);
bool CallJavaDismissRequest(uint64_t generation, int64_t request);
} // namespace krhost
