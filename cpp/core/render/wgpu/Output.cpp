#include "Output.h"
#include "common/PlatformPump.h"
#include <android/native_window_jni.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace krkrwgpu3::wg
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
// The mutex protects only pending and startupWake, never a driver call.
std::shared_ptr<Window> current;
bool startupWake = false;
KrPresenter* presenter = nullptr;
KrSurface* surface = nullptr;
std::vector<KrLayerV2> commands;
bool error = false;
uint64_t submitted = 0;
uint64_t presenterEpoch = 0;
std::atomic<int> failNextTargetRead{0};
std::atomic<uint32_t> lastTargetReadWidth{0};
std::atomic<uint32_t> lastTargetReadHeight{0};
std::atomic<int> failNextTextureUpload{0};
const char* lastError = nullptr;
std::string lastErrorText;

void SetStartupError(bool startup, const char* reason, bool includeDetail)
{
    if (!startup)
    {
        lastError = nullptr;
        lastErrorText.clear();
        return;
    }
    char detail[1024] = {};
    if (includeDetail && krwg_last_error(detail, sizeof(detail)) && detail[0] != '\0')
    {
        lastErrorText = std::string(reason) + ": " + detail;
        lastError = lastErrorText.c_str();
    }
    else
    {
        lastError = reason;
    }
}

bool Active()
{
    std::lock_guard<std::mutex> guard(mutex);
    return current && current == pending;
}

void CloseSurface()
{
    if (presenter && surface)
        krwg_surface_close(presenter, surface);
    surface = nullptr;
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
    krkrwgpu3::platform::Wake();
    return true;
}

extern "C" JNIEXPORT void JNICALL Java_org_tvp_wgpu_EngineOutput_withdraw(JNIEnv*, jclass, jlong id)
{
    std::shared_ptr<Window> old;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (pending && pending->id == static_cast<uint64_t>(id))
            old.swap(pending);
    }
    if (old)
        krkrwgpu3::platform::Wake();
}

bool HasDisplayedSurface()
{
    std::lock_guard<std::mutex> guard(mutex);
    return surface && current && current == pending && submitted == current->id;
}

void Close()
{
    CloseSurface();
    if (presenter)
    {
        krwg_presenter_destroy(presenter);
        presenter = nullptr;
        ++presenterEpoch;
    }
    submitted = 0;
    commands.clear();
    std::shared_ptr<Window> oldCurrent;
    std::shared_ptr<Window> oldPending;
    {
        std::lock_guard<std::mutex> guard(mutex);
        oldCurrent.swap(current);
        oldPending.swap(pending);
        startupWake = false;
    }
    oldCurrent.reset();
    oldPending.reset();
    error = false;
}

void WakeStartupWait()
{
    {
        std::lock_guard<std::mutex> guard(mutex);
        startupWake = true;
    }
    ready.notify_all();
}

uint64_t Prepare(bool startup)
{
    commands.clear();
    if (startup)
    {
        error = false;
        lastError = nullptr;
        lastErrorText.clear();
    }
    if (surface && Active())
    {
        lastError = nullptr;
        lastErrorText.clear();
        return current->id;
    }
    CloseSurface();
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (startup)
        {
            if (!startupWake)
                ready.wait_for(lock, std::chrono::seconds(2),
                               [] { return pending != nullptr || startupWake; });
            startupWake = false;
        }
        current = pending;
    }
    if (!current)
    {
        lastError = startup ? "no output surface" : nullptr;
        return 0;
    }
    if (!presenter)
    {
        presenter = krwg_presenter_create();
        if (!presenter)
        {
            SetStartupError(startup, "presenter create failed", true);
            return 0;
        }
        ++presenterEpoch;
    }
    surface = krwg_surface_open(presenter, current->window, current->width, current->height);
    if (!surface)
    {
        SetStartupError(startup, "surface open failed", true);
        return 0;
    }
    lastError = nullptr;
    lastErrorText.clear();
    return current->id;
}

const char* LastError()
{
    return lastError;
}

uint64_t Generation()
{
    return surface && current ? current->id : 0;
}

bool IsReady()
{
    return presenter != nullptr;
}

uint64_t PresenterEpoch()
{
    return presenter ? presenterEpoch : 0;
}

void Queue(uint64_t resource, const float rect[4], uint32_t blend)
{
    KrLayerV2 layer{};
    layer.resource = resource;
    layer.rect[0] = rect[0];
    layer.rect[1] = rect[1];
    layer.rect[2] = rect[2];
    layer.rect[3] = rect[3];
    layer.blend = blend;
    commands.push_back(layer);
}

void Failed()
{
    error = true;
}

bool TrimCaches()
{
    return presenter && krwg_presenter_trim_caches(presenter);
}

int Present(uint64_t generation)
{
    if (!presenter || !surface || !current || current->id != generation)
        return 0;
    if (!Active())
        return -4;
    if (error)
    {
        krwg_presenter_discard_frame(presenter);
        error = false;
        return 0;
    }
    if (commands.empty())
        return -2;
    const int result = krwg_present_layers(presenter, surface, commands.data(), commands.size());
    if (result < 0)
        krwg_presenter_discard_frame(presenter);
    if (!Active())
        return -4;
    if (result > 0)
        submitted = generation;
    return result;
}

uint64_t TextureCreate(uint32_t width, uint32_t height)
{
    return presenter ? krwg_texture_create(presenter, width, height) : 0;
}

