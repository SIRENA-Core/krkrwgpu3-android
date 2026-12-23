#include "common/EngineEvent.h"
#include "common/EngineInput.h"
#include "common/EngineResult.h"
#include "common/EngineSession.h"
#include "common/OutputSnapshot.h"
#include "common/SessionWait.h"

#include <cassert>
#include <cstdint>
#include <string>
#include <thread>
#include <type_traits>

static_assert(static_cast<int>(krkrwgpu3::EngineResult::Continue) !=
                  static_cast<int>(krkrwgpu3::EngineResult::Success),
              "Continue and Success share a value");
static_assert(static_cast<int>(krkrwgpu3::EngineResult::Continue) !=
                  static_cast<int>(krkrwgpu3::EngineResult::Failure),
              "Continue and Failure share a value");
static_assert(static_cast<int>(krkrwgpu3::EngineResult::Success) !=
                  static_cast<int>(krkrwgpu3::EngineResult::Failure),
              "Success and Failure share a value");
static_assert(sizeof(krkrwgpu3::EngineResult) == sizeof(int), "EngineResult layout");
static_assert(sizeof(krkrwgpu3::EventType) == sizeof(int), "EventType layout");
static_assert(sizeof(krkrwgpu3::InputPhase) == sizeof(int), "InputPhase layout");
static_assert(sizeof(krkrwgpu3::CoordinateSpace) == sizeof(int), "CoordinateSpace layout");
static_assert(std::is_same<decltype(krkrwgpu3::EngineEvent::timestampNs), uint64_t>::value,
              "timestamp field type");
static_assert(std::is_same<decltype(krkrwgpu3::EngineEvent::deviceId), uint32_t>::value,
              "device id field type");
static_assert(std::is_same<decltype(krkrwgpu3::EngineEvent::pointerId), uint32_t>::value,
              "pointer id field type");
static_assert(std::is_same<decltype(krkrwgpu3::EngineEvent::text), std::string>::value,
              "text field owns a copy");
static_assert(alignof(krkrwgpu3::EngineEvent) >= alignof(uint64_t), "EngineEvent alignment");
static_assert(std::is_same<decltype(krkrwgpu3::EngineEventHost::mapPointer),
                           bool (*)(void*, float, float, int&, int&)>::value,
              "mapPointer callback signature");
static_assert(std::is_same<decltype(krkrwgpu3::EngineEventHost::windowLogicalSize),
                           bool (*)(void*, int&, int&)>::value,
              "windowLogicalSize callback signature");
static_assert(std::is_same<decltype(&krkrwgpu3::StartEngine),
                           krkrwgpu3::EngineResult (*)(int, char**)>::value,
              "StartEngine signature");
static_assert(std::is_same<decltype(&krkrwgpu3::HandleEngineEvent),
                           krkrwgpu3::EngineResult (*)(const krkrwgpu3::EngineEvent&)>::value,
              "HandleEngineEvent signature");
static_assert(std::is_same<decltype(&krkrwgpu3::TickEngine), krkrwgpu3::EngineResult (*)()>::value,
              "TickEngine signature");
static_assert(std::is_same<decltype(&krkrwgpu3::DestroyEngine), void (*)()>::value,
              "DestroyEngine signature");

int main()
{
    const int continueValue = static_cast<int>(krkrwgpu3::EngineResult::Continue);
    const int successValue = static_cast<int>(krkrwgpu3::EngineResult::Success);
    const int failureValue = static_cast<int>(krkrwgpu3::EngineResult::Failure);
    assert(continueValue != successValue && continueValue != failureValue &&
           successValue != failureValue);

    krkrwgpu3::EngineEvent event;
    event.type = krkrwgpu3::EventType::TextInput;
    event.timestampNs = 123456789ULL;
    event.deviceId = 3;
    event.pointerId = 7;
    event.phase = krkrwgpu3::InputPhase::Down;
    event.space = krkrwgpu3::CoordinateSpace::Normalized;
    event.x = 0.25f;
    event.y = 0.75f;
    event.logicalW = 800;
    event.logicalH = 500;
    event.pixelsW = 1600;
    event.pixelsH = 1000;
    event.keycode = 42;
    event.scancode = krkrwgpu3::kEngineKeyF1;
    event.mod = 1;
    event.text = "abc";
    krkrwgpu3::EngineEvent copy = event;
    copy.text += 'd';
    assert(copy.text == "abcd");
    assert(event.text == "abc");
    assert(event.type == krkrwgpu3::EventType::TextInput);
    assert(event.timestampNs == 123456789ULL);
    assert(event.deviceId == 3 && event.pointerId == 7);
    assert(event.phase == krkrwgpu3::InputPhase::Down);
    assert(event.space == krkrwgpu3::CoordinateSpace::Normalized);
    assert(event.x == 0.25f && event.y == 0.75f);
    assert(event.logicalW == 800 && event.logicalH == 500);
    assert(event.pixelsW == 1600 && event.pixelsH == 1000);
    assert(event.keycode == 42 && event.scancode == 58 && event.mod == 1);

    krkrwgpu3::SessionWait<std::string> request;
    const auto first = request.Begin();
    assert(first && !request.Begin());
    assert(!request.Wait([] { return true; }));
    const auto second = request.Begin();
    assert(second && second != first);
    request.Complete(first, "stale");
    request.Complete(second, "ok");
    request.Complete(second, "duplicate");
    assert(request.Wait([] { return false; }) == "ok");
    const auto third = request.Begin();
    assert(third);
    std::thread worker([&] { request.Stop(); });
    assert(!request.Wait([] { return false; }));
    worker.join();
    request.Complete(third, "late");
    assert(!request.Begin());

    krkrwgpu3::OutputSize size;
    assert(!size.Valid());
    size = {800, 500, 1600, 1000};
    assert(size.Valid());
    assert((size == krkrwgpu3::OutputSize{800, 500, 1600, 1000}));
    assert((!(size == krkrwgpu3::OutputSize{800, 500, 1600, 999})));

    krkrwgpu3::OutputSnapshot frame{4, {800, 500, 1600, 1000}, true, 640, 360, 0, 50, 2.5f};
    int x, y;
    assert(!frame.Map(3, 0, 0, x, y));
    for (int i : {0, 639})
        for (int j : {0, 359})
        {
            assert(frame.Map(4, (i + .5f) / 640, (50 + (j + .5f) * 2.5f) / 1000, x, y));
            assert(int((x - frame.left) / frame.scale) == i);
            assert(int((y - frame.top) / frame.scale) == j);
        }
    assert(frame.Map(4, .5f, 0, x, y) && y < frame.top);
    assert(!frame.Map(4, -0.01f, .5f, x, y));
    frame.drawable = false;
    assert(frame.Map(4, .5f, .5f, x, y) && x == 400 && y == 250);
    frame.size.logicalH = 0;
    assert(!frame.Map(4, 0, 0, x, y));
    frame.size.logicalH = 500;
    frame.scale = 0;
    assert(!frame.Map(4, 0, 0, x, y));
    return 0;
}
