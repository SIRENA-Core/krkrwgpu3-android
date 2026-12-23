#include "native_jni.h"

#include "common/EngineEvent.h"
#include "common/EngineSession.h"
#include "common/PlatformPump.h"
#include "native_internal.h"

#include "common/PlatformServices.h"

#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>

#include <atomic>
#include <cstdint>
#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
struct HostMethods
{
    jmethodID showInputBox = nullptr;
    jmethodID showMessageBox = nullptr;
    jmethodID showMenu = nullptr;
    jmethodID showFileDialog = nullptr;
    jmethodID showIme = nullptr;
    jmethodID requestSoftware = nullptr;
    jmethodID dismissRequest = nullptr;
    jmethodID cancelAll = nullptr;
};

std::atomic<JavaVM*> hostVm{nullptr};
std::atomic<uint64_t> hostGeneration{0};
std::atomic<uint64_t> nextGeneration{0};
std::atomic<bool> engineStarted{false};

std::mutex hostMutex;
jobject activityRef = nullptr;
jobject assetsRef = nullptr;
jclass activityClassRef = nullptr;
HostMethods cachedMethods;

std::mutex engineMutex;
std::thread engineThread;

void ReapEngineThreadAsync()
{
    std::thread old;
    {
        std::lock_guard<std::mutex> lock(engineMutex);
        old = std::move(engineThread);
    }
    if (!old.joinable())
        return;
    std::thread joiner([thread = std::move(old)]() mutable {
        if (thread.joinable())
            thread.join();
    });
    joiner.detach();
}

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
        // Modified UTF-8 encodes supplementary characters as a CESU-8 surrogate
        // pair; combine it into a standard UTF-8 code point.
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 2 < input.size() &&
            static_cast<unsigned char>(input[i]) == 0xED &&
            (static_cast<unsigned char>(input[i + 1]) & 0xF0) == 0xB0)
        {
            const unsigned char d0 = static_cast<unsigned char>(input[i]);
            const unsigned char d1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char d2 = static_cast<unsigned char>(input[i + 2]);
            const uint32_t low =
                ((d0 & 0x0F) << 12) | ((d1 & 0x3F) << 6) | (d2 & 0x3F);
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

bool AcquireActivity(uint64_t gen, krhost::ScopedEnv& scoped, jobject& activity,
                     HostMethods& methods)
{
    if (!krhost::IsGenerationActive(gen))
        return false;
    JNIEnv* env = scoped.get();
    if (!env)
        return false;
    std::lock_guard<std::mutex> lock(hostMutex);
    if (hostGeneration.load() != gen || !activityRef)
        return false;
    activity = env->NewLocalRef(activityRef);
    if (!activity)
        return false;
    methods = cachedMethods;
    return true;
}

// Opens an ACTION_VIEW Intent for the patch URL on the currently attached
// Activity. Returns false when no active host generation/Activity is
// available or any JNI step fails; the caller logs the explicit failure.
bool OpenUrlWithHost(const char* url)
{
    if (!url || !*url)
        return false;
    const uint64_t gen = hostGeneration.load(std::memory_order_acquire);
    if (!gen)
        return false;
    krhost::ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(gen, scoped, activity, methods))
        return false;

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
        jmethodID ctor = env->GetMethodID(
            intentClass, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V");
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
        jmethodID startActivity = env->GetMethodID(
            activityClass, "startActivity", "(Landroid/content/Intent;)V");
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
    return ok;
}
} // namespace

namespace krhost
{
ScopedEnv::ScopedEnv()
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
        attached_ = false;
        return;
    }
    if (status == JNI_EDETACHED &&
        vm->AttachCurrentThread(&current, nullptr) == JNI_OK && current)
    {
        vm_ = vm;
        env_ = current;
        attached_ = true;
    }
}

ScopedEnv::~ScopedEnv()
{
    if (attached_ && vm_)
        vm_->DetachCurrentThread();
}

uint64_t CurrentGeneration()
{
    return hostGeneration.load();
}

