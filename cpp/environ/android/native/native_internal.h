#pragma once

#include <android/asset_manager.h>
#include <cstdint>
#include <string>
#include <vector>

#include "common/EngineEvent.h"

namespace krhost
{
// native_core.cpp
void SetAssetManager(AAssetManager* manager);
AAssetManager* GetAssetManager();

// native_entry.cpp
void UpdateSurface(int width, int height, bool destroyed);

// native_session.cpp
void RunNativeEngine(uint64_t generation, std::vector<std::string> args);
void PostEngineEvent(const krkrwgpu3::EngineEvent& event);

// native_ui.cpp
void CancelHostUiRequests();
} // namespace krhost
