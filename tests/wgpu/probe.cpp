#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <android/log.h>
#include <android/native_window.h>
#include <jni.h>
#include <android/hardware_buffer.h>
#include <media/NdkImageReader.h>
#include <memory>
#include <cstring>
#include <android/native_window_jni.h>
#include <atomic>
#include <mutex>
#include <deque>

extern "C"
{
    struct Probe;
    Probe* probe_create();
    int32_t probe_surface(const Probe*, void*);
    void probe_destroy(Probe*);
    int32_t probe_present(const Probe*, void*, uint32_t, uint32_t, uint64_t);

    void probe_log(const char* message)
    {
        __android_log_write(ANDROID_LOG_INFO, "SurfaceProbe", message);
    }
}

namespace
{
struct Output
{
    uint64_t id;
    jobject surface;
    ANativeWindow* window;
    uint32_t width, height;
};

// The UI and SDLThread share only the mailbox. Neither holds its lock while
// entering Android, SDL or wgpu. Retired outputs always drain on SDLThread.
std::mutex mailbox;
std::deque<Output> pending;
std::atomic<uint64_t> current{0};
std::atomic<int> phase{0};
std::atomic<bool> gone{false};
uint64_t serial = 0;
bool stopped = false;
int finishAt = 4;

bool Take(Output& output)
{
    std::lock_guard<std::mutex> lock(mailbox);
    if (pending.empty())
        return false;
    output = pending.front();
    pending.pop_front();
    return true;
}

void Release(JNIEnv* env, const Output& output)
{
    ANativeWindow_release(output.window);
    jclass cls = env->GetObjectClass(output.surface);
    env->CallVoidMethod(output.surface, env->GetMethodID(cls, "release", "()V"));
    env->DeleteLocalRef(cls);
    env->DeleteGlobalRef(output.surface);
    probe_log("output retired");
}
} // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_org_tvp_wgputest_Probe_beginOutput(JNIEnv* env, jclass, jobject surface, jint w, jint h)
{
    if (!surface || w <= 0 || h <= 0)
        return 0;
    jobject ref = env->NewGlobalRef(surface);
    if (!ref)
        return 0;
    ANativeWindow* window = ANativeWindow_fromSurface(env, surface);
    if (window)
    {
        try
        {
            std::lock_guard<std::mutex> lock(mailbox);
            if (!stopped && !current.load() && pending.size() < 8)
            {
                pending.push_back({++serial, ref, window, uint32_t(w), uint32_t(h)});
                current.store(serial);
                return serial;
            }
        }
        catch (...)
        {
            probe_log("mailbox failed");
        }
        ANativeWindow_release(window);
    }
    env->DeleteGlobalRef(ref);
    return 0;
}

extern "C" JNIEXPORT void JNICALL Java_org_tvp_wgputest_Probe_endOutput(JNIEnv*, jclass, jlong id)
{
    uint64_t expected = id;
    if (id && current.compare_exchange_strong(expected, 0))
        probe_log("output closed");
}

extern "C" JNIEXPORT jint JNICALL Java_org_tvp_wgputest_Probe_checkpoint(JNIEnv*, jclass)
{
    return phase.load();
}

extern "C" JNIEXPORT void JNICALL Java_org_tvp_wgputest_Probe_activityGone(JNIEnv*, jclass)
{
    gone.store(true);
}

extern "C" bool probe_current(uint64_t id)
{
    return !id || current.load() == id;
}

// Test-only rendezvous. Keep the real acquired/submitted/configured objects
// alive until the framework revokes the generation. Never wait on the UI.
extern "C" bool probe_checkpoint(uint64_t id, int point)
{
    if (!id || id != uint64_t(point))
        return false;
    __android_log_print(ANDROID_LOG_INFO, "SurfaceProbe", "checkpoint %d", point);
    phase.store(point);
    const auto deadline = SDL_GetTicks() + 5000;
    while (SDL_GetTicks() < deadline)
    {
        if (!probe_current(id) && (point != finishAt || gone.load()))
        {
            SDL_Delay(200);
            probe_log("retiring revoked swapchain");
            return true;
        }
        SDL_Delay(2);
    }
    probe_log("checkpoint failed");
    return true;
}

