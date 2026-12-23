#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// Persistent presenter (device, queue, pipelines, GPU resources) plus
// independent surfaces. Single owner thread. All pointers are borrowed for the
// duration of the call unless stated otherwise.
// ---------------------------------------------------------------------------
struct KrPresenter;
struct KrSurface;

uint32_t krwg_abi_version(void); // 2
struct KrPresenter* krwg_presenter_create(void);
void krwg_presenter_destroy(struct KrPresenter* presenter);
// Drops queued frame commands without submitting or presenting them.
void krwg_presenter_discard_frame(struct KrPresenter* presenter);
// Copies the last presenter/surface creation error detail into dst and
// NUL-terminates it (truncated to capacity - 1 bytes). Returns true when a
// non-empty error detail is available.
bool krwg_last_error(char* dst, size_t capacity);

// Surface can be closed and reopened (new generation) on the same presenter;
// GPU textures and targets survive. The caller retains nativeWindow until the
// surface is closed.
struct KrSurface* krwg_surface_open(struct KrPresenter* presenter, void* nativeWindow,
                                    uint32_t width, uint32_t height);
void krwg_surface_close(struct KrPresenter* presenter, struct KrSurface* surface);

// RGBA8 textures and render targets; IDs are nonzero handles within the presenter.
uint64_t krwg_texture_create(struct KrPresenter* presenter, uint32_t w, uint32_t h);
// Upload a rectangle; data starts at the top-left of (x,y) with row stride pitch.
bool krwg_texture_upload(struct KrPresenter* presenter, uint64_t texture, uint32_t x,
                         uint32_t y, uint32_t w, uint32_t h, uint32_t pitch,
                         const uint8_t* data, size_t length);
void krwg_texture_destroy(struct KrPresenter* presenter, uint64_t texture);

uint64_t krwg_target_create(struct KrPresenter* presenter, uint32_t w, uint32_t h);
// Upload the top-left w*h region of a target with row stride pitch.
bool krwg_target_upload(struct KrPresenter* presenter, uint64_t target, uint32_t w,
                        uint32_t h, uint32_t pitch, const uint8_t* data, size_t length);
// Synchronous readback (bottom-up rows like GL, pitch >= w*4). Flushes queued frame commands.
bool krwg_target_read(struct KrPresenter* presenter, uint64_t target, uint8_t* dst,
                      size_t length, uint32_t pitch);
void krwg_target_destroy(struct KrPresenter* presenter, uint64_t target);
// Clear a target to rgba bytes (r in bits 0..7, g 8..15, b 16..23, a 24..31).
bool krwg_target_clear(struct KrPresenter* presenter, uint64_t target, uint32_t rgba);

// One indexed triangle mesh draw, queued in call order until the next present/read.
//
// Layout is unchanged from the legacy v2 ABI on purpose: the macOS host wrapper
// (macos/macos_output.cpp) copies the legacy fields one by one, so new motion
// state is packed into `flags` high bits instead of into new struct fields.
// Values of every new bit default to 0 (= legacy behavior).
struct KrMeshCmd
{
    uint64_t target;
    uint64_t texture;
    uint64_t mask; // 0 = no mask
    uint32_t flags; // bit0: mask inverted, bit1: uniform_color enabled
                    // bits 2..3 stencil mode: 0 off, 1 LEQUAL KEEP (test only),
                    //   2 LEQUAL REPLACE, 3 ALWAYS REPLACE
                    // bits 4..11 stencil reference value
                    // bits 12..19 stencil write mask (maskRef, used by modes 2/3)
                    // bits 20..27 alpha test threshold (0 = off; modulated alpha*255 < threshold discarded)
                    // bit 28: stencil-clear command (clears target stencil only; no mesh draw)
                    // bits 29..31 reserved (must be 0)
    uint32_t blend; // 0/3 alpha, 1/4 mul, 21 uniform color, 30 PMA normal, 31 PMA add, 32 PMA mul
                    // 40 motion Alpha, 41 motion AlphaAdd, 42 PsAdd, 43 PsSub, 44 PsMul, 45 PsScreen
    float opacity;
    float modulation[4];
    float uniform_color[4];
    uint32_t pad[2];
};
// vertices: vertexCount * (x, y, u, v) in NDC/UV; indices: uint16 triangle list.
bool krwg_draw_mesh(struct KrPresenter* presenter, const struct KrMeshCmd* cmd,
                    const float* vertices, uint32_t vertexCount, const uint16_t* indices,
                    uint32_t indexCount);

struct KrLayerV2
{
    uint64_t resource; // texture or target handle
    float rect[4];     // normalized left, top, width, height
    uint32_t blend;    // 0 straight, 1 premultiplied, 2 opaque RGB, 3 keyed RGB
    uint32_t reserved;
};
// 1 submitted, 0 retry, -1 failed. Queued mesh commands execute before layers.
int32_t krwg_present_layers(struct KrPresenter* presenter, struct KrSurface* surface,
                            const struct KrLayerV2* layers, size_t count);
// Test/diagnostic capture of the last presented layers as top-down RGBA8 rows.
bool krwg_surface_capture(struct KrPresenter* presenter, struct KrSurface* surface,
                          uint8_t* dst, size_t length, uint32_t pitch);

#ifdef __cplusplus
}
#endif
