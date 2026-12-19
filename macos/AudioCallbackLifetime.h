#pragma once

#include <atomic>

// The control thread owns one reference until the audio unit is disposed.
// Each callback holds another until its final access to the buffer.
class AudioCallbackLifetime
{
    std::atomic<unsigned> references{1};

public:
    void Enter()
    {
        references.fetch_add(1, std::memory_order_relaxed);
    }

    [[nodiscard]] bool DropLast()
    {
        return references.fetch_sub(1, std::memory_order_acq_rel) == 1;
    }
};
