// clang++ -std=c++17 -pthread tests/macos/audio_lifetime.cpp -o /tmp/audio_lifetime
#include "../../macos/AudioCallbackLifetime.h"

#include <cassert>
#include <thread>

int main()
{
    AudioCallbackLifetime idle;
    assert(idle.DropLast());

    for (bool releaseFirst : {false, true})
    {
        AudioCallbackLifetime lifetime;
        lifetime.Enter();
        auto callback = [&] { return lifetime.DropLast(); };
        auto release = [&] { return lifetime.DropLast(); };
        bool first = releaseFirst ? release() : callback();
        bool last = releaseFirst ? callback() : release();
        assert(!first && last);
    }

    for (int i = 0; i < 1000; ++i)
    {
        AudioCallbackLifetime lifetime;
        lifetime.Enter();
        lifetime.Enter();
        std::atomic<int> finalizers{0};
        auto finish = [&] {
            if (lifetime.DropLast())
                ++finalizers;
        };
        std::thread a(finish);
        std::thread b(finish);
        finish();
        a.join();
        b.join();
        assert(finalizers == 1);
    }
}