bool IsGenerationActive(uint64_t generation)
{
    return generation != 0 && hostGeneration.load() == generation;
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

bool CallJavaShowInputBox(uint64_t generation,
                          int64_t request,
                          const std::string& title,
                          const std::string& prompt,
                          const std::string& text,
                          const std::vector<std::string>& buttons)
{
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(generation, scoped, activity, methods))
        return false;
    jstring jTitle = nullptr;
    jstring jPrompt = nullptr;
    jstring jText = nullptr;
    jobjectArray jButtons = nullptr;
    bool ok = false;
    do
    {
        jTitle = NewJavaString(env, title);
        jPrompt = NewJavaString(env, prompt);
        jText = NewJavaString(env, text);
        jButtons = NewStringArray(env, buttons);
        if (!jTitle || !jPrompt || !jText || !jButtons)
            break;
        env->CallVoidMethod(activity, methods.showInputBox, static_cast<jlong>(generation),
                            static_cast<jlong>(request), jTitle, jPrompt, jText, jButtons);
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            break;
        }
        ok = true;
    } while (false);
    if (jTitle)
        env->DeleteLocalRef(jTitle);
    if (jPrompt)
        env->DeleteLocalRef(jPrompt);
    if (jText)
        env->DeleteLocalRef(jText);
    if (jButtons)
        env->DeleteLocalRef(jButtons);
    env->DeleteLocalRef(activity);
    return ok;
}

bool CallJavaShowMessageBox(uint64_t generation,
                            int64_t request,
                            const std::string& title,
                            const std::string& text,
                            const std::vector<std::string>& buttons)
{
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(generation, scoped, activity, methods))
        return false;
    jstring jTitle = nullptr;
    jstring jText = nullptr;
    jobjectArray jButtons = nullptr;
    bool ok = false;
    do
    {
        jTitle = NewJavaString(env, title);
        jText = NewJavaString(env, text);
        jButtons = NewStringArray(env, buttons);
        if (!jTitle || !jText || !jButtons)
            break;
        env->CallVoidMethod(activity, methods.showMessageBox, static_cast<jlong>(generation),
                            static_cast<jlong>(request), jTitle, jText, jButtons);
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            break;
        }
        ok = true;
    } while (false);
    if (jTitle)
        env->DeleteLocalRef(jTitle);
    if (jText)
        env->DeleteLocalRef(jText);
    if (jButtons)
        env->DeleteLocalRef(jButtons);
    env->DeleteLocalRef(activity);
    return ok;
}

bool CallJavaShowMenu(uint64_t generation,
                      int64_t request,
                      int x,
                      int y,
                      const std::vector<std::string>& captions,
                      const std::vector<int>& types,
                      const std::vector<bool>& checked)
{
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(generation, scoped, activity, methods))
        return false;
    jobjectArray jCaptions = nullptr;
    jintArray jTypes = nullptr;
    jbooleanArray jChecked = nullptr;
    bool ok = false;
    do
    {
        jCaptions = NewStringArray(env, captions);
        if (!jCaptions)
            break;
        const jsize count = static_cast<jsize>(types.size());
        jTypes = env->NewIntArray(count);
        if (!jTypes)
        {
            env->ExceptionClear();
            break;
        }
        if (count > 0)
        {
            std::vector<jint> copy(count);
            for (jsize i = 0; i < count; ++i)
                copy[static_cast<size_t>(i)] = static_cast<jint>(types[static_cast<size_t>(i)]);
            env->SetIntArrayRegion(jTypes, 0, count, copy.data());
        }
        const jsize checkCount = static_cast<jsize>(checked.size());
        jChecked = env->NewBooleanArray(checkCount);
        if (!jChecked)
        {
            env->ExceptionClear();
            break;
        }
        if (checkCount > 0)
        {
            std::vector<jboolean> copy(checkCount);
            for (jsize i = 0; i < checkCount; ++i)
                copy[static_cast<size_t>(i)] =
                    checked[static_cast<size_t>(i)] ? JNI_TRUE : JNI_FALSE;
            env->SetBooleanArrayRegion(jChecked, 0, checkCount, copy.data());
        }
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            break;
        }
        env->CallVoidMethod(activity, methods.showMenu, static_cast<jlong>(generation),
                            static_cast<jlong>(request), static_cast<jint>(x),
                            static_cast<jint>(y), jCaptions, jTypes, jChecked);
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            break;
        }
        ok = true;
    } while (false);
    if (jCaptions)
        env->DeleteLocalRef(jCaptions);
    if (jTypes)
        env->DeleteLocalRef(jTypes);
    if (jChecked)
        env->DeleteLocalRef(jChecked);
    env->DeleteLocalRef(activity);
    return ok;
}

