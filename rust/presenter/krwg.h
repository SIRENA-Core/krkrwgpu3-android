#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct KrOutput;
struct KrLayer
{
    uint64_t id;
    float rect[4]; // Normalized left, top, width, height
    uint32_t blend; // 0 straight, 1 premultiplied, 2 opaque RGB, 3 keyed RGB
};

// Single owner thread. Keep the independent native window alive through close.
struct KrOutput* krwg_open(void* nativeWindow, uint32_t width, uint32_t height);
void krwg_close(struct KrOutput* output);
void krwg_release(struct KrOutput* output, uint64_t id);
// Nonzero IDs. First update must cover the entire image. Source starts at (x,y).
bool krwg_upload(struct KrOutput* output, uint64_t id, uint32_t w, uint32_t h,
                 uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t pitch,
                 const uint8_t* data, size_t length);
// 1 submitted, 0 retry, -1 failed. No element pointer survives this call.
int32_t krwg_present(struct KrOutput* output, const struct KrLayer* layers, size_t count);

#ifdef __cplusplus
}
#endif
