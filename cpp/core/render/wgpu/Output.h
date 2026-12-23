#pragma once
#include "krwg.h"
#include <cstddef>
#include <cstdint>

namespace krkrwgpu3::wg
{
// Only the engine thread may use the presenter. Zero means no usable surface.
uint64_t Prepare(bool startup);
// Wakes a startup Prepare() wait early (host shutdown while waiting for a surface).
void WakeStartupWait();
// Reason string for the last failed startup Prepare, or null when it succeeded or was not
// a startup call.
const char* LastError();
bool HasDisplayedSurface();
void Close();
uint64_t Generation();
bool IsReady();
uint64_t PresenterEpoch();
void Queue(uint64_t resource, const float rect[4], uint32_t blend);
void Failed();
int Present(uint64_t generation);
// Release presenter scratch snapshot textures (called on memory compact events).
bool TrimCaches();

// GPU textures, targets and mesh commands (presenter must exist).
uint64_t TextureCreate(uint32_t width, uint32_t height);
bool TextureUpload(uint64_t texture,
                   uint32_t x,
                   uint32_t y,
                   uint32_t width,
                   uint32_t height,
                   uint32_t pitch,
                   const uint8_t* data,
                   size_t length);
void TextureDestroy(uint64_t texture);
uint64_t TargetCreate(uint32_t width, uint32_t height);
bool TargetUpload(uint64_t target,
                  uint32_t width,
                  uint32_t height,
                  uint32_t pitch,
                  const uint8_t* data,
                  size_t length);
bool TargetUploadRect(uint64_t target,
                      uint32_t x,
                      uint32_t y,
                      uint32_t width,
                      uint32_t height,
                      uint32_t pitch,
                      const uint8_t* data,
                      size_t length);
bool TargetRead(uint64_t target, uint8_t* dst, size_t length, uint32_t pitch);
bool TargetReadTopDown(uint64_t target, uint8_t* dst, size_t length, uint32_t pitch);
bool TargetReadRectTopDown(uint64_t target,
                           uint32_t x,
                           uint32_t y,
                           uint32_t width,
                           uint32_t height,
                           uint8_t* dst,
                           size_t length,
                           uint32_t pitch);
bool TargetReadPixel(uint64_t target, uint32_t x, uint32_t y, uint32_t& color);
void TargetDestroy(uint64_t target);
bool TargetClear(uint64_t target, uint32_t rgba);
bool TargetCopyToTexture(uint64_t target, uint64_t texture);
bool DrawMesh(const KrMeshCmd& cmd,
              const float* vertices,
              uint32_t vertexCount,
              const uint16_t* indices,
              uint32_t indexCount);
bool LayerOp(const KrLayerOpCmd& cmd);

// Test hooks (host/contract regression testing only).
void SetFailNextTargetReadForTest(int count);
void SetFailNextTextureUploadForTest(int count);
// Records the last TargetReadRectTopDown extent; (0,0) means a full read.
void GetLastTargetReadExtentForTest(uint32_t& width, uint32_t& height);
bool InitHeadlessForTest();
uint64_t LastQueuedResourceForTest();
} // namespace krkrwgpu3::wg