bool CallJavaShowFileDialog(uint64_t generation,
                            int64_t request,
                            int mode,
                            const std::string& title,
                            const std::string& initial)
{
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(generation, scoped, activity, methods))
        return false;
    jstring jTitle = nullptr;
    jstring jInitial = nullptr;
    bool ok = false;
    do
    {
        jTitle = NewJavaString(env, title);
        jInitial = NewJavaString(env, initial);
        if (!jTitle || !jInitial)
            break;
        env->CallVoidMethod(activity, methods.showFileDialog, static_cast<jlong>(generation),
                            static_cast<jlong>(request), static_cast<jint>(mode), jTitle, jInitial);
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            break;
        }
        ok = true;
    } while (false);
    if (jTitle)
        env->DeleteLocalRef(jTitle);
    if (jInitial)
        env->DeleteLocalRef(jInitial);
    env->DeleteLocalRef(activity);
    return ok;
}

bool CallJavaShowIme(uint64_t generation, bool show)
{
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(generation, scoped, activity, methods))
        return false;
    env->CallVoidMethod(activity, methods.showIme, static_cast<jlong>(generation),
                        show ? JNI_TRUE : JNI_FALSE);
    bool ok = !env->ExceptionCheck();
    if (!ok)
        env->ExceptionClear();
    env->DeleteLocalRef(activity);
    return ok;
}

bool CallJavaRequestSoftwareOutput(uint64_t generation)
{
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(generation, scoped, activity, methods))
        return false;
    env->CallVoidMethod(activity, methods.requestSoftware, static_cast<jlong>(generation));
    bool ok = !env->ExceptionCheck();
    if (!ok)
        env->ExceptionClear();
    env->DeleteLocalRef(activity);
    return ok;
}

bool CallJavaCancelAll(uint64_t generation)
{
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(generation, scoped, activity, methods))
        return false;
    env->CallVoidMethod(activity, methods.cancelAll, static_cast<jlong>(generation));
    bool ok = !env->ExceptionCheck();
    if (!ok)
        env->ExceptionClear();
    env->DeleteLocalRef(activity);
    return ok;
}

bool CallJavaDismissRequest(uint64_t generation, int64_t request)
{
    ScopedEnv scoped;
    JNIEnv* env = scoped.get();
    jobject activity = nullptr;
    HostMethods methods;
    if (!AcquireActivity(generation, scoped, activity, methods))
        return false;
    env->CallVoidMethod(activity, methods.dismissRequest, static_cast<jlong>(generation),
                        static_cast<jlong>(request));
    bool ok = !env->ExceptionCheck();
    if (!ok)
        env->ExceptionClear();
    env->DeleteLocalRef(activity);
    return ok;
}
} // namespace krhost

