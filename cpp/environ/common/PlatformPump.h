#pragma once

#include <cstdint>

#include "EngineEvent.h"

namespace krkrsdl3
{
namespace platform
{
// Platform-neutral event pump. The adapter (sdl3/sdl3_pump.cpp) owns all
// SDL_Event translation; this header never exposes platform types.
//
// PollEvent drains one pending platform event. It returns 1 when `event` was
// filled, 0 when the queue is empty or a close/termination request was
// consumed, and a negative value on translation failure.
int PollEvent(EngineEvent& event);

// WaitEvent first processes queued events, then blocks for up to `timeoutMs`
// milliseconds. Internal Wake calls interrupt the wait without producing an
// EngineEvent (the loop re-evaluates its decision and stop state). Platform
// events are polled by the caller at wake/timeout; the SDL adapter uses a
// bounded internal wake wait because SDL_WaitEventTimeout(1 ms) busy-polls on
// Android. Returns 1 for an event, 0 for wake/timeout and a negative value on
// failure.
int WaitEvent(EngineEvent& event, int timeoutMs);

// Thread-safe wakeup that interrupts WaitEvent on the pump owner thread.
void Wake();

// Peeks a pending SDL_EVENT_QUIT without consuming it.
bool QuitPending();

// Monotonic nanoseconds used by the frame scheduler.
uint64_t NowNs();

// Called after the SDL event subsystem is initialized and before SDL_Quit.
void InitializePump();
void ShutdownPump();
} // namespace platform
} // namespace krkrsdl3
