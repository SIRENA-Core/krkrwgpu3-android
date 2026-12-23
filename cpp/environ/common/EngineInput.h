#pragma once

#include "EngineEvent.h"
#include "EngineResult.h"

namespace krkrwgpu3
{
struct EngineEventHost
{
    void* context = nullptr;
    bool (*mapPointer)(void*, float, float, int&, int&) = nullptr;
    bool (*windowLogicalSize)(void*, int&, int&) = nullptr;
    void (*openWindowMenu)(void*) = nullptr;
    void (*onResize)(void*) = nullptr;
    void (*onEnterBackground)(void*) = nullptr;
    void (*onEnterForeground)(void*) = nullptr;
    void (*onDeviceLost)(void*) = nullptr;
    void (*onDeviceReset)(void*) = nullptr;
};

// Input state belongs to the engine owner thread. Lifecycle events forwarded
// from other threads only reach the host callbacks, never the input state.
EngineResult DispatchEngineEvent(const EngineEvent& event, const EngineEventHost& host);
} // namespace krkrwgpu3
