#include "krwg.h"
#include <android/log.h>

extern "C" decltype(krwg_surface_open) __real_krwg_surface_open;
extern "C" decltype(krwg_texture_upload) __real_krwg_texture_upload;

// Test-only linker interception. Reject the first upload to each new surface,
// including the initial upload of a static scene after returning from Home.
static bool reject;

extern "C" KrSurface* __wrap_krwg_surface_open(KrPresenter* presenter, void* window, uint32_t width,
                                               uint32_t height)
{
    auto* surface = __real_krwg_surface_open(presenter, window, width, height);
    reject = surface != nullptr;
    return surface;
}

extern "C" bool __wrap_krwg_texture_upload(KrPresenter* presenter, uint64_t texture, uint32_t x,
                                           uint32_t y, uint32_t w, uint32_t h, uint32_t pitch,
                                           const uint8_t* data, size_t length)
{
    if (reject)
    {
        reject = false;
        __android_log_write(ANDROID_LOG_INFO, "KRTest", "rejected first wgpu upload");
        return false;
    }
    return __real_krwg_texture_upload(presenter, texture, x, y, w, h, pitch, data, length);
}
