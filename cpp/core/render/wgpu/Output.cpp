#include "Output.h"
#include <android/native_window_jni.h>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace krkrsdl3::wg
{
namespace
{
struct Window
{
    JavaVM* vm = nullptr;
    jobject surface = nullptr;
    ANativeWindow* window = nullptr;
    uint64_t id;
    int width, height;

    ~Window()
    {
        if (window)
            ANativeWindow_release(window);
        JNIEnv* env = nullptr;
        if (!surface)
            return;
        const bool detached = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6)
                              == JNI_EDETACHED;
        if (detached && vm->AttachCurrentThread(&env, nullptr) != JNI_OK)
            return;
        if (env)
        {
            auto type = env->GetObjectClass(surface);
            env->CallVoidMethod(surface, env->GetMethodID(type, "release", "()V"));
            env->DeleteLocalRef(type);
            env->DeleteGlobalRef(surface);
            if (detached)
                vm->DetachCurrentThread();
        }
    }
};
std::mutex mutex;
std::condition_variable ready;
std::shared_ptr<Window> pending;
// The mutex protects only pending, never a driver call.
std::shared_ptr<Window> current;
KrOutput* output = nullptr;
std::vector<KrLayer> commands;
bool error = false;
uint64_t submitted = 0;

bool Active()
{
    std::lock_guard<std::mutex> guard(mutex);
    return current && current == pending;
}
} // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_org_tvp_wgpu_EngineOutput_offer(JNIEnv* env, jclass, jlong id, jobject surface, jint w, jint h)
{
    if (!surface || id <= 0 || w <= 0 || h <= 0)
        return false;
    auto next = std::make_shared<Window>();
    if (env->GetJavaVM(&next->vm) != JNI_OK)
        return false;
    next->window = ANativeWindow_fromSurface(env, surface);
    if (!next->window || !(next->surface = env->NewGlobalRef(surface)))
        return false;
    next->id = id;
    next->width = w;
    next->height = h;
    {
        std::lock_guard<std::mutex> guard(mutex);
        pending.swap(next);
    }
    ready.notify_one();
    return true;
}

extern "C" JNIEXPORT void JNICALL Java_org_tvp_wgpu_EngineOutput_withdraw(JNIEnv*, jclass, jlong id)
{
    std::shared_ptr<Window> old;
    std::lock_guard<std::mutex> guard(mutex);
    if (pending && pending->id == static_cast<uint64_t>(id))
        old.swap(pending);
}

bool HasDisplayedSurface()
{
    return Active() && submitted == current->id;
}

void Close()
{
    submitted = 0;
    commands.clear();
    krwg_close(output);
    output = nullptr;
    current.reset();
}

uint64_t Prepare(bool startup)
{
    commands.clear();
    if (startup)
        error = false;
    if (Active())
        return current->id;
    Close();
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (startup)
            ready.wait_for(lock, std::chrono::seconds(2), [] { return pending != nullptr; });
        current = pending;
    }
    if (current)
        output = krwg_open(current->window, current->width, current->height);
    if (output && Active())
        return current->id;
    Close();
    return 0;
}

KrOutput* Output()
{
    return output;
}
uint64_t Generation()
{
    return current ? current->id : 0;
}
void Queue(const KrLayer& layer)
{
    commands.push_back(layer);
}
void Failed()
{
    error = true;
}
int Present(uint64_t generation)
{
    if (!Active() || current->id != generation)
        return 0;
    if (error)
    {
        error = false;
        return 0;
    }
    if (commands.empty())
        return -2;
    const int result = krwg_present(output, commands.data(), commands.size());
    if (!Active())
        return 0;
    if (result > 0)
        submitted = generation;
    return result;
}
} // namespace krkrsdl3::wg