// Private consumer owned exclusively by SDLThread. Scope order guarantees
// Surface -> ANativeWindow -> reader teardown outside the Activity barrier.
static bool CheckReader(Probe* probe, int w, int h)
{
    AImageReader* raw = nullptr;
    if (AImageReader_newWithUsage(w, h, AIMAGE_FORMAT_RGBA_8888,
                                  AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, 3, &raw) != AMEDIA_OK)
        return false;
    std::unique_ptr<AImageReader, decltype(&AImageReader_delete)> reader(raw, AImageReader_delete);
    ANativeWindow* window = nullptr;
    if (AImageReader_getWindow(raw, &window) != AMEDIA_OK || !window)
        return false;
    if (probe_present(probe, window, 0, h, 0) != -2 || probe_present(probe, window, w, h, 0))
        return false;
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        AImage* frame = nullptr;
        auto status = AImageReader_acquireNextImage(raw, &frame);
        if (status == AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE)
        {
            SDL_Delay(10);
            continue;
        }
        if (status != AMEDIA_OK || !frame)
            return false;
        std::unique_ptr<AImage, decltype(&AImage_delete)> image(frame, AImage_delete);
        int32_t stride = 0, step = 0;
        int length = 0;
        uint8_t* bytes = nullptr;
        if (AImage_getPlaneData(frame, 0, &bytes, &length) != AMEDIA_OK || !bytes ||
            AImage_getPlaneRowStride(frame, 0, &stride) != AMEDIA_OK ||
            AImage_getPlanePixelStride(frame, 0, &step) != AMEDIA_OK || step != 4 ||
            stride < 4 * w || length < int64_t(h - 1) * stride + 4 * w)
            return false;
        const uint8_t pixels[][4] = {
            {255, 0, 0, 255}, {0, 128, 0, 128}, {0, 0, 0, 0}, {0, 0, 255, 255}};
        bool matches = true;
        for (int i = 0; i < 4; ++i)
        {
            int x = i % 2 ? w - 1 : 0;
            int y = i / 2 ? h - 1 : 0;
            matches &= std::memcmp(bytes + y * stride + x * step, pixels[i], 4) == 0;
        }
        if (matches)
            return true;
    }
    return false;
}

int main(int argc, char** argv)
{
    if (argc == 2 && argv[1][0] >= '1' && argv[1][0] <= '4')
        finishAt = argv[1][0] - '0';
    __android_log_print(ANDROID_LOG_INFO, "SurfaceProbe", "finish phase %d", finishAt);
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        probe_log(SDL_GetError());
        return 1;
    }
    SDL_Window* window =
        SDL_CreateWindow("SurfaceProbe", 1280, 720, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!window)
    {
        probe_log(SDL_GetError());
        SDL_Quit();
        return 2;
    }
    // Adapter discovery, device work and readback are outside the lease.
    auto* probe = probe_create();
    if (probe)
        probe_log("offscreen passed");
    const bool verified = probe && CheckReader(probe, 128, 64) && CheckReader(probe, 64, 128);
    probe_log(verified ? "reader passed" : "reader failed");
    unsigned checked = 0;
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    bool running = probe != nullptr;
    Output output{};
    while (running)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_TERMINATING)
                running = false;
        }
        if (running && Take(output))
        {
            if (probe_current(output.id))
            {
                int result = probe_surface(probe, output.window);
                if (!result && probe_current(output.id))
                    result =
                        probe_present(probe, output.window, output.width, output.height, output.id);
                if (result || probe_current(output.id))
                {
                    probe_log("surface failed");
                    running = false;
                }
                else
                {
                    ++checked;
                    probe_log("surface passed");
                }
            }
            Release(env, output);
        }
        SDL_Delay(5);
    }
    {
        std::lock_guard<std::mutex> lock(mailbox);
        stopped = true;
    }
    while (Take(output))
        Release(env, output);
    probe_destroy(probe);
    SDL_DestroyWindow(window);
    SDL_Quit();
    probe_log(checked == unsigned(finishAt) ? "rebuild passed" : "rebuild failed");
    return verified && checked == unsigned(finishAt) ? 0 : 3;
}
