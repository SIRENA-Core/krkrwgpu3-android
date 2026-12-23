#include "common/HostUiRequests.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

// The request table calls krkrwgpu3::CancelDialogWait from Wait(); the host
// contract supplies this controllable stub instead of linking the engine.
namespace
{
std::atomic<bool> g_cancel{false};
}

namespace krkrwgpu3
{
bool CancelDialogWait()
{
    return g_cancel.load(std::memory_order_acquire);
}
}

using krkrwgpu3::hostui::Kind;
using krkrwgpu3::hostui::RequestTable;
using krkrwgpu3::hostui::Result;

static_assert(static_cast<int>(Kind::Input) == 0, "Input kind value");
static_assert(static_cast<int>(Kind::Message) == 1, "Message kind value");
static_assert(static_cast<int>(Kind::Menu) == 2, "Menu kind value");
static_assert(static_cast<int>(Kind::File) == 3, "File kind value");
static_assert(krkrwgpu3::hostui::kKindInput == 0, "kKindInput value");
static_assert(krkrwgpu3::hostui::kKindMessage == 1, "kKindMessage value");
static_assert(krkrwgpu3::hostui::kKindMenu == 2, "kKindMenu value");
static_assert(krkrwgpu3::hostui::kKindFile == 3, "kKindFile value");
static_assert(std::is_same<decltype(RequestTable().Begin(krkrwgpu3::hostui::kKindInput)),
                           uint64_t>::value,
              "request id type");

static void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "HostUiContract failed: %s:%d: %s\n", file, line, expr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

static void TestKindsAndIds()
{
    RequestTable table;
    CHECK(!krkrwgpu3::hostui::IsValidKind(-1));
    CHECK(!krkrwgpu3::hostui::IsValidKind(4));
    CHECK(krkrwgpu3::hostui::IsValidKind(0));
    CHECK(krkrwgpu3::hostui::IsValidKind(3));
    CHECK(table.Begin(-1) == 0);
    CHECK(table.Begin(4) == 0);
    CHECK(table.PendingCount() == 0);

    const uint64_t a = table.Begin(krkrwgpu3::hostui::kKindInput);
    const uint64_t b = table.Begin(krkrwgpu3::hostui::kKindMessage);
    const uint64_t c = table.Begin(krkrwgpu3::hostui::kKindMenu);
    const uint64_t d = table.Begin(krkrwgpu3::hostui::kKindFile);
    CHECK(a > 0 && b > a && c > b && d > c);
    CHECK(table.PendingCount() == 4);
    CHECK(table.IsPending(a) && table.IsPending(d));
    CHECK(!table.IsPending(0));

    // The request id counter is shared by every table instance.
    RequestTable other;
    const uint64_t e = other.Begin(krkrwgpu3::hostui::kKindInput);
    CHECK(e > d);

    // Requests() is a stable process-wide singleton.
    CHECK(&krkrwgpu3::hostui::Requests() == &krkrwgpu3::hostui::Requests());
    const uint64_t f = krkrwgpu3::hostui::Requests().Begin(krkrwgpu3::hostui::kKindFile);
    CHECK(f > e);
    CHECK(krkrwgpu3::hostui::Requests().Complete(krkrwgpu3::hostui::kKindFile, f, 0, "ok"));
    const auto result = krkrwgpu3::hostui::Requests().Wait(f);
    CHECK(result && result->code == 0 && result->text == "ok");
    CHECK(krkrwgpu3::hostui::Requests().PendingCount() == 0);
}

