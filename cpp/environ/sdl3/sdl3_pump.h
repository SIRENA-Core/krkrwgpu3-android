#pragma once

#include <SDL3/SDL_events.h>

#include "common/EngineEvent.h"

namespace krkrwgpu3
{
// Translates one SDL event into the platform-neutral engine event. Shared by
// the SDL callback adapter and the SDL platform pump.
EngineEvent TranslateEvent(const SDL_Event& event);
} // namespace krkrwgpu3
