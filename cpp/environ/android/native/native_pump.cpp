#include "common/EngineEvent.h"
#include "common/PlatformPump.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace
{
std::atomic<bool> pumpReady{false};
std::mutex waitMutex;
std::condition_variable waitChanged;
uint64_t wakeGeneration = 0;
} // namespace

namespace krkrwgpu3
{
namespace platform
{
void InitializePump()
{
    {
        std::lock_guard<std::mutex> lock(waitMutex);
        ++wakeGeneration;
    }
    pumpReady.store(true, std::memory_order_release);
    waitChanged.notify_all();
}

void ShutdownPump()
{
    pumpReady.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(waitMutex);
        ++wakeGeneration;
    }
    waitChanged.notify_all();
}

// UI input, lifecycle and resize notifications enter the Rust session queue
// directly through JNI, so the native platform queue is always empty.
int PollEvent(EngineEvent&)
{
    return 0;
}

int WaitEvent(EngineEvent&, int timeoutMs, uint64_t seenSequence)
{
    if (timeoutMs <= 0)
        return 0;
    const auto bounded = std::chrono::milliseconds(std::min(timeoutMs, 16));
    std::unique_lock<std::mutex> lock(waitMutex);
    if (wakeGeneration != seenSequence)
        return 0;
    waitChanged.wait_for(lock, bounded,
                         [seenSequence] { return wakeGeneration != seenSequence; });
    return 0;
}

uint64_t WakeSequence()
{
    std::lock_guard<std::mutex> lock(waitMutex);
    return wakeGeneration;
}

void Wake()
{
    {
        std::lock_guard<std::mutex> lock(waitMutex);
        ++wakeGeneration;
    }
    waitChanged.notify_all();
}

bool QuitPending()
{
    return false;
}

uint64_t NowNs()
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    return ns > 0 ? static_cast<uint64_t>(ns) : 0;
}
} // namespace platform
} // namespace krkrwgpu3
