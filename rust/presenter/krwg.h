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
// Releases scratch snapshot textures and polls completed GPU work. Hosts call
// this on compact/memory-pressure events; cached textures/targets are kept.
bool krwg_presenter_trim_caches(struct KrPresenter* presenter);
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
// Legacy GL-style target pair: krwg_target_upload + krwg_target_read use
// bottom-up physical row order (upload flips top-down input into physical row
// height - h; read flips it back). Do not mix this pair with the top-down pair.
bool krwg_target_upload(struct KrPresenter* presenter, uint64_t target, uint32_t w,
                        uint32_t h, uint32_t pitch, const uint8_t* data, size_t length);
// 2D layer target pair: krwg_target_upload_rect + krwg_target_read_top_down use
// top-down physical row order (row 0 = top) with no flipping. Do not mix this
// pair with the legacy krwg_target_upload + krwg_target_read pair on one target.
bool krwg_target_upload_rect(struct KrPresenter* presenter, uint64_t target, uint32_t x,
                             uint32_t y, uint32_t w, uint32_t h, uint32_t pitch,
                             const uint8_t* data, size_t length);
// Synchronous legacy readback (flips the bottom-up physical rows back to the
// uploaded top-down row order, pitch >= w*4; pairs with krwg_target_upload).
// Flushes queued frame commands. Do not mix with krwg_target_read_top_down.
bool krwg_target_read(struct KrPresenter* presenter, uint64_t target, uint8_t* dst,
                      size_t length, uint32_t pitch);
// Synchronous layer readback (row 0 = top, pitch >= w*4; pairs with
// krwg_target_upload_rect). Flushes queued frame commands.
bool krwg_target_read_top_down(struct KrPresenter* presenter, uint64_t target, uint8_t* dst,
                               size_t length, uint32_t pitch);
// Synchronous layer sub-rectangle readback (row 0 = top). Flushes queued frame
// commands; dst receives height rows at the given pitch.
bool krwg_target_read_rect_top_down(struct KrPresenter* presenter, uint64_t target,
                                    uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                                    uint8_t* dst, size_t length, uint32_t pitch);
// Synchronous single-pixel layer readback (row 0 = top). Flushes queued frame
// commands. Returns RGBA bytes packed little-endian (r bits 0..7, a 24..31).
bool krwg_target_read_pixel(struct KrPresenter* presenter, uint64_t target, uint32_t x,
                            uint32_t y, uint32_t* out);
void krwg_target_destroy(struct KrPresenter* presenter, uint64_t target);
// Clear a target to rgba bytes (r in bits 0..7, g 8..15, b 16..23, a 24..31).
bool krwg_target_clear(struct KrPresenter* presenter, uint64_t target, uint32_t rgba);
// Copy the full target contents into a texture resource (GPU->GPU, no CPU readback).
// Target and texture must share the same top-down physical row order.
bool krwg_target_copy_to_texture(struct KrPresenter* presenter, uint64_t target, uint64_t texture);

// Batched GPU 2D layer operation on top-down RGBA8 targets (R6C).
// Queued in call order until the next present, readback or conflicting upload.
struct KrLayerOpCmd
{
    uint64_t dst;
    uint64_t src;     // 0 for fill / remove-opacity
    uint64_t src2;    // 0 except 2-source modes (ConstAlphaBlend_SD*, UnivTransBlend*)
    uint32_t dst_rect[4]; // x, y, w, h in dst pixels
    uint32_t src_rect[4]; // x, y, w, h in src/src2 pixels (may differ from dst_rect for stretch)
    uint32_t mode;    // layer_op.wgsl mode ID
    uint32_t flags;   // bit0: linear filtering (for stretch); bits 1..31 reserved (0)
    float opacity;    // 0..1
    float fill_color[4]; // RGBA 0..1
    uint64_t src3;    // rule texture for universal transitions (modes 45..47; 0 otherwise)
    uint32_t src3_rect[4]; // x, y, w, h in src3 pixels
    int32_t param0;   // universal transition phase
    int32_t param1;   // universal transition vague
    uint32_t src2_rect[4]; // x, y, w, h in src2 pixels (w/h match src_rect)
};
bool krwg_layer_op(struct KrPresenter* presenter, const struct KrLayerOpCmd* cmd);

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
                    // bits 20..27 alpha test threshold (0 = off; texel alpha * modulation.a * opacity * 255 < threshold discarded)
                    // bit 28: stencil-clear command (clears target stencil only; no mesh draw; vertex/index args ignored)
                    // bits 29..30: UV clamp 0 off, 1 mesh bounds, 2 per four-vertex quad
                    // bit 31: nearest-neighbor texture sampling
    uint32_t blend; // 0/3 alpha, 1/4 mul, 21 uniform color, 30 PMA normal, 31 PMA add, 32 PMA mul
                    // 40 motion Alpha, 41 motion AlphaAdd, 42 PsAdd, 43 PsSub, 44 PsMul, 45 PsScreen
                    // 50 Replace, 51 ReplaceColor, 52 ConstAlphaHda, 53 ConstAlpha, 54 Add,
                    // 55 PremulAll, 56 AdditiveAlphaHda, 57 ReplaceOpaque, 58 ConstAlphaA,
                    // 59 AdditiveAlphaA, 61 AlphaBlendD, 62 ConstAlphaBlendD
    float opacity;
    float modulation[4];
    float uniform_color[4];
    // pad[0] = x | (y << 16), pad[1] = w | (h << 16) in target pixels;
    // w/h == 0 means no scissor (full target).
    uint32_t pad[2];
};
// vertices: vertexCount * (x, y, u, v) in NDC/UV; bounds are packed internally
// into the 32-byte GPU vertex. indices: uint16 triangle list.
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
// 1 submitted, 0 timeout retry, -1 failed, -3 occluded (skip frame without failing),
// -4 outdated/reconfigured (re-request present on next tick without counting a failure).
// Queued mesh commands execute before layers.
int32_t krwg_present_layers(struct KrPresenter* presenter, struct KrSurface* surface,
                            const struct KrLayerV2* layers, size_t count);
// Test/diagnostic capture of the last presented layers as top-down RGBA8 rows.
bool krwg_surface_capture(struct KrPresenter* presenter, struct KrSurface* surface,
                          uint8_t* dst, size_t length, uint32_t pitch);

#ifdef __cplusplus
}
#endif
