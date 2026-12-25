// Desktop replacement for cpp/core/render/wgpu/Output.cpp (Android JNI bridge).
// Presents the Rust wgpu presenter (Metal on macOS) directly into the native
// NSWindow content view (CAMetalLayer attached by wgpu).
#include "wgpu/Output.h"
#include "macos_output.h"
#include "krwg.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace krkrwgpu3::wg
{
namespace
{
std::mutex mutex;
void* view = nullptr;
int width = 0;
int height = 0;
uint64_t generation = 0;
uint64_t nextGeneration = 1;
uint64_t submitted = 0;
uint64_t presenterEpoch = 0;
std::atomic<int> failNextTargetRead{0};
std::atomic<uint32_t> lastTargetReadWidth{0};
std::atomic<uint32_t> lastTargetReadHeight{0};
std::atomic<int> failNextTextureUpload{0};
KrPresenter* presenter = nullptr;
KrSurface* surface = nullptr;
std::vector<KrLayerV2> commands;
bool error = false;
const char* lastError = nullptr;
std::string lastErrorText;

void SetStartupErrorLocked(bool startup, const char* reason, bool includeDetail)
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

void CloseSurfaceLocked()
{
    if (presenter && surface)
        krwg_surface_close(presenter, surface);
    surface = nullptr;
    submitted = 0;
}
} // namespace

void SetOutputView(void* nsview, int w, int h)
{
    std::lock_guard<std::mutex> lock(mutex);
    CloseSurfaceLocked();
    view = nsview;
    width = w;
    height = h;
    generation = 0;
    error = false;
    lastError = nullptr;
}

void ResizeOutput(int w, int h)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (w <= 0 || h <= 0)
        return;
    if (width == w && height == h)
        return;
    width = w;
    height = h;
    CloseSurfaceLocked();
    generation = 0;
}

void ClearOutputView()
{
    std::lock_guard<std::mutex> lock(mutex);
    CloseSurfaceLocked();
    view = nullptr;
    width = height = 0;
    generation = 0;
}

uint64_t Prepare(bool startup)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (startup)
    {
        error = false;
        lastError = nullptr;
        lastErrorText.clear();
    }
    commands.clear();
    if (surface && generation != 0)
    {
        lastError = nullptr;
        lastErrorText.clear();
        return generation;
    }
    if (!view || width <= 0 || height <= 0)
    {
        lastError = startup ? "no output surface" : nullptr;
        return 0;
    }
    if (!presenter)
    {
        presenter = krwg_presenter_create();
        if (!presenter)
        {
            SetStartupErrorLocked(startup, "presenter create failed", true);
            return 0;
        }
        ++presenterEpoch;
    }
    surface = krwg_surface_open(presenter, view, static_cast<uint32_t>(width),
                                static_cast<uint32_t>(height));
    if (!surface)
    {
        SetStartupErrorLocked(startup, "surface open failed", true);
        return 0;
    }
    generation = nextGeneration++;
    submitted = 0;
    lastError = nullptr;
    lastErrorText.clear();
    return generation;
}

void WakeStartupWait() {}

const char* LastError()
{
    std::lock_guard<std::mutex> lock(mutex);
    return lastError;
}

bool HasDisplayedSurface()
{
    std::lock_guard<std::mutex> lock(mutex);
    return surface && generation != 0 && submitted == generation;
}

void Close()
{
    std::lock_guard<std::mutex> lock(mutex);
    CloseSurfaceLocked();
    if (presenter)
    {
        krwg_presenter_destroy(presenter);
        presenter = nullptr;
        ++presenterEpoch;
    }
    commands.clear();
    generation = 0;
    nextGeneration = 1;
    error = false;
    lastError = nullptr;
}

uint64_t Generation()
{
    std::lock_guard<std::mutex> lock(mutex);
    return surface ? generation : 0;
}

bool IsReady()
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter != nullptr;
}

uint64_t PresenterEpoch()
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter ? presenterEpoch : 0;
}

void Queue(uint64_t resource, const float rect[4], uint32_t blend)
{
    std::lock_guard<std::mutex> lock(mutex);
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
    std::lock_guard<std::mutex> lock(mutex);
    error = true;
}

bool TrimCaches()
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter && krwg_presenter_trim_caches(presenter);
}

int Present(uint64_t id)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!presenter || !surface || generation == 0 || generation != id)
        return 0;
    if (error)
    {
        error = false;
        return 0;
    }
    if (commands.empty())
        return -2;
    const int result =
        krwg_present_layers(presenter, surface, commands.data(), commands.size());
    if ((result > 0 || result == -3) && generation == id)
        submitted = id;
    return result;
}

uint64_t TextureCreate(uint32_t w, uint32_t h)
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter ? krwg_texture_create(presenter, w, h) : 0;
}

