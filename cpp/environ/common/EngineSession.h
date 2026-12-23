#pragma once

#include <cstdint>

#include "EngineEvent.h"
#include "EngineResult.h"

namespace krkrwgpu3
{
// Platform operations run on the engine owner thread. Only lifecycle
// notifications and stop requests may bypass the owner thread.
EngineResult StartEngine(int argc, char** argv);
EngineResult HandleEngineEvent(const EngineEvent& event);
EngineResult TickEngine();
void DestroyEngine();
void RequestSessionStop();
bool SessionStopping();
bool CancelDialogWait();

// Host entry points shared by the SDL callback adapter, the active loop and
// modal re-entry. They preserve session ownership checks and stop handling.
EngineResult HostTick();
EngineResult HostEvent(const EngineEvent& event);
// Active Rust session id, or 0 for the pure C++ session.
uint64_t HostSessionId();
} // namespace krkrwgpu3
