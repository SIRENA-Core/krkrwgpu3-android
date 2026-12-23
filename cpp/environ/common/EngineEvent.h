#pragma once

#include <cstdint>
#include <string>

namespace krkrwgpu3
{
enum class EventType
{
    PointerDown,
    PointerMove,
    PointerUp,
    PointerCancel,
    KeyDown,
    KeyUp,
    TextInput,
    Close,
    Resize,
    EnterBackground,
    EnterForeground,
    DeviceLost,
    DeviceReset,
    Other
};

enum class InputPhase
{
    None,
    Down,
    Move,
    Up,
    Cancel
};

enum class CoordinateSpace
{
    Normalized
};

// Engine key code passed to KRKR_Trig_KeyDown/Up currently follows SDL scancode
// numbering; S4 maps Android key codes onto the same values.
constexpr int kEngineKeyF1 = 58;

struct EngineEvent
{
    EventType type = EventType::Other;
    uint64_t timestampNs = 0;
    uint32_t deviceId = 0;
    uint32_t pointerId = 0;
    InputPhase phase = InputPhase::None;
    CoordinateSpace space = CoordinateSpace::Normalized;
    float x = 0;
    float y = 0;

    // Resize
    int logicalW = 0;
    int logicalH = 0;
    int pixelsW = 0;
    int pixelsH = 0;

    // Keyboard
    int keycode = 0;
    int scancode = 0;
    int mod = 0;

    // TextInput (owned copy)
    std::string text;
};
} // namespace krkrwgpu3