bool TextureUpload(uint64_t texture,
                   uint32_t x,
                   uint32_t y,
                   uint32_t w,
                   uint32_t h,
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
    std::lock_guard<std::mutex> lock(mutex);
    return presenter && krwg_texture_upload(presenter, texture, x, y, w, h, pitch, data,
                                            length);
}

void TextureDestroy(uint64_t texture)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (presenter && texture)
        krwg_texture_destroy(presenter, texture);
}

uint64_t TargetCreate(uint32_t w, uint32_t h)
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter ? krwg_target_create(presenter, w, h) : 0;
}

bool TargetUpload(uint64_t target,
                  uint32_t w,
                  uint32_t h,
                  uint32_t pitch,
                  const uint8_t* data,
                  size_t length)
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter && krwg_target_upload(presenter, target, w, h, pitch, data, length);
}

bool TargetUploadRect(uint64_t target,
                      uint32_t x,
                      uint32_t y,
                      uint32_t w,
                      uint32_t h,
                      uint32_t pitch,
                      const uint8_t* data,
                      size_t length)
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter &&
           krwg_target_upload_rect(presenter, target, x, y, w, h, pitch, data, length);
}

bool TargetRead(uint64_t target, uint8_t* dst, size_t length, uint32_t pitch)
{
    std::lock_guard<std::mutex> lock(mutex);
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
    std::lock_guard<std::mutex> lock(mutex);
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
    std::lock_guard<std::mutex> lock(mutex);
    lastTargetReadWidth.store(width, std::memory_order_relaxed);
    lastTargetReadHeight.store(height, std::memory_order_relaxed);
    return presenter && krwg_target_read_rect_top_down(presenter, target, x, y, width, height,
                                                       dst, length, pitch);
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
    std::lock_guard<std::mutex> lock(mutex);
    return presenter && krwg_target_read_pixel(presenter, target, x, y, &color);
}

void TargetDestroy(uint64_t target)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (presenter && target)
        krwg_target_destroy(presenter, target);
}

bool TargetClear(uint64_t target, uint32_t rgba)
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter && krwg_target_clear(presenter, target, rgba);
}

bool TargetCopyToTexture(uint64_t target, uint64_t texture)
{
    std::lock_guard<std::mutex> lock(mutex);
    return presenter && krwg_target_copy_to_texture(presenter, target, texture);
}

bool DrawMesh(const KrMeshCmd& cmd,
              const float* vertices,
              uint32_t vertexCount,
              const uint16_t* indices,
              uint32_t indexCount)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!presenter)
        return false;
    KrMeshCmd c{};
    c.target = cmd.target;
    c.texture = cmd.texture;
    c.mask = cmd.mask;
    c.flags = cmd.flags;
    c.blend = cmd.blend;
    c.opacity = cmd.opacity;
    for (int i = 0; i < 4; ++i)
    {
        c.modulation[i] = cmd.modulation[i];
        c.uniform_color[i] = cmd.uniform_color[i];
    }
    c.pad[0] = cmd.pad[0];
    c.pad[1] = cmd.pad[1];
    return krwg_draw_mesh(presenter, &c, vertices, vertexCount, indices, indexCount);
}

bool LayerOp(const KrLayerOpCmd& cmd)
{
    std::lock_guard<std::mutex> lock(mutex);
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
    std::lock_guard<std::mutex> lock(mutex);
    if (!presenter)
    {
        presenter = krwg_presenter_create();
        if (!presenter)
            return false;
        ++presenterEpoch;
    }
    commands.clear();
    return true;
}

uint64_t LastQueuedResourceForTest()
{
    std::lock_guard<std::mutex> lock(mutex);
    return commands.empty() ? 0 : commands.back().resource;
}

bool CaptureFrame(std::vector<uint8_t>& rgba, int& outW, int& outH)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!presenter || !surface || generation == 0 || width <= 0 || height <= 0)
        return false;
    rgba.resize(static_cast<size_t>(width) * height * 4);
    if (!krwg_surface_capture(presenter, surface, rgba.data(), rgba.size(),
                              static_cast<uint32_t>(width * 4)))
        return false;
    outW = width;
    outH = height;
    return true;
}
} // namespace krkrwgpu3::wg

namespace krkrwgpu3::mac
{
void SetOutputView(void* nsview, int w, int h) { wg::SetOutputView(nsview, w, h); }
void ResizeOutput(int w, int h) { wg::ResizeOutput(w, h); }
void ClearOutputView() { wg::ClearOutputView(); }
bool CaptureOutputFrame(std::vector<uint8_t>& rgba, int& outW, int& outH)
{
    return wg::CaptureFrame(rgba, outW, outH);
}
} // namespace krkrwgpu3::mac
