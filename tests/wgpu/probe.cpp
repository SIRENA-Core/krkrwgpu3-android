#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <android/log.h>
#include <android/native_window.h>
#include <jni.h>
#include <android/hardware_buffer.h>
#include <media/NdkImageReader.h>
#include <memory>
#include <cstring>
#include "sdl3/SurfaceGate.h"

extern "C"
{
    struct Probe;
    Probe* probe_create();
    int32_t probe_surface(const Probe*, void*);
    void probe_destroy(Probe*);
    int32_t probe_reader(const Probe*, void*, uint32_t, uint32_t);

    void probe_log(const char* message)
    {
        __android_log_write(ANDROID_LOG_INFO, "SurfaceProbe", message);
    }
}

static krkrsdl3::SurfaceGate gate;

extern "C" JNIEXPORT jlong JNICALL Java_org_tvp_wgputest_Probe_beginOutput(JNIEnv*, jclass)
{
    return gate.Create();
}

extern "C" JNIEXPORT void JNICALL Java_org_tvp_wgputest_Probe_endOutput(JNIEnv*, jclass, jlong id)
{
    gate.Destroy(id);
    probe_log("output closed");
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
    if (probe_reader(probe, window, 0, h) != -2 || probe_reader(probe, window, w, h))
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

int main(int, char**)
{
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
    uint64_t previous = 0;
    bool running = probe != nullptr;
    while (running)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_TERMINATING)
                running = false;
        }
        if (!running)
            break;
        const auto id = gate.Begin();
        if (id && id != previous)
        {
            const auto props = SDL_GetWindowProperties(window);
            auto* native = static_cast<ANativeWindow*>(
                SDL_GetPointerProperty(props, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr));
            if (native && gate.Current(id))
            {
                ANativeWindow_acquire(native);
                // Never configure a swapchain under the UI destruction barrier.
                const auto result = probe_surface(probe, native);
                ANativeWindow_release(native);
                if (result || !gate.Current(id))
                {
                    probe_log("surface failed or revoked");
                    running = false;
                }
                else
                {
                    previous = id;
                    ++checked;
                    probe_log("surface passed");
                }
            }
        }
        if (id)
            gate.End(id);
        SDL_Delay(10);
    }
    probe_destroy(probe);
    SDL_DestroyWindow(window);
    SDL_Quit();
    probe_log(checked == 2 ? "rebuild passed" : "rebuild failed");
    return verified && checked == 2 ? 0 : 3;
}
