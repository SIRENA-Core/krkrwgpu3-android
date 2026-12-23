#include "android_host_ui.h"

#include "common/HostUi.h"
#include "common/PlatformServices.h"

#include <android/asset_manager_jni.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace
{
struct HostMethods
{
    jmethodID showInputBox = nullptr;
    jmethodID showMessageBox = nullptr;
    jmethodID showMenu = nullptr;
    jmethodID showFileDialog = nullptr;
    jmethodID cancelAll = nullptr;
    jmethodID cancelRequest = nullptr;
};

std::atomic<JavaVM*> hostVm{nullptr};
std::atomic<uint64_t> activeGeneration{0};
std::atomic<uint64_t> nextGeneration{0};
std::atomic<AAssetManager*> assetManager{nullptr};

std::mutex hostMutex;
jobject activityRef = nullptr;
jclass bridgeClassRef = nullptr;
HostMethods cachedMethods;

// Each thread obtains its own JNIEnv. Only a thread that attached itself
// detaches on destruction; the engine thread keeps one instance for its whole
// lifetime so temporary ScopedEnv objects never detach it.
class ScopedEnv
{
    JavaVM* vm_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool attached_ = false;

public:
    ScopedEnv()
    {
        JavaVM* vm = hostVm.load(std::memory_order_acquire);
        if (!vm)
            return;
        JNIEnv* current = nullptr;
        const jint status = vm->GetEnv(reinterpret_cast<void**>(&current), JNI_VERSION_1_6);
        if (status == JNI_OK && current)
        {
            vm_ = vm;
            env_ = current;
            return;
        }
        if (status == JNI_EDETACHED && vm->AttachCurrentThread(&current, nullptr) == JNI_OK &&
            current)
        {
            vm_ = vm;
            env_ = current;
            attached_ = true;
        }
    }

    ~ScopedEnv()
    {
        if (attached_ && vm_)
            vm_->DetachCurrentThread();
    }

    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

    JNIEnv* get() const { return env_; }
    explicit operator bool() const { return env_ != nullptr; }
};

std::string ToModifiedUtf8(const std::string& input)
{
    std::string out;
    out.reserve(input.size());
    size_t i = 0;
    while (i < input.size())
    {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c < 0x80)
        {
            if (c == 0)
            {
                out.push_back(static_cast<char>(0xC0));
                out.push_back(static_cast<char>(0x80));
            }
            else
            {
                out.push_back(static_cast<char>(c));
            }
            ++i;
            continue;
        }
        uint32_t cp = 0;
        size_t len = 0;
        if ((c & 0xE0) == 0xC0)
        {
            cp = c & 0x1F;
            len = 2;
        }
        else if ((c & 0xF0) == 0xE0)
        {
            cp = c & 0x0F;
            len = 3;
        }
        else if ((c & 0xF8) == 0xF0)
        {
            cp = c & 0x07;
            len = 4;
        }
        else
        {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        if (i + len > input.size())
        {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        bool valid = true;
        for (size_t k = 1; k < len; ++k)
        {
            const unsigned char cc = static_cast<unsigned char>(input[i + k]);
            if ((cc & 0xC0) != 0x80)
            {
                valid = false;
                break;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!valid)
        {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        auto emit3 = [&out](uint32_t unit) {
            out.push_back(static_cast<char>(0xE0 | ((unit >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((unit >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (unit & 0x3F)));
        };
        if (cp >= 0x10000 && cp <= 0x10FFFF)
        {
            cp -= 0x10000;
            emit3(0xD800 + (cp >> 10));
            emit3(0xDC00 + (cp & 0x3FF));
        }
        else if (cp >= 0x800)
        {
            emit3(cp);
        }
        else
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        i += len;
    }
    return out;
}

std::string FromModifiedUtf8(const std::string& input)
{
    std::string out;
    out.reserve(input.size());
    auto emit = [&out](uint32_t cp) {
        if (cp < 0x80)
        {
            out.push_back(static_cast<char>(cp));
        }
        else if (cp < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    };
    size_t i = 0;
    while (i < input.size())
    {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        uint32_t unit = 0;
        size_t len = 0;
        if (c < 0x80)
        {
            unit = c;
            len = 1;
        }
        else if ((c & 0xE0) == 0xC0 && i + 1 < input.size())
        {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            unit = ((c & 0x1F) << 6) | (c1 & 0x3F);
            len = 2;
        }
        else if ((c & 0xF0) == 0xE0 && i + 2 < input.size())
        {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(input[i + 2]);
            unit = ((c & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
            len = 3;
        }
        else if ((c & 0xF8) == 0xF0 && i + 3 < input.size())
        {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(input[i + 2]);
            const unsigned char c3 = static_cast<unsigned char>(input[i + 3]);
            unit = ((c & 0x07) << 18) | ((c1 & 0x3F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F);
            len = 4;
        }
        else
        {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        i += len;
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 2 < input.size() &&
            static_cast<unsigned char>(input[i]) == 0xED &&
            (static_cast<unsigned char>(input[i + 1]) & 0xF0) == 0xB0)
        {
            const unsigned char d0 = static_cast<unsigned char>(input[i]);
            const unsigned char d1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char d2 = static_cast<unsigned char>(input[i + 2]);
            const uint32_t low = ((d0 & 0x0F) << 12) | ((d1 & 0x3F) << 6) | (d2 & 0x3F);
            if (low >= 0xDC00 && low <= 0xDFFF)
            {
                unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                i += 3;
            }
        }
        emit(unit);
    }
    return out;
}

jstring NewJavaString(JNIEnv* env, const std::string& utf8)
{
    const std::string modified = ToModifiedUtf8(utf8);
    return env->NewStringUTF(modified.c_str());
}

std::string JavaStringToUtf8(JNIEnv* env, jstring value)
{
    if (!env || !value)
        return {};
    const char* chars = env->GetStringUTFChars(value, nullptr);
    if (!chars)
    {
        if (env->ExceptionCheck())
            env->ExceptionClear();
        return {};
    }
    std::string result = FromModifiedUtf8(chars);
    env->ReleaseStringUTFChars(value, chars);
    return result;
}

jobjectArray NewStringArray(JNIEnv* env, const std::vector<std::string>& values)
{
    jclass stringClass = env->FindClass("java/lang/String");
    if (!stringClass)
    {
        env->ExceptionClear();
        return nullptr;
    }
    jobjectArray array =
        env->NewObjectArray(static_cast<jsize>(values.size()), stringClass, nullptr);
    env->DeleteLocalRef(stringClass);
    if (!array)
    {
        env->ExceptionClear();
        return nullptr;
    }
    for (size_t i = 0; i < values.size(); ++i)
    {
        jstring item = NewJavaString(env, values[i]);
        if (!item)
        {
            env->ExceptionClear();
            env->DeleteLocalRef(array);
            return nullptr;
        }
        env->SetObjectArrayElement(array, static_cast<jsize>(i), item);
        env->DeleteLocalRef(item);
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            env->DeleteLocalRef(array);
            return nullptr;
        }
    }
    return array;
}

bool AcquireHost(uint64_t gen,
                 JNIEnv* env,
                 jobject& activity,
                 jclass& bridgeClass,
                 HostMethods& methods)
{
    if (!env || gen == 0 || activeGeneration.load(std::memory_order_acquire) != gen)
        return false;
    std::lock_guard<std::mutex> lock(hostMutex);
    if (activeGeneration.load(std::memory_order_acquire) != gen || !activityRef ||
        !bridgeClassRef)
        return false;
    activity = env->NewLocalRef(activityRef);
    if (!activity)
    {
        env->ExceptionClear();
        return false;
    }
    bridgeClass = static_cast<jclass>(env->NewLocalRef(bridgeClassRef));
    if (!bridgeClass)
    {
        env->ExceptionClear();
        env->DeleteLocalRef(activity);
        activity = nullptr;
        return false;
    }
    methods = cachedMethods;
    return true;
}

template <typename Call>
bool WithHost(uint64_t gen, Call call)
{
    if (!gen)
        return false;
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env)
        return false;
    jobject activity = nullptr;
    jclass bridgeClass = nullptr;
    HostMethods methods;
    if (!AcquireHost(gen, env, activity, bridgeClass, methods))
        return false;
    bool ok = false;
    try
    {
        ok = call(env, activity, bridgeClass, methods);
    }
    catch (...)
    {
        ok = false;
    }
    if (env->ExceptionCheck())
    {
        env->ExceptionClear();
        ok = false;
    }
    env->DeleteLocalRef(bridgeClass);
    env->DeleteLocalRef(activity);
    return ok;
}

bool OpenUrlWithActivity(const char* url)
{
    if (!url || !*url)
        return false;
    const uint64_t gen = activeGeneration.load(std::memory_order_acquire);
    if (!gen)
        return false;
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    if (!env)
        return false;
    jobject activity = nullptr;
    jclass bridgeClass = nullptr;
    HostMethods methods;
    if (!AcquireHost(gen, env, activity, bridgeClass, methods))
        return false;
    env->DeleteLocalRef(bridgeClass);

    bool ok = false;
    jclass uriClass = nullptr;
    jclass intentClass = nullptr;
    jclass activityClass = nullptr;
    jstring jUrl = nullptr;
    jstring jAction = nullptr;
    jobject uri = nullptr;
    jobject intent = nullptr;
    do
    {
        uriClass = env->FindClass("android/net/Uri");
        if (!uriClass)
            break;
        jmethodID parse = env->GetStaticMethodID(
            uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
        if (!parse)
            break;
        jUrl = NewJavaString(env, url);
        if (!jUrl)
            break;
        uri = env->CallStaticObjectMethod(uriClass, parse, jUrl);
        if (env->ExceptionCheck() || !uri)
            break;
        intentClass = env->FindClass("android/content/Intent");
        if (!intentClass)
            break;
        jmethodID ctor =
            env->GetMethodID(intentClass, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V");
        if (!ctor)
            break;
        jAction = env->NewStringUTF("android.intent.action.VIEW");
        if (!jAction)
            break;
        intent = env->NewObject(intentClass, ctor, jAction, uri);
        if (env->ExceptionCheck() || !intent)
            break;
        activityClass = env->GetObjectClass(activity);
        if (!activityClass)
            break;
        jmethodID startActivity =
            env->GetMethodID(activityClass, "startActivity", "(Landroid/content/Intent;)V");
        if (!startActivity)
            break;
        env->CallVoidMethod(activity, startActivity, intent);
        if (env->ExceptionCheck())
            break;
        ok = true;
    } while (false);
    if (env->ExceptionCheck())
        env->ExceptionClear();
    if (activityClass)
        env->DeleteLocalRef(activityClass);
    if (intent)
        env->DeleteLocalRef(intent);
    if (jAction)
        env->DeleteLocalRef(jAction);
    if (uri)
        env->DeleteLocalRef(uri);
    if (jUrl)
        env->DeleteLocalRef(jUrl);
    if (intentClass)
        env->DeleteLocalRef(intentClass);
    if (uriClass)
        env->DeleteLocalRef(uriClass);
    env->DeleteLocalRef(activity);
    if (!ok)
        krkrwgpu3::native::LogError("kr_platform_open_url: failed to launch %s", url);
    return ok;
}

class AndroidHostUiBackend final : public krkrwgpu3::hostui::Backend
{
public:
    bool ShowInput(uint64_t request,
                   const std::string& title,
                   const std::string& prompt,
                   const std::string& text,
                   const std::vector<std::string>& buttons) override
    {
        const uint64_t gen = activeGeneration.load(std::memory_order_acquire);
        if (!gen || request == 0)
            return false;
        return WithHost(gen, [&](JNIEnv* env, jobject activity, jclass bridgeClass,
                                 const HostMethods& methods) {
            jstring jTitle = NewJavaString(env, title);
            jstring jPrompt = NewJavaString(env, prompt);
            jstring jText = NewJavaString(env, text);
            jobjectArray jButtons = NewStringArray(env, buttons);
            bool ok = jTitle && jPrompt && jText && jButtons;
            if (ok)
            {
                env->CallStaticVoidMethod(bridgeClass, methods.showInputBox, activity,
                                          static_cast<jlong>(request), jTitle, jPrompt, jText,
                                          jButtons);
                ok = !env->ExceptionCheck();
            }
            if (jButtons)
                env->DeleteLocalRef(jButtons);
            if (jText)
                env->DeleteLocalRef(jText);
            if (jPrompt)
                env->DeleteLocalRef(jPrompt);
            if (jTitle)
                env->DeleteLocalRef(jTitle);
            return ok;
        });
    }

    bool ShowMessage(uint64_t request,
                     const std::string& title,
                     const std::string& text,
                     const std::vector<std::string>& buttons) override
    {
        const uint64_t gen = activeGeneration.load(std::memory_order_acquire);
        if (!gen || request == 0)
            return false;
        return WithHost(gen, [&](JNIEnv* env, jobject activity, jclass bridgeClass,
                                 const HostMethods& methods) {
            jstring jTitle = NewJavaString(env, title);
            jstring jText = NewJavaString(env, text);
            jobjectArray jButtons = NewStringArray(env, buttons);
            bool ok = jTitle && jText && jButtons;
            if (ok)
            {
                env->CallStaticVoidMethod(bridgeClass, methods.showMessageBox, activity,
                                          static_cast<jlong>(request), jTitle, jText, jButtons);
                ok = !env->ExceptionCheck();
            }
            if (jButtons)
                env->DeleteLocalRef(jButtons);
            if (jText)
                env->DeleteLocalRef(jText);
            if (jTitle)
                env->DeleteLocalRef(jTitle);
            return ok;
        });
    }

    bool ShowMenu(uint64_t request,
                  int x,
                  int y,
                  const std::vector<std::string>& captions,
                  const std::vector<int>& types,
                  const std::vector<bool>& checked) override
    {
        const uint64_t gen = activeGeneration.load(std::memory_order_acquire);
        if (!gen || request == 0)
            return false;
        return WithHost(gen, [&](JNIEnv* env, jobject activity, jclass bridgeClass,
                                 const HostMethods& methods) {
            jobjectArray jCaptions = NewStringArray(env, captions);
            jintArray jTypes = nullptr;
            jbooleanArray jChecked = nullptr;
            bool ok = jCaptions != nullptr;
            if (ok)
            {
                const jsize count = static_cast<jsize>(types.size());
                jTypes = env->NewIntArray(count);
                if (!jTypes)
                {
                    env->ExceptionClear();
                    ok = false;
                }
                else if (count > 0)
                {
                    std::vector<jint> copy(static_cast<size_t>(count));
                    for (jsize i = 0; i < count; ++i)
                        copy[static_cast<size_t>(i)] =
                            static_cast<jint>(types[static_cast<size_t>(i)]);
                    env->SetIntArrayRegion(jTypes, 0, count, copy.data());
                }
            }
            if (ok)
            {
                const jsize checkCount = static_cast<jsize>(checked.size());
                jChecked = env->NewBooleanArray(checkCount);
                if (!jChecked)
                {
                    env->ExceptionClear();
                    ok = false;
                }
                else if (checkCount > 0)
                {
                    std::vector<jboolean> copy(static_cast<size_t>(checkCount));
                    for (jsize i = 0; i < checkCount; ++i)
                        copy[static_cast<size_t>(i)] =
                            checked[static_cast<size_t>(i)] ? JNI_TRUE : JNI_FALSE;
                    env->SetBooleanArrayRegion(jChecked, 0, checkCount, copy.data());
                }
            }
            if (ok && env->ExceptionCheck())
            {
                env->ExceptionClear();
                ok = false;
            }
            if (ok)
            {
                env->CallStaticVoidMethod(bridgeClass, methods.showMenu, activity,
                                          static_cast<jlong>(request), static_cast<jint>(x),
                                          static_cast<jint>(y), jCaptions, jTypes, jChecked);
                ok = !env->ExceptionCheck();
            }
            if (jChecked)
                env->DeleteLocalRef(jChecked);
            if (jTypes)
                env->DeleteLocalRef(jTypes);
            if (jCaptions)
                env->DeleteLocalRef(jCaptions);
            return ok;
        });
    }

    bool ShowFile(uint64_t request,
                  int mode,
                  const std::string& title,
                  const std::string& initial) override
    {
        const uint64_t gen = activeGeneration.load(std::memory_order_acquire);
        if (!gen || request == 0)
            return false;
        return WithHost(gen, [&](JNIEnv* env, jobject activity, jclass bridgeClass,
                                 const HostMethods& methods) {
            jstring jTitle = NewJavaString(env, title);
            jstring jInitial = NewJavaString(env, initial);
            bool ok = jTitle && jInitial;
            if (ok)
            {
                env->CallStaticVoidMethod(bridgeClass, methods.showFileDialog, activity,
                                          static_cast<jlong>(request), static_cast<jint>(mode),
                                          jTitle, jInitial);
                ok = !env->ExceptionCheck();
            }
            if (jInitial)
                env->DeleteLocalRef(jInitial);
            if (jTitle)
                env->DeleteLocalRef(jTitle);
            return ok;
        });
    }

    void CancelAll() override
    {
        const uint64_t gen = activeGeneration.load(std::memory_order_acquire);
        if (!gen)
            return;
        WithHost(gen, [](JNIEnv* env, jobject activity, jclass bridgeClass,
                         const HostMethods& methods) {
            if (!methods.cancelAll)
                return false;
            env->CallStaticVoidMethod(bridgeClass, methods.cancelAll, activity);
            return !env->ExceptionCheck();
        });
    }

    void Dismiss(uint64_t request) override
    {
        const uint64_t gen = activeGeneration.load(std::memory_order_acquire);
        if (!gen || request == 0)
            return;
        WithHost(gen, [&](JNIEnv* env, jobject activity, jclass bridgeClass,
                          const HostMethods& methods) {
            if (!methods.cancelRequest)
                return false;
            env->CallStaticVoidMethod(bridgeClass, methods.cancelRequest, activity,
                                      static_cast<jlong>(request));
            return !env->ExceptionCheck();
        });
    }
};

AndroidHostUiBackend& BackendInstance()
{
    static AndroidHostUiBackend backend;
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

namespace krkrwgpu3
{
namespace androidhost
{
bool AttachHost(JNIEnv* env, jobject activity, jobject assetManagerObj)
{
    if (!env || !activity)
        return false;
    JavaVM* vm = nullptr;
    if (env->GetJavaVM(&vm) != JNI_OK || !vm)
        return false;
    AAssetManager* manager =
        assetManagerObj ? AAssetManager_fromJava(env, assetManagerObj) : nullptr;
    jclass cls = env->FindClass("org/tvp/krkrwgpu3/HostUiBridge");
    if (!cls)
    {
        env->ExceptionClear();
        krkrwgpu3::native::LogError("AttachHost: HostUiBridge class not found");
        return false;
    }
    HostMethods methods;
    auto find = [env, cls](const char* name, const char* signature) -> jmethodID {
        jmethodID id = env->GetStaticMethodID(cls, name, signature);
        if (!id && env->ExceptionCheck())
            env->ExceptionClear();
        return id;
    };
    methods.showInputBox =
        find("showInputBox",
             "(Landroid/app/Activity;JLjava/lang/String;Ljava/lang/String;Ljava/lang/String;"
             "[Ljava/lang/String;)V");
    methods.showMessageBox =
        find("showMessageBox",
             "(Landroid/app/Activity;JLjava/lang/String;Ljava/lang/String;[Ljava/lang/String;)V");
    methods.showMenu =
        find("showMenu", "(Landroid/app/Activity;JII[Ljava/lang/String;[I[Z)V");
    methods.showFileDialog =
        find("showFileDialog",
             "(Landroid/app/Activity;JILjava/lang/String;Ljava/lang/String;)V");
    methods.cancelAll = find("cancelAll", "(Landroid/app/Activity;)V");
    methods.cancelRequest = find("cancelRequest", "(Landroid/app/Activity;J)V");
    if (!methods.showInputBox || !methods.showMessageBox || !methods.showMenu ||
        !methods.showFileDialog || !methods.cancelAll)
    {
        env->DeleteLocalRef(cls);
        krkrwgpu3::native::LogError("AttachHost: HostUiBridge method cache failed");
        return false;
    }
    jobject newActivity = env->NewGlobalRef(activity);
    jclass newClass = static_cast<jclass>(env->NewGlobalRef(cls));
    env->DeleteLocalRef(cls);
    if (!newActivity || !newClass)
    {
        if (newActivity)
            env->DeleteGlobalRef(newActivity);
        if (newClass)
            env->DeleteGlobalRef(newClass);
        env->ExceptionClear();
        return false;
    }
    // Release the previous host's pending waits before replacing its reference.
    krkrwgpu3::hostui::CancelAllRequests();
    jobject oldActivity = nullptr;
    jclass oldClass = nullptr;
    {
        std::lock_guard<std::mutex> lock(hostMutex);
        oldActivity = activityRef;
        oldClass = bridgeClassRef;
        activityRef = newActivity;
        bridgeClassRef = newClass;
        cachedMethods = methods;
        hostVm.store(vm, std::memory_order_release);
        assetManager.store(manager, std::memory_order_release);
        uint64_t gen = nextGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
        if (gen == 0)
            gen = nextGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
        activeGeneration.store(gen, std::memory_order_release);
    }
    if (oldActivity)
        env->DeleteGlobalRef(oldActivity);
    if (oldClass)
        env->DeleteGlobalRef(oldClass);
    return true;
}

void ReleaseHost(JNIEnv* env, jobject activity)
{
    if (activity)
    {
        bool matches = false;
        {
            std::lock_guard<std::mutex> lock(hostMutex);
            matches = activityRef != nullptr && env && env->IsSameObject(activity, activityRef);
        }
        if (!matches)
            return;
    }
    // Clear local waits and ask the still-active host to dismiss its dialogs
    // before invalidating the generation; late Java callbacks then find no
    // pending request or an inactive host.
    krkrwgpu3::hostui::CancelAllRequests();
    jobject oldActivity = nullptr;
    jclass oldClass = nullptr;
    {
        std::lock_guard<std::mutex> lock(hostMutex);
        if (activity && env && !env->IsSameObject(activity, activityRef))
            return;
        if (!activityRef && !bridgeClassRef)
            return;
        oldActivity = activityRef;
        oldClass = bridgeClassRef;
        activityRef = nullptr;
        bridgeClassRef = nullptr;
        cachedMethods = {};
    }
    activeGeneration.store(0, std::memory_order_release);
    assetManager.store(nullptr, std::memory_order_release);
    auto eraseRefs = [&](JNIEnv* jni) {
        if (!jni)
            return;
        if (oldActivity)
            jni->DeleteGlobalRef(oldActivity);
        if (oldClass)
            jni->DeleteGlobalRef(oldClass);
    };
    if (env)
    {
        eraseRefs(env);
    }
    else
    {
        ScopedEnv scoped;
        eraseRefs(scoped.get());
    }
}

void ReleaseHost()
{
    ReleaseHost(nullptr, nullptr);
}

AAssetManager* AssetManager()
{
    return assetManager.load(std::memory_order_acquire);
}
} // namespace androidhost
} // namespace krkrwgpu3

extern "C" bool kr_platform_open_url(const char* url)
{
    return OpenUrlWithActivity(url);
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_krkrwgpu3_HostUiBridge_nativeOnUiResult(JNIEnv* env,
                                                    jclass,
                                                    jlong request,
                                                    jint kind,
                                                    jint code,
                                                    jstring text)
{
    if (!env || request <= 0)
        return;
    if (activeGeneration.load(std::memory_order_acquire) == 0)
        return;
    if (!krkrwgpu3::hostui::IsValidKind(static_cast<int>(kind)))
        return;
    std::string value;
    if (text)
        value = JavaStringToUtf8(env, text);
    krkrwgpu3::hostui::CompleteRequest(static_cast<int>(kind), static_cast<uint64_t>(request),
                                      static_cast<int>(code), value);
}
