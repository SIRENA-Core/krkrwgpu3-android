#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <android/log.h>
#include <android/native_window.h>
#include <jni.h>
#include <GLES3/gl3.h>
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
bool started = false;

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

extern "C" void probe_started()
{
    started = true;
}

extern "C" int32_t probe_case()
{
    return finishAt;
}

extern "C" JNIEXPORT void JNICALL Java_org_tvp_wgputest_Probe_fallbackReady(JNIEnv*, jclass)
{
    phase.store(-2);
}

// Exercise the same one-way startup order as the engine. No script runs and
// no frame has been presented on the child when validation rejects it.
static bool Fallback(bool rejectGL)
{
    probe_log("trying GLES");
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_Window* window = SDL_CreateWindow("GLES", 1280, 720, SDL_WINDOW_OPENGL);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : nullptr;
    bool ready = context && SDL_GL_MakeCurrent(window, context);
    if (ready && rejectGL)
    {
        probe_log("injected GLES rejection");
        ready = false;
    }
    if (ready)
    {
        glClearColor(1, 0, 1, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ready = glGetError() == GL_NO_ERROR && SDL_GL_SwapWindow(window);
    }
    SDL_Renderer* renderer = nullptr;
    if (!ready)
    {
        if (context)
            SDL_GL_DestroyContext(context);
        context = nullptr;
        if (window)
            SDL_DestroyWindow(window);
        probe_log("trying software");
        window = SDL_CreateWindow("Software", 1280, 720, SDL_WINDOW_RESIZABLE);
        renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
        ready = renderer && SDL_SetRenderDrawColor(renderer, 0, 255, 255, 255) &&
                SDL_RenderClear(renderer) && SDL_RenderPresent(renderer);
    }
    if (ready)
    {
        probe_log(renderer ? "visible software" : "visible GLES");
        const auto end = SDL_GetTicks() + 3000;
        while (SDL_GetTicks() < end)
        {
            SDL_Event event;
            if (SDL_WaitEventTimeout(&event, 20) && event.type == SDL_EVENT_QUIT)
                break;
        }
    }
    if (renderer)
        SDL_DestroyRenderer(renderer);
    if (context)
        SDL_GL_DestroyContext(context);
    if (window)
        SDL_DestroyWindow(window);
    return ready;
}

int main(int argc, char** argv)
{
    if (argc == 2 && argv[1][0] >= '1' && argv[1][0] <= '9')
        finishAt = argv[1][0] - '0';
    __android_log_print(ANDROID_LOG_INFO, "SurfaceProbe", "finish phase %d", finishAt);
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        probe_log(SDL_GetError());
        return 1;
    }
    SDL_Window* window =
        SDL_CreateWindow("SurfaceProbe", 1280, 720, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    auto* probe = window ? probe_create() : nullptr;
    const bool verified = probe && CheckReader(probe, 128, 64) && CheckReader(probe, 64, 128);
    if (probe)
    {
        probe_log("offscreen passed");
        probe_log(verified ? "reader passed" : "reader failed");
    }
    bool rejected = false;
    unsigned checked = 0;
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    bool running = true;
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
                int result = verified ? probe_surface(probe, output.window) : -1;
                if (!result && probe_current(output.id))
                    result =
                        probe_present(probe, output.window, output.width, output.height, output.id);
                if (result && !started && probe_current(output.id))
                {
                    running = false;
                    phase.store(-1);
                    const auto until = SDL_GetTicks() + 3000;
                    while (phase.load() != -2 && SDL_GetTicks() < until)
                        SDL_Delay(5);
                    rejected = phase.load() == -2 && !probe_current(output.id);
                }
                else if (result || probe_current(output.id))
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
    if (window)
        SDL_DestroyWindow(window);
    if (rejected)
    {
        probe_log("Vulkan window released");
        const bool ready = Fallback(finishAt == 6);
        SDL_Quit();
        probe_log(ready ? "fallback passed" : "fallback failed");
        return ready ? 0 : 4;
    }
    SDL_Quit();
    probe_log(checked == unsigned(finishAt) ? "rebuild passed" : "rebuild failed");
    return verified && checked == unsigned(finishAt) ? 0 : 3;
}
