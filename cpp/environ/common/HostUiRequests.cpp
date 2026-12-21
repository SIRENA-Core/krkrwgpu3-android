#include "HostUiRequests.h"

#include "common/EngineSession.h"

#include <atomic>
#include <chrono>

namespace
{
uint64_t NextRequestId()
{
    static std::atomic<uint64_t> next{0};
    for (;;)
    {
        const uint64_t id = next.fetch_add(1, std::memory_order_relaxed) + 1;
        if (id != 0)
            return id;
    }
}
} // namespace

namespace krkrwgpu3
{
namespace hostui
{
bool IsValidKind(int kind)
{
    return kind >= kKindInput && kind <= kKindFile;
}

uint64_t RequestTable::Begin(int kind)
{
    if (!IsValidKind(kind))
        return 0;
    Entry entry;
    entry.kind = kind;
    const uint64_t id = NextRequestId();
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.emplace(id, std::move(entry));
    return id;
}

bool RequestTable::Complete(int kind, uint64_t request, int code, const std::string& text)
{
    if (!IsValidKind(kind) || request == 0)
        return false;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pending_.find(request);
    if (it == pending_.end() || it->second.done || it->second.kind != kind)
        return false;
    it->second.done = true;
    it->second.code = code;
    it->second.text = text;
    changed_.notify_all();
    return true;
}

std::optional<Result> RequestTable::Wait(uint64_t request)
{
    if (request == 0)
        return std::nullopt;
    for (;;)
    {
        if (krkrwgpu3::CancelDialogWait())
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = pending_.find(request);
            if (it != pending_.end())
                pending_.erase(it);
            changed_.notify_all();
            return std::nullopt;
        }
        std::unique_lock<std::mutex> lock(mutex_);
        auto it = pending_.find(request);
        if (it == pending_.end())
            return std::nullopt;
        if (it->second.done)
        {
            Result result{it->second.code, std::move(it->second.text)};
            pending_.erase(it);
            changed_.notify_all();
            return result;
        }
        changed_.wait_for(lock, std::chrono::milliseconds(20));
    }
}

void RequestTable::CancelAll()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (pending_.empty())
        return;
    pending_.clear();
    changed_.notify_all();
}

std::size_t RequestTable::PendingCount() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.size();
}

bool RequestTable::IsPending(uint64_t request) const
{
    if (request == 0)
        return false;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pending_.find(request);
    return it != pending_.end() && !it->second.done;
}

RequestTable& Requests()
{
    static RequestTable table;
    return table;
}
} // namespace hostui
} // namespace krkrwgpu3