static void TestSingleCompletion()
{
    RequestTable table;
    const uint64_t request = table.Begin(krkrwgpu3::hostui::kKindInput);
    CHECK(request > 0);
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindInput, 0, 0, "x"));
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindInput, request + 1000, 0, "x"));
    CHECK(!table.Complete(-1, request, 0, "x"));
    CHECK(!table.Complete(4, request, 0, "x"));
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindMessage, request, 0, "x"));
    CHECK(table.IsPending(request));
    CHECK(table.Complete(krkrwgpu3::hostui::kKindInput, request, 7, "hello"));
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindInput, request, 8, "duplicate"));
    CHECK(!table.IsPending(request));

    const auto result = table.Wait(request);
    CHECK(result && result->code == 7 && result->text == "hello");
    CHECK(table.PendingCount() == 0);
    // Late callback after Wait removed the entry is ignored.
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindInput, request, 9, "late"));
    CHECK(!table.Wait(request).has_value());
}

static void TestWaitForCompletionFromAnotherThread()
{
    RequestTable table;
    for (int kind = 0; kind <= 3; ++kind)
    {
        const uint64_t request = table.Begin(kind);
        std::optional<Result> result;
        std::thread waiter([&] { result = table.Wait(request); });
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        std::thread completer([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            CHECK(table.Complete(kind, request, 100 + kind, "text-" + std::to_string(kind)));
        });
        completer.join();
        waiter.join();
        CHECK(result && result->code == 100 + kind);
        CHECK(result->text == "text-" + std::to_string(kind));
        CHECK(!table.Complete(kind, request, -1, "late"));
    }
    CHECK(table.PendingCount() == 0);
}

static void TestCancelDialogWait()
{
    RequestTable table;
    g_cancel.store(true, std::memory_order_release);
    const uint64_t request = table.Begin(krkrwgpu3::hostui::kKindFile);
    CHECK(request > 0);
    // Already-completed entries are also dropped when cancellation is pending.
    CHECK(table.Complete(krkrwgpu3::hostui::kKindFile, request, 0, "done"));
    CHECK(!table.Wait(request).has_value());
    CHECK(table.PendingCount() == 0);
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindFile, request, 0, "late"));

    const uint64_t waitingRequest = table.Begin(krkrwgpu3::hostui::kKindMenu);
    CHECK(!table.Wait(waitingRequest).has_value());
    CHECK(table.PendingCount() == 0);
    g_cancel.store(false, std::memory_order_release);
}

static void TestCancelAllWakesWaiter()
{
    g_cancel.store(false, std::memory_order_release);
    RequestTable table;
    const uint64_t first = table.Begin(krkrwgpu3::hostui::kKindMenu);
    const uint64_t second = table.Begin(krkrwgpu3::hostui::kKindMessage);
    const uint64_t third = table.Begin(krkrwgpu3::hostui::kKindFile);
    std::optional<Result> result;
    std::atomic<bool> started{false};
    std::thread waiter([&] {
        started.store(true, std::memory_order_release);
        result = table.Wait(first);
    });
    while (!started.load(std::memory_order_acquire))
        std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    table.CancelAll();
    waiter.join();
    CHECK(!result.has_value());
    CHECK(table.PendingCount() == 0);
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindMenu, first, 0, "late"));
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindMessage, second, 0, "late"));
    CHECK(!table.Complete(krkrwgpu3::hostui::kKindFile, third, 0, "late"));
    CHECK(!table.Wait(second).has_value());

    // CancelAll on an empty table is a no-op.
    table.CancelAll();
    CHECK(table.PendingCount() == 0);
}

