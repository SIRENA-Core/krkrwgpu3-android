#pragma once

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>

namespace krkrsdl3
{
// Platform operations run on SDLThread. Only lifecycle notifications and stop
// requests may bypass the owner thread.
SDL_AppResult StartEngine(int argc, char** argv);
SDL_AppResult HandleEngineEvent(SDL_Event* event);
SDL_AppResult TickEngine();
void DestroyEngine();
void RequestSessionStop();
bool SessionStopping();
bool CancelDialogWait();
} // namespace krkrsdl3
