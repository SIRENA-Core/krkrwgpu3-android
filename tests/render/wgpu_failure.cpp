#include "krwg.h"
#include <android/log.h>

extern "C" decltype(krwg_upload) __real_krwg_upload;

// Test-only linker interception. Reject the first upload to each new output,
// including the initial upload of a static scene after returning from Home.
extern "C" decltype(krwg_open) __real_krwg_open;
static bool reject;

extern "C" KrOutput* __wrap_krwg_open(void* window, uint32_t w, uint32_t h)
{
    auto* output = __real_krwg_open(window, w, h);
    reject = output != nullptr;
    return output;
}

extern "C" bool __wrap_krwg_upload(KrOutput* output, uint64_t id, uint32_t w, uint32_t h,
                                   uint32_t x, uint32_t y, uint32_t dw, uint32_t dh,
                                   uint32_t pitch, const uint8_t* data, size_t length)
{
    if (reject)
    {
        reject = false;
        __android_log_write(ANDROID_LOG_INFO, "KRTest", "rejected first wgpu upload");
        return false;
    }
    return __real_krwg_upload(output, id, w, h, x, y, dw, dh, pitch, data, length);
}
