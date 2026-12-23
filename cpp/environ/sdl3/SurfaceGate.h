#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace krkrwgpu3
{
// Single SDLThread consumer. Never hold this mutex while entering SDL, Java
// or the driver. Only short, CPU-bounded operations may hold a lease.
class SurfaceGate
{
    std::mutex mutex;
    std::condition_variable idle;
    uint64_t generation = 0;
    bool ready = false;
    bool active = false;

public:
    uint64_t Create()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (active || ready)
            return 0;
        ready = true;
        return ++generation;
    }

    uint64_t Begin()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!ready || active)
            return 0;
        active = true;
        return generation;
    }

    bool Current(uint64_t id)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return ready && generation == id;
    }

    void End(uint64_t id)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (generation == id)
        {
            active = false;
            idle.notify_all();
        }
    }

    void Destroy(uint64_t id)
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (generation != id)
            return;
        ready = false;
        idle.wait(lock, [&] { return !active || generation != id; });
    }
};
} // namespace krkrwgpu3
