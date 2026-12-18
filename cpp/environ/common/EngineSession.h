#pragma once

#include "EngineEvent.h"
#include "EngineResult.h"

namespace krkrsdl3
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
} // namespace krkrsdl3
