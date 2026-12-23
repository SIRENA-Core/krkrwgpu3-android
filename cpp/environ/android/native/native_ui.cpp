#include "common/HostUi.h"
#include "native_internal.h"
#include "native_jni.h"

#include <cstdint>
#include <string>
#include <vector>

namespace
{
// Native test host backend (group C): forwards request-based UI calls to the
// attached NativeEngineActivity through native_jni.cpp and completes them from
// Java_org_tvp_nativehost_NativeEngineActivity_nativeOnUiResult.
class NativeHostUiBackend final : public krkrwgpu3::hostui::Backend
{
public:
    bool ShowInput(uint64_t request,
                   const std::string& title,
                   const std::string& prompt,
                   const std::string& text,
                   const std::vector<std::string>& buttons) override
    {
        const uint64_t gen = krhost::CurrentGeneration();
        if (!gen || request == 0)
            return false;
        return krhost::CallJavaShowInputBox(gen, static_cast<int64_t>(request), title, prompt,
                                            text, buttons);
    }

    bool ShowMessage(uint64_t request,
                     const std::string& title,
                     const std::string& text,
                     const std::vector<std::string>& buttons) override
    {
        const uint64_t gen = krhost::CurrentGeneration();
        if (!gen || request == 0)
            return false;
        return krhost::CallJavaShowMessageBox(gen, static_cast<int64_t>(request), title, text,
                                              buttons);
    }

    bool ShowMenu(uint64_t request,
                  int x,
                  int y,
                  const std::vector<std::string>& captions,
                  const std::vector<int>& types,
                  const std::vector<bool>& checked) override
    {
        const uint64_t gen = krhost::CurrentGeneration();
        if (!gen || request == 0)
            return false;
        return krhost::CallJavaShowMenu(gen, static_cast<int64_t>(request), x, y, captions, types,
                                        checked);
    }

    bool ShowFile(uint64_t request,
                  int mode,
                  const std::string& title,
                  const std::string& initial) override
    {
        const uint64_t gen = krhost::CurrentGeneration();
        if (!gen || request == 0)
            return false;
        return krhost::CallJavaShowFileDialog(gen, static_cast<int64_t>(request), mode, title,
                                              initial);
    }

    void CancelAll() override
    {
        const uint64_t gen = krhost::CurrentGeneration();
        if (gen)
            krhost::CallJavaCancelAll(gen);
    }

    void Dismiss(uint64_t request) override
    {
        const uint64_t gen = krhost::CurrentGeneration();
        if (gen && request)
            krhost::CallJavaDismissRequest(gen, static_cast<int64_t>(request));
    }
};

NativeHostUiBackend& BackendInstance()
{
    static NativeHostUiBackend backend;
    return backend;
}

struct BackendRegistrar
{
    BackendRegistrar()
    {
        krkrwgpu3::hostui::SetBackend(&BackendInstance());
    }
};

BackendRegistrar registerBackend;
} // namespace

void krhost::CancelHostUiRequests()
{
    krkrwgpu3::hostui::CancelAllRequests();
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeOnUiResult(JNIEnv* env,
                                                              jobject,
                                                              jlong gen,
                                                              jlong request,
                                                              jint kind,
                                                              jint code,
                                                              jstring text)
{
    if (!env || !krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    if (!krkrwgpu3::hostui::IsValidKind(kind) || request <= 0)
        return;
    std::string value;
    if (text)
        value = krhost::JavaStringToUtf8(env, text);
    krkrwgpu3::hostui::CompleteRequest(kind, static_cast<uint64_t>(request), code, value);
}
