#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace krkrwgpu3
{
namespace hostui
{
// Request kinds shared with the Java hosts: 0 input, 1 message, 2 menu, 3 file.
enum class Kind : int
{
    Input = 0,
    Message = 1,
    Menu = 2,
    File = 3,
};

inline constexpr int kKindInput = static_cast<int>(Kind::Input);
inline constexpr int kKindMessage = static_cast<int>(Kind::Message);
inline constexpr int kKindMenu = static_cast<int>(Kind::Menu);
inline constexpr int kKindFile = static_cast<int>(Kind::File);

bool IsValidKind(int kind);

struct Result
{
    int code = -1;
    std::string text;
};

// Thread-safe single-completion request table shared by every Android host.
// Begin assigns a globally monotonic request id (>0) and registers it;
// Complete accepts exactly one result for a matching pending id/kind;
// Wait removes the entry and returns nullopt when cancelled through
// krkrwgpu3::CancelDialogWait() or CancelAll(). Late or duplicate host
// callbacks find no entry and become no-ops.
class RequestTable
{
    struct Entry
    {
        int kind = 0;
        bool done = false;
        int code = -1;
        std::string text;
    };

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::unordered_map<uint64_t, Entry> pending_;

public:
    uint64_t Begin(int kind);
    bool Complete(int kind, uint64_t request, int code, const std::string& text);
    std::optional<Result> Wait(uint64_t request);
    void CancelAll();

    std::size_t PendingCount() const;
    bool IsPending(uint64_t request) const;
};

using HostUiRequests = RequestTable;

// Process-wide request table. Only the engine owner thread waits on a request;
// host callback threads only complete by id.
RequestTable& Requests();
} // namespace hostui
} // namespace krkrwgpu3