bool TextureUpload(uint64_t texture,
                   uint32_t x,
                   uint32_t y,
                   uint32_t width,
                   uint32_t height,
                   uint32_t pitch,
                   const uint8_t* data,
                   size_t length)
{
    int remaining = failNextTextureUpload.load(std::memory_order_relaxed);
    while (remaining > 0)
    {
        if (failNextTextureUpload.compare_exchange_weak(remaining, remaining - 1,
                                                        std::memory_order_relaxed))
            return false;
    }
    return presenter && krwg_texture_upload(presenter, texture, x, y, width, height, pitch, data,
                                            length);
}

void TextureDestroy(uint64_t texture)
{
    if (presenter && texture)
        krwg_texture_destroy(presenter, texture);
}

uint64_t TargetCreate(uint32_t width, uint32_t height)
{
    return presenter ? krwg_target_create(presenter, width, height) : 0;
}

bool TargetUpload(uint64_t target,
                  uint32_t width,
                  uint32_t height,
                  uint32_t pitch,
                  const uint8_t* data,
                  size_t length)
{
    return presenter && krwg_target_upload(presenter, target, width, height, pitch, data, length);
}

bool TargetUploadRect(uint64_t target,
                      uint32_t x,
                      uint32_t y,
                      uint32_t width,
                      uint32_t height,
                      uint32_t pitch,
                      const uint8_t* data,
                      size_t length)
{
    return presenter &&
           krwg_target_upload_rect(presenter, target, x, y, width, height, pitch, data, length);
}

bool TargetRead(uint64_t target, uint8_t* dst, size_t length, uint32_t pitch)
{
    return presenter && krwg_target_read(presenter, target, dst, length, pitch);
}

bool TargetReadTopDown(uint64_t target, uint8_t* dst, size_t length, uint32_t pitch)
{
    int remaining = failNextTargetRead.load(std::memory_order_relaxed);
    while (remaining > 0)
    {
        if (failNextTargetRead.compare_exchange_weak(remaining, remaining - 1,
                                                     std::memory_order_relaxed))
            return false;
    }
    lastTargetReadWidth.store(0, std::memory_order_relaxed);
    lastTargetReadHeight.store(0, std::memory_order_relaxed);
    return presenter && krwg_target_read_top_down(presenter, target, dst, length, pitch);
}

bool TargetReadRectTopDown(uint64_t target,
                           uint32_t x,
                           uint32_t y,
                           uint32_t width,
                           uint32_t height,
                           uint8_t* dst,
                           size_t length,
                           uint32_t pitch)
{
    int remaining = failNextTargetRead.load(std::memory_order_relaxed);
    while (remaining > 0)
    {
        if (failNextTargetRead.compare_exchange_weak(remaining, remaining - 1,
                                                     std::memory_order_relaxed))
            return false;
    }
    lastTargetReadWidth.store(width, std::memory_order_relaxed);
    lastTargetReadHeight.store(height, std::memory_order_relaxed);
    return presenter &&
           krwg_target_read_rect_top_down(presenter, target, x, y, width, height, dst, length,
                                          pitch);
}

bool TargetReadPixel(uint64_t target, uint32_t x, uint32_t y, uint32_t& color)
{
    int remaining = failNextTargetRead.load(std::memory_order_relaxed);
    while (remaining > 0)
    {
        if (failNextTargetRead.compare_exchange_weak(remaining, remaining - 1,
                                                     std::memory_order_relaxed))
            return false;
    }
    return presenter && krwg_target_read_pixel(presenter, target, x, y, &color);
}

void TargetDestroy(uint64_t target)
{
    if (presenter && target)
        krwg_target_destroy(presenter, target);
}

bool TargetClear(uint64_t target, uint32_t rgba)
{
    return presenter && krwg_target_clear(presenter, target, rgba);
}

bool TargetCopyToTexture(uint64_t target, uint64_t texture)
{
    return presenter && krwg_target_copy_to_texture(presenter, target, texture);
}

bool DrawMesh(const KrMeshCmd& cmd,
              const float* vertices,
              uint32_t vertexCount,
              const uint16_t* indices,
              uint32_t indexCount)
{
    return presenter &&
           krwg_draw_mesh(presenter, &cmd, vertices, vertexCount, indices, indexCount);
}
bool LayerOp(const KrLayerOpCmd& cmd)
{
    return presenter && krwg_layer_op(presenter, &cmd);
}

void SetFailNextTargetReadForTest(int count)
{
    failNextTargetRead.store(count > 0 ? count : 0, std::memory_order_relaxed);
}

void GetLastTargetReadExtentForTest(uint32_t& width, uint32_t& height)
{
    width = lastTargetReadWidth.load(std::memory_order_relaxed);
    height = lastTargetReadHeight.load(std::memory_order_relaxed);
}

void SetFailNextTextureUploadForTest(int count)
{
    failNextTextureUpload.store(count > 0 ? count : 0, std::memory_order_relaxed);
}

bool InitHeadlessForTest()
{
    commands.clear();
    if (!presenter)
    {
        presenter = krwg_presenter_create();
        if (!presenter)
            return false;
        ++presenterEpoch;
    }
    return true;
}

uint64_t LastQueuedResourceForTest()
{
    return commands.empty() ? 0 : commands.back().resource;
}
} // namespace krkrwgpu3::wg
