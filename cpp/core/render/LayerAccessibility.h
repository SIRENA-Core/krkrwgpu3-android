#pragma once

#include <cstddef>
#include <string>

class tTVPLayerManager;

// Must be called on the engine thread. The returned JSON owns its storage and
// does not retain layer or manager pointers.
std::string TVPBuildLayerAccessibilityJson(tTVPLayerManager* manager);

#ifdef __cplusplus
extern "C" {
#endif
// Engine-thread-only C entry using the active main window. Returns the
// required buffer size including the trailing NUL. Copies a truncated
// NUL-terminated string when buffer/capacity are nonzero.
size_t krkrwgpu3_layer_accessibility_json(char* buffer, size_t capacity);
#ifdef __cplusplus
}
#endif
