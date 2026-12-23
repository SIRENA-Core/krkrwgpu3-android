#pragma once

#include <cstdint>

#include "EngineEvent.h"

namespace krkrwgpu3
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
// EngineEvent (the loop re-evaluates its decision and stop state). Callers
// should sample WakeSequence() before computing a wait plan or processing
// events and pass it as `seenSequence`: if the sequence has already changed,
// WaitEvent returns 0 immediately without sleeping so a wake that arrived
// between planning and waiting is never lost. Otherwise it waits on the wake
// condition until the sequence changes or a bounded timeout (16 ms maximum)
// expires. Platform events are polled by the caller at wake/timeout; the SDL
// adapter uses a bounded internal wake wait because SDL_WaitEventTimeout(1 ms)
// busy-polls on Android. Returns 1 for an event, 0 for wake/timeout (including
// timeoutMs <= 0) and a negative value on failure.
int WaitEvent(EngineEvent& event, int timeoutMs, uint64_t seenSequence);

// Current pump notification sequence. Every Wake, InitializePump and
// ShutdownPump call increments it under the pump lock.
uint64_t WakeSequence();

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
} // namespace krkrwgpu3
