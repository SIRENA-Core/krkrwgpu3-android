#include "PlatformView.h"
#include "common/OutputSnapshot.h"
#include "sdl3/SurfaceGate.h"
#include <atomic>
#include <thread>
#include <cassert>

int main()
{
    krkrwgpu3::SurfaceGate gate;
    const auto id = gate.Create();
    assert(id && gate.Begin() == id && !gate.Begin());
    std::atomic<bool> closed{false};
    std::thread ui([&] {
        gate.Destroy(id);
        closed = true;
    });
    while (gate.Current(id))
        std::this_thread::yield();
    assert(!closed && !gate.Begin() && !gate.Create());
    gate.End(id);
    ui.join();
    assert(closed && !gate.Begin());
    const auto next = gate.Create();
    gate.Destroy(id);
    assert(next != id && gate.Begin() == next);
    gate.End(next);
    gate.Destroy(next);

    WindowTextureLoan owner;
    int window = 1, target = 2;
    {
        TVPSprite sprite;
        sprite.texture.swTexture = &window;
        sprite.width = 640;
        owner.Bind(sprite, &target, 1280, 720);
        assert(sprite.texture.swTexture == &target);
        {
            WindowTextureLoan replacement;
            replacement.Bind(sprite, &target, 800, 600);
            owner.Reset();
            assert(sprite.width == 800);
        }
        assert(!sprite.loan && sprite.texture.swTexture == &window && sprite.width == 640);
        owner.Bind(sprite, &target, 10, 10);
    }
    owner.Reset();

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
    frame.drawable = false;
    assert(frame.Map(4, .5f, .5f, x, y) && x == 400 && y == 250);
    frame.size.logicalH = 0;
    assert(!frame.Map(4, 0, 0, x, y));
}
