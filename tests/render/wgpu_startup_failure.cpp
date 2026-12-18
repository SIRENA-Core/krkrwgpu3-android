#include "krwg.h"
#include <android/log.h>

extern "C" decltype(krwg_surface_open) __real_krwg_surface_open;

// Test-only linker interception. Reject the first surface open before startup
// so the engine closes the wgpu output and falls back to native software.
static bool failed;

extern "C" KrSurface* __wrap_krwg_surface_open(KrPresenter* presenter, void* window, uint32_t width,
                                               uint32_t height)
{
    if (!failed)
    {
        failed = true;
        __android_log_write(ANDROID_LOG_INFO, "KRTest", "injected wgpu startup failure");
        return nullptr;
    }
    return __real_krwg_surface_open(presenter, window, width, height);
}
