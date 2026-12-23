#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>

namespace krkrwgpu3
{
// The engine owner thread owns a single outstanding request of each kind.
// Callback threads only see a token, never a script object or a pointer to a
// caller's stack.
template <typename T>
class SessionWait
{
    std::mutex mutex;
    std::condition_variable changed;
    uintptr_t token = 0;
    bool pending = false;
    bool stopped = false;
    bool legacy = false;
    std::optional<T> result;

public:
    uintptr_t Begin(bool allowLegacy = false)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (pending || stopped || token == UINTPTR_MAX)
            return 0;
        pending = true;
        legacy = allowLegacy;
        result.reset();
        return ++token;
    }

    void Complete(uintptr_t id, T value)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!pending || stopped || result || (id != token && !(legacy && !id)))
            return;
        result.emplace(std::move(value));
        changed.notify_one();
    }

    void Stop()
    {
        std::lock_guard<std::mutex> lock(mutex);
        stopped = true;
        changed.notify_all();
    }

    template <typename Cancel>
    std::optional<T> Wait(Cancel cancel)
    {
        std::unique_lock<std::mutex> lock(mutex);
        while (pending && !stopped && !result)
        {
            lock.unlock();
            const bool cancelled = cancel();
            lock.lock();
            if (cancelled)
                break;
            changed.wait_for(lock, std::chrono::milliseconds(20),
                             [&] { return stopped || result.has_value(); });
        }
        pending = false;
        return stopped ? std::nullopt : std::move(result);
    }
};

void StopMenuWait();
void StopFileWait();
} // namespace krkrwgpu3