static void TestConcurrentRequests()
{
    constexpr int kCount = 32;
    RequestTable table;
    std::vector<uint64_t> ids(kCount);
    std::vector<std::optional<Result>> results(kCount);
    for (int i = 0; i < kCount; ++i)
    {
        ids[i] = table.Begin(i % 4);
        CHECK(ids[i] > 0);
        if (i > 0)
            CHECK(ids[i] > ids[i - 1]);
    }
    CHECK(table.PendingCount() == static_cast<size_t>(kCount));

    std::vector<std::thread> waiters;
    waiters.reserve(kCount);
    for (int i = 0; i < kCount; ++i)
        waiters.emplace_back([&, i] { results[static_cast<size_t>(i)] = table.Wait(ids[static_cast<size_t>(i)]); });

    std::vector<std::thread> completers;
    completers.reserve(4);
    for (int part = 0; part < 4; ++part)
    {
        completers.emplace_back([&, part] {
            for (int i = part; i < kCount; i += 4)
            {
                const int kind = i % 4;
                // Duplicate callbacks from other threads are rejected.
                CHECK(table.Complete(kind, ids[static_cast<size_t>(i)], i * 10,
                                     "text-" + std::to_string(i)));
                CHECK(!table.Complete(kind, ids[static_cast<size_t>(i)], -1, "duplicate"));
            }
        });
    }
    for (auto& thread : completers)
        thread.join();
    for (auto& thread : waiters)
        thread.join();
    for (int i = 0; i < kCount; ++i)
    {
        CHECK(results[static_cast<size_t>(i)].has_value());
        CHECK(results[static_cast<size_t>(i)]->code == i * 10);
        CHECK(results[static_cast<size_t>(i)]->text == "text-" + std::to_string(i));
    }
    CHECK(table.PendingCount() == 0);
}

static void TestConcurrentDuplicateCompletion()
{
    RequestTable table;
    const uint64_t request = table.Begin(krkrwgpu3::hostui::kKindMessage);
    std::atomic<int> accepted{0};
    std::vector<std::thread> racers;
    for (int i = 0; i < 8; ++i)
    {
        racers.emplace_back([&, i] {
            if (table.Complete(krkrwgpu3::hostui::kKindMessage, request, i, "r" + std::to_string(i)))
                accepted.fetch_add(1, std::memory_order_relaxed);
        });
    }
    for (auto& thread : racers)
        thread.join();
    CHECK(accepted.load() == 1);
    const auto result = table.Wait(request);
    CHECK(result && result->code >= 0 && result->code < 8);
    CHECK(result->text == "r" + std::to_string(result->code));
    CHECK(table.PendingCount() == 0);
}

static void TestWaitAndCompleteRace()
{
    g_cancel.store(false, std::memory_order_release);
    for (int iteration = 0; iteration < 50; ++iteration)
    {
        RequestTable table;
        const uint64_t request = table.Begin(krkrwgpu3::hostui::kKindInput);
        std::optional<Result> result;
        std::thread waiter([&] { result = table.Wait(request); });
        std::thread completer([&] {
            table.Complete(krkrwgpu3::hostui::kKindInput, request, 42, "value");
        });
        waiter.join();
        completer.join();
        CHECK(result.has_value());
        CHECK(result->code == 42);
        CHECK(result->text == "value");
        CHECK(table.PendingCount() == 0);
    }
}

static void TestCancelWhileWaiting()
{
    for (int iteration = 0; iteration < 20; ++iteration)
    {
        g_cancel.store(false, std::memory_order_release);
        RequestTable table;
        const uint64_t request = table.Begin(krkrwgpu3::hostui::kKindMenu);
        std::optional<Result> result;
        std::thread waiter([&] { result = table.Wait(request); });
        std::thread completer([&] {
            for (;;)
            {
                if (table.Complete(krkrwgpu3::hostui::kKindMenu, request, 5, "ok"))
                    break;
                // Entry was dropped by CancelAll; stop trying.
                if (table.PendingCount() == 0 && !table.IsPending(request))
                    break;
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        table.CancelAll();
        waiter.join();
        completer.join();
        CHECK(!result.has_value() || (result->code == 5 && result->text == "ok"));
        CHECK(table.PendingCount() == 0);
    }
    CHECK(!g_cancel.load());
}

int main()
{
    TestKindsAndIds();
    TestSingleCompletion();
    TestWaitForCompletionFromAnotherThread();
    TestCancelDialogWait();
    TestCancelAllWakesWaiter();
    TestConcurrentRequests();
    TestConcurrentDuplicateCompletion();
    TestWaitAndCompleteRace();
    TestCancelWhileWaiting();
    std::puts("HostUiContract passed");
    return 0;
}
