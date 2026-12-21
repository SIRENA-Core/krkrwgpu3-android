#pragma once

#include "common/EngineEvent.h"
#include <cstdint>

namespace krkrwgpu3::mac
{
void SetSession(uint64_t session);
uint64_t SessionId();
void PostEvent(const EngineEvent& event);
void PumpEvents();
bool WaitEvent(int timeoutMs);
bool InitHost();
void ShutdownHost();
void* Window();
void* MetalView();
uint64_t OutputGeneration();
void BumpOutputGeneration();
void SetHostSession(uint64_t session);
void RegisterUiBackend();
void RestartAutomation();
} // namespace krkrwgpu3::mac
