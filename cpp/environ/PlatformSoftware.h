#pragma once
#include <cstdint>
namespace krkrwgpu3::software
{
// SDL host (A/B): direct native window attachment. Acquires an ANativeWindow reference.
bool AttachNativeWindow(void* nativeWindow, int width, int height);
void DetachNativeWindow();

// Native host (C/D): windows offered by Java SoftwareOutput.
// Wait (startup=true up to 2s) / adopt the latest offered window. Returns its generation or 0.
uint64_t Prepare(bool startup);
void WakeStartupWait();
const char* LastError();
uint64_t Generation();
bool HasDisplayedSurface();
bool PresentFrame(const uint8_t* rgba, int width, int height, int pitch);
bool LastPresentOK();
void Close();
} // namespace krkrwgpu3::software
