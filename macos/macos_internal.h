#pragma once

#include "common/EngineEvent.h"
#include <SDL3/SDL.h>

namespace krkrsdl3::mac
{
void SetSession(uint64_t session);
uint64_t SessionId();
void PostEvent(const EngineEvent& event);
void PumpSdlEvents();
bool WaitSdlEvent(int timeoutMs);
bool InitHost();
void ShutdownHost();
SDL_Window* Window();
void* MetalView();
uint64_t OutputGeneration();
void BumpOutputGeneration();
void SetHostSession(uint64_t session);
void RegisterUiBackend();
void RestartAutomation();
} // namespace krkrsdl3::mac
