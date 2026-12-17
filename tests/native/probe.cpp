#include "krwg.h"
#include <android/native_window_jni.h>

struct Owner
{
    ANativeWindow* window;
    KrOutput* output;
    ~Owner()
    {
        krwg_close(output);
        ANativeWindow_release(window);
    }
};

extern "C" JNIEXPORT jlong JNICALL
Java_org_tvp_nativewgpu_Probe_open(JNIEnv* env, jclass, jobject surface, jint w, jint h)
{
    auto* window = ANativeWindow_fromSurface(env, surface);
    if (!window)
        return 0;
    auto* owner = new Owner{window, krwg_open(window, w, h)};
    if (!owner->output)
    {
        delete owner;
        return 0;
    }
    return reinterpret_cast<jlong>(owner);
}

extern "C" JNIEXPORT jint JNICALL Java_org_tvp_nativewgpu_Probe_draw(JNIEnv*,
                                                                     jclass,
                                                                     jlong ptr,
                                                                     jint q)
{
    auto* output = reinterpret_cast<Owner*>(ptr)->output;
    constexpr uint8_t pixels[] = {255, 0, 0,   255, 0,   255, 0,   255,
                                  0,   0, 255, 255, 255, 255, 255, 255};
    constexpr uint8_t yellow[] = {255, 255, 0, 255};
    const bool ok =
        q < 0 ? krwg_upload(output, 1, 2, 2, 0, 0, 2, 2, 8, pixels, sizeof(pixels))
              : krwg_upload(output, 1, 2, 2, q % 2, q / 2, 1, 1, 4, yellow, sizeof(yellow));
    const KrLayer layer{1, {0, 0, 1, 1}, 0};
    return ok ? krwg_present(output, &layer, 1) : -1;
}

extern "C" JNIEXPORT void JNICALL Java_org_tvp_nativewgpu_Probe_close(JNIEnv*, jclass, jlong ptr)
{
    delete reinterpret_cast<Owner*>(ptr);
}
