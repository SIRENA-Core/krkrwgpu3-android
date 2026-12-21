#ifndef KRKRWGPU3_STAGE_H
#define KRKRWGPU3_STAGE_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { KR_STAGE_V1 = 1, KR_STAGE_GLES3 = 1, KR_STAGE_RGBA8 = 1 };

// Both sides use the SDL render thread. No callback may throw or reenter.
// The host owns this complete RGBA8 FBO (bottom-left, compositor alpha).
// Its color texture and attachments remain valid until finish returns.
typedef struct KrStageTarget {
    uint32_t framebuffer;
    int32_t width, height;
} KrStageTarget;

typedef struct KrStageHost {
    uint32_t version, size, backend, capabilities;
    // Return zero for direct output. Main size 0x0 signals no usable sprite.
    // Arguments are main width/height then physical drawable width/height in pixels.
    int32_t (*begin)(int32_t, int32_t, int32_t, int32_t, KrStageTarget*);
    // Remap normalized window xywh to the target, never input coordinates.
    void (*mapRect)(int32_t mainTexture, float xywh[4]);
    // Exactly once for an accepted begin. On success present to framebuffer 0.
    // On abort discard the frame. No swap here, SDL owns presentation.
    void (*finish)(int32_t complete);
    // Output generation ended. No current GL context is guaranteed.
    void (*invalidate)(void);
} KrStageHost;

// Copies a compatible prefix for one session. NULL detaches between frames.
// Returns 1 on success. Rejecting registration leaves the current host intact.
typedef int32_t (*KrStageRegister)(const KrStageHost*);
int32_t krkrwgpu3_register_stage(const KrStageHost* host);

#ifdef __cplusplus
}
#endif
#endif