extern "C" bool kr_platform_open_url(const char* url)
{
    return OpenUrlWithHost(url);
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeDefaultRenderer(JNIEnv* env, jclass)
{
    if (!env)
        return nullptr;
#if defined(KR_ENABLE_WGPU)
    jstring result = env->NewStringUTF("wgpu");
#else
    jstring result = env->NewStringUTF("software");
#endif
    if (!result && env->ExceptionCheck())
        env->ExceptionClear();
    return result;
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeHostAttach(JNIEnv* env,
                                                              jobject thiz,
                                                              jobject assets)
{
    if (!env || !thiz || !assets)
        return 0;
    JavaVM* vm = nullptr;
    if (env->GetJavaVM(&vm) != JNI_OK || !vm)
        return 0;
    AAssetManager* manager = AAssetManager_fromJava(env, assets);
    if (!manager)
        return 0;
    jclass cls = env->GetObjectClass(thiz);
    if (!cls)
    {
        env->ExceptionClear();
        return 0;
    }
    HostMethods methods;
    auto method = [env, cls](const char* name, const char* signature) -> jmethodID {
        jmethodID id = env->GetMethodID(cls, name, signature);
        if (!id && env->ExceptionCheck())
            env->ExceptionClear();
        return id;
    };
    methods.showInputBox = method(
        "hostShowInputBox",
        "(JJLjava/lang/String;Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;)V");
    methods.showMessageBox = method(
        "hostShowMessageBox",
        "(JJLjava/lang/String;Ljava/lang/String;[Ljava/lang/String;)V");
    methods.showMenu = method("hostShowMenu", "(JJII[Ljava/lang/String;[I[Z)V");
    methods.showFileDialog = method(
        "hostShowFileDialog", "(JJILjava/lang/String;Ljava/lang/String;)V");
    methods.showIme = method("hostShowIme", "(JZ)V");
    methods.requestSoftware = method("hostRequestSoftwareOutput", "(J)V");
    methods.dismissRequest = method("hostDismissRequest", "(JJ)V");
    methods.cancelAll = method("hostCancelAll", "(J)V");
    if (!methods.showInputBox || !methods.showMessageBox || !methods.showMenu ||
        !methods.showFileDialog || !methods.showIme || !methods.requestSoftware ||
        !methods.dismissRequest || !methods.cancelAll)
    {
        env->ExceptionClear();
        env->DeleteLocalRef(cls);
        krkrwgpu3::native::LogError("Native host method cache failed");
        return 0;
    }
    jobject newActivity = env->NewGlobalRef(thiz);
    jobject newAssets = env->NewGlobalRef(assets);
    jclass newClass = static_cast<jclass>(env->NewGlobalRef(cls));
    env->DeleteLocalRef(cls);
    if (!newActivity || !newAssets || !newClass)
    {
        if (newActivity)
            env->DeleteGlobalRef(newActivity);
        if (newAssets)
            env->DeleteGlobalRef(newAssets);
        if (newClass)
            env->DeleteGlobalRef(newClass);
        env->ExceptionClear();
        return 0;
    }

    ReapEngineThreadAsync();
    {
        std::lock_guard<std::mutex> lock(hostMutex);
        if (activityRef)
            env->DeleteGlobalRef(activityRef);
        if (assetsRef)
            env->DeleteGlobalRef(assetsRef);
        if (activityClassRef)
            env->DeleteGlobalRef(activityClassRef);
        activityRef = newActivity;
        assetsRef = newAssets;
        activityClassRef = newClass;
        cachedMethods = methods;
    }
    hostVm.store(vm, std::memory_order_release);
    krhost::SetAssetManager(manager);
    engineStarted.store(false);
    uint64_t gen = nextGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    if (gen == 0)
        gen = nextGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    hostGeneration.store(gen, std::memory_order_release);
    return static_cast<jlong>(gen);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeHostStart(JNIEnv* env,
                                                             jobject,
                                                             jlong gen,
                                                             jobjectArray argv)
{
    if (!env || gen <= 0 || !krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return JNI_FALSE;
    if (!argv)
        return JNI_FALSE;
    if (engineStarted.exchange(true))
        return JNI_FALSE;
    const jsize count = env->GetArrayLength(argv);
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(count > 0 ? count : 0));
    for (jsize i = 0; i < count; ++i)
    {
        jstring value = static_cast<jstring>(env->GetObjectArrayElement(argv, i));
        if (value)
        {
            args.push_back(krhost::JavaStringToUtf8(env, value));
            env->DeleteLocalRef(value);
        }
        else
        {
            if (env->ExceptionCheck())
                env->ExceptionClear();
            args.emplace_back();
        }
    }
    ReapEngineThreadAsync();
    try
    {
        engineThread = std::thread([gen, args = std::move(args)]() mutable {
            krhost::RunNativeEngine(static_cast<uint64_t>(gen), std::move(args));
        });
    }
    catch (const std::exception& error)
    {
        krkrwgpu3::native::LogError("Native host thread create failed: %s",
                                   error.what());
        engineStarted.store(false);
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeHostDestroy(JNIEnv* env,
                                                               jobject,
                                                               jlong gen)
{
    if (gen <= 0)
        return;
    if (!krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    krkrwgpu3::RequestSessionStop();
    uint64_t expected = static_cast<uint64_t>(gen);
    hostGeneration.compare_exchange_strong(expected, 0);
    krhost::SetAssetManager(nullptr);
    if (env)
    {
        std::lock_guard<std::mutex> lock(hostMutex);
        if (activityRef)
        {
            env->DeleteGlobalRef(activityRef);
            activityRef = nullptr;
        }
        if (assetsRef)
        {
            env->DeleteGlobalRef(assetsRef);
            assetsRef = nullptr;
        }
        if (activityClassRef)
        {
            env->DeleteGlobalRef(activityClassRef);
            activityClassRef = nullptr;
        }
        cachedMethods = {};
    }
    ReapEngineThreadAsync();
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativePointer(JNIEnv*,
                                                           jobject,
                                                           jlong gen,
                                                           jint phase,
                                                           jint deviceId,
                                                           jint pointerId,
                                                           jfloat x,
                                                           jfloat y,
                                                           jlong timestampNs)
{
    if (!krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    krkrwgpu3::EngineEvent event;
    switch (phase)
    {
        case 0:
            event.type = krkrwgpu3::EventType::PointerDown;
            event.phase = krkrwgpu3::InputPhase::Down;
            break;
        case 1:
            event.type = krkrwgpu3::EventType::PointerMove;
            event.phase = krkrwgpu3::InputPhase::Move;
            break;
        case 2:
            event.type = krkrwgpu3::EventType::PointerUp;
            event.phase = krkrwgpu3::InputPhase::Up;
            break;
        case 3:
            event.type = krkrwgpu3::EventType::PointerCancel;
            event.phase = krkrwgpu3::InputPhase::Cancel;
            break;
        default:
            return;
    }
    event.timestampNs = timestampNs > 0 ? static_cast<uint64_t>(timestampNs)
                                        : krkrwgpu3::platform::NowNs();
    event.deviceId = static_cast<uint32_t>(deviceId);
    event.pointerId = static_cast<uint32_t>(pointerId);
    event.space = krkrwgpu3::CoordinateSpace::Normalized;
    event.x = x;
    event.y = y;
    krhost::PostEngineEvent(event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeKey(JNIEnv*,
                                                       jobject,
                                                       jlong gen,
                                                       jboolean down,
                                                       jint scancode)
{
    if (!krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    krkrwgpu3::EngineEvent event;
    event.type = down ? krkrwgpu3::EventType::KeyDown : krkrwgpu3::EventType::KeyUp;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    event.keycode = scancode;
    event.scancode = scancode;
    event.mod = 0;
    krhost::PostEngineEvent(event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeText(JNIEnv* env,
                                                        jobject,
                                                        jlong gen,
                                                        jstring text)
{
    if (!env || !text || !krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    std::string value = krhost::JavaStringToUtf8(env, text);
    if (value.empty())
        return;
    krkrwgpu3::EngineEvent event;
    event.type = krkrwgpu3::EventType::TextInput;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    event.text = std::move(value);
    krhost::PostEngineEvent(event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeBack(JNIEnv*,
                                                        jobject,
                                                        jlong gen)
{
    if (!krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    krkrwgpu3::EngineEvent event;
    event.type = krkrwgpu3::EventType::Close;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    krhost::PostEngineEvent(event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeForeground(JNIEnv*,
                                                              jobject,
                                                              jlong gen,
                                                              jboolean foreground)
{
    if (!krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    krkrwgpu3::EngineEvent event;
    event.type = foreground ? krkrwgpu3::EventType::EnterForeground
                            : krkrwgpu3::EventType::EnterBackground;
    event.timestampNs = krkrwgpu3::platform::NowNs();
    krhost::PostEngineEvent(event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_nativehost_NativeEngineActivity_nativeSurface(JNIEnv*,
                                                           jobject,
                                                           jlong gen,
                                                           jint width,
                                                           jint height,
                                                           jboolean destroyed)
{
    if (!krhost::IsGenerationActive(static_cast<uint64_t>(gen)))
        return;
    krhost::UpdateSurface(static_cast<int>(width), static_cast<int>(height), destroyed != 0);
}
