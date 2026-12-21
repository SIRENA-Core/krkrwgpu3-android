#include "RustBridge.h"
#include "common/EngineEvent.h"
#include "common/PlatformPump.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

constexpr int kWaitPlanMs = 200;
constexpr int kWakeRounds = 40;

struct SessionState
{
    std::atomic<uint32_t> startCalls{0};
    std::atomic<uint32_t> tickCalls{0};
    std::atomic<uint32_t> destroyCalls{0};
    std::atomic<uint32_t> handleCalls{0};
    std::atomic<uint32_t> pointerDowns{0};
    std::atomic<uint32_t> foregrounds{0};
};

SessionState g_session;

int32_t StartCallback(void*, int, char* const*) noexcept
{
    g_session.startCalls.fetch_add(1, std::memory_order_relaxed);
    return KR_SESSION_CONTINUE;
}

int32_t HandleCallback(void*, const KrEngineEvent* raw) noexcept
{
    if (!raw)
        return KR_SESSION_FAILURE;
    g_session.handleCalls.fetch_add(1, std::memory_order_relaxed);
    if (raw->type == static_cast<uint32_t>(krkrwgpu3::EventType::PointerDown))
        g_session.pointerDowns.fetch_add(1, std::memory_order_relaxed);
    else if (raw->type == static_cast<uint32_t>(krkrwgpu3::EventType::EnterForeground))
        g_session.foregrounds.fetch_add(1, std::memory_order_relaxed);
    return KR_SESSION_CONTINUE;
}

int32_t TickCallback(void*) noexcept
{
    g_session.tickCalls.fetch_add(1, std::memory_order_relaxed);
    return KR_SESSION_CONTINUE;
}

void DestroyCallback(void*) noexcept
{
    g_session.destroyCalls.fetch_add(1, std::memory_order_relaxed);
}

extern "C" void SessionWaker(void*) noexcept
{
    krkrwgpu3::platform::Wake();
}

KrEngineEvent MakeEvent(krkrwgpu3::EventType type, float x = 0.0f)
{
    KrEngineEvent raw{};
    raw.size = static_cast<uint32_t>(sizeof(KrEngineEvent));
    raw.type = static_cast<uint32_t>(type);
    raw.timestamp_ns = krkrwgpu3::platform::NowNs();
    raw.phase = type == krkrwgpu3::EventType::PointerDown
                    ? static_cast<uint32_t>(krkrwgpu3::InputPhase::Down)
                    : static_cast<uint32_t>(krkrwgpu3::InputPhase::None);
    raw.space = static_cast<uint32_t>(krkrwgpu3::CoordinateSpace::Normalized);
    raw.x = x;
    return raw;
}

int Fail(const char* reason)
{
    std::fprintf(stderr, "pump_contract: FAIL %s\n", reason);
    return 1;
}

int FailValue(const char* reason, long long value)
{
    std::fprintf(stderr, "pump_contract: FAIL %s (%lld)\n", reason, value);
    return 1;
}

int64_t ElapsedUs(const Clock::time_point& start)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
}

// Two-phase rendezvous: the owner samples WakeSequence() and computes its wait
// plan, then Run() lets the injector thread finish its wake action before
// returning so the owner can call WaitEvent() with the stale sequence.
class InjectBarrier
{
public:
    template <typename Inject>
    void Run(Inject&& inject)
    {
        std::thread injector([this, inject = std::forward<Inject>(inject)]() mutable {
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cv.wait(lock, [this] { return m_ownerReady; });
            }
            inject();
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_injectDone = true;
            }
            m_cv.notify_all();
        });
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_ownerReady = true;
        }
        m_cv.notify_all();
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_injectDone; });
        }
        injector.join();
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_ownerReady = false;
    bool m_injectDone = false;
};
} // namespace

int main()
{
    const uint64_t initialSequence = krkrwgpu3::platform::WakeSequence();
    krkrwgpu3::platform::InitializePump();
    if (krkrwgpu3::platform::WakeSequence() == initialSequence)
        return Fail("InitializePump did not advance WakeSequence");

    KrSessionCallbacks callbacks{};
    callbacks.size = static_cast<uint32_t>(sizeof(KrSessionCallbacks));
    callbacks.version = KR_SESSION_ABI_VERSION;
    callbacks.context = &g_session;
    callbacks.start_engine = StartCallback;
    callbacks.handle_event = HandleCallback;
    callbacks.tick = TickCallback;
    callbacks.destroy = DestroyCallback;
    const uint64_t id = kr_session_create(KR_SESSION_ABI_VERSION, &callbacks);
    if (!id)
        return Fail("kr_session_create failed");
    if (kr_session_set_waker(id, SessionWaker, nullptr) != KR_SESSION_OK)
        return Fail("kr_session_set_waker failed");
    if (kr_session_start(id, 0, nullptr) != KR_SESSION_CONTINUE)
        return Fail("kr_session_start did not continue");
    if (g_session.startCalls.load() != 1)
        return Fail("start callback count");

    krkrwgpu3::EngineEvent ignored;
    uint64_t seen = krkrwgpu3::platform::WakeSequence();

    // Touch: Rust session post triggers the platform waker before WaitEvent.
    int waitMs = kWaitPlanMs;
    InjectBarrier touchBarrier;
    int32_t touchPost = -99;
    touchBarrier.Run([&] {
        const KrEngineEvent event = MakeEvent(krkrwgpu3::EventType::PointerDown, 0.25f);
        touchPost = kr_session_post(id, &event);
    });
    if (touchPost != KR_SESSION_OK)
        return Fail("touch post rejected");
    if (krkrwgpu3::platform::WakeSequence() == seen)
        return Fail("touch post did not advance WakeSequence");
    auto start = Clock::now();
    int waitResult = krkrwgpu3::platform::WaitEvent(ignored, waitMs, seen);
    const int64_t touchUs = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("touch WaitEvent result");
    if (touchUs >= 60000)
        return FailValue("touch wake waited for timeout (us)", touchUs);
    const uint32_t downsBefore = g_session.pointerDowns.load();
    if (kr_session_tick(id) != KR_SESSION_CONTINUE)
        return Fail("touch tick result");
    if (g_session.pointerDowns.load() != downsBefore + 1)
        return Fail("touch handle count");
    if (g_session.tickCalls.load() == 0)
        return Fail("touch tick callback not invoked");
    seen = krkrwgpu3::platform::WakeSequence();

    // Resume: lifecycle/foreground event posted from another thread.
    waitMs = kWaitPlanMs;
    InjectBarrier resumeBarrier;
    int32_t resumePost = -99;
    resumeBarrier.Run([&] {
        const KrEngineEvent event = MakeEvent(krkrwgpu3::EventType::EnterForeground);
        resumePost = kr_session_post(id, &event);
    });
    if (resumePost != KR_SESSION_OK)
        return Fail("resume post rejected");
    if (krkrwgpu3::platform::WakeSequence() == seen)
        return Fail("resume post did not advance WakeSequence");
    start = Clock::now();
    waitResult = krkrwgpu3::platform::WaitEvent(ignored, waitMs, seen);
    const int64_t resumeUs = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("resume WaitEvent result");
    if (resumeUs >= 60000)
        return FailValue("resume wake waited for timeout (us)", resumeUs);
    const uint32_t foregroundsBefore = g_session.foregrounds.load();
    if (kr_session_tick(id) != KR_SESSION_CONTINUE)
        return Fail("resume tick result");
    if (g_session.foregrounds.load() != foregroundsBefore + 1)
        return Fail("resume handle count");
    seen = krkrwgpu3::platform::WakeSequence();

    // Timer/user message: the platform pump itself is woken from a worker.
    waitMs = kWaitPlanMs;
    InjectBarrier timerBarrier;
    timerBarrier.Run([] { krkrwgpu3::platform::Wake(); });
    if (krkrwgpu3::platform::WakeSequence() == seen)
        return Fail("timer wake did not advance WakeSequence");
    start = Clock::now();
    waitResult = krkrwgpu3::platform::WaitEvent(ignored, waitMs, seen);
    const int64_t timerUs = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("timer WaitEvent result");
    if (timerUs >= 60000)
        return FailValue("timer wake waited for timeout (us)", timerUs);
    seen = krkrwgpu3::platform::WakeSequence();
    start = Clock::now();
    waitResult = krkrwgpu3::platform::WaitEvent(ignored, 25, seen);
    const int64_t bounded25Us = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("bounded 25ms WaitEvent result");
    if (bounded25Us < 14000 || bounded25Us >= 100000)
        return FailValue("bounded 25ms wait not clamped near 16ms (us)", bounded25Us);
    seen = krkrwgpu3::platform::WakeSequence();
    if (kr_session_tick(id) != KR_SESSION_CONTINUE)
        return Fail("timer tick result");

    // Stop: request_stop from a worker only wakes through the Rust waker.
    waitMs = kWaitPlanMs;
    InjectBarrier stopBarrier;
    int32_t stopResult = -99;
    stopBarrier.Run([&] { stopResult = kr_session_request_stop(id); });
    if (stopResult != KR_SESSION_OK)
        return Fail("stop request rejected");
    if (krkrwgpu3::platform::WakeSequence() == seen)
        return Fail("stop wake did not advance WakeSequence");
    start = Clock::now();
    waitResult = krkrwgpu3::platform::WaitEvent(ignored, waitMs, seen);
    const int64_t stopUs = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("stop WaitEvent result");
    if (stopUs >= 60000)
        return FailValue("stop wake waited for timeout (us)", stopUs);
    if (kr_session_stopping(id) != 1)
        return Fail("session not stopping after request_stop");
    seen = krkrwgpu3::platform::WakeSequence();
    if (kr_session_tick(id) != KR_SESSION_SUCCESS)
        return Fail("tick after stop did not return success");
    if (g_session.destroyCalls.load() != 0)
        return Fail("destroy ran before owner quit");
    kr_session_quit(id);
    if (g_session.destroyCalls.load() != 1)
        return Fail("destroy callback count after quit");

    // Bounded wait clamp and zero timeout.
    seen = krkrwgpu3::platform::WakeSequence();
    start = Clock::now();
    waitResult = krkrwgpu3::platform::WaitEvent(ignored, 100, seen);
    const int64_t clampUs = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("clamp WaitEvent result");
    if (clampUs <= 5000 || clampUs >= 80000)
        return FailValue("100ms wait not clamped near 16ms (us)", clampUs);

    seen = krkrwgpu3::platform::WakeSequence();
    start = Clock::now();
    waitResult = krkrwgpu3::platform::WaitEvent(ignored, 0, seen);
    const int64_t zeroUs = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("zero timeout WaitEvent result");
    if (zeroUs >= 20000)
        return FailValue("zero timeout WaitEvent blocked (us)", zeroUs);

    // Spurious wake with a stale sequence returns immediately; a fresh
    // sequence still sleeps one bounded slice (WaitEvent clamps to 16 ms).
    seen = krkrwgpu3::platform::WakeSequence();
    krkrwgpu3::platform::Wake();
    start = Clock::now();
    waitResult = krkrwgpu3::platform::WaitEvent(ignored, 200, seen);
    const int64_t staleUs = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("stale sequence WaitEvent result");
    if (staleUs >= 60000)
        return FailValue("stale sequence WaitEvent slept (us)", staleUs);
    seen = krkrwgpu3::platform::WakeSequence();
    start = Clock::now();
    waitResult = krkrwgpu3::platform::WaitEvent(ignored, 30, seen);
    const int64_t fresh30Us = ElapsedUs(start);
    if (waitResult != 0)
        return Fail("fresh 30ms WaitEvent result");
    if (fresh30Us < 14000 || fresh30Us >= 80000)
        return FailValue("fresh sequence WaitEvent did not sleep bounded slice (us)",
                         fresh30Us);

    // Wake latency while a worker fires 1..3 ms after the owner arms the wait.
    std::vector<int64_t> latencies;
    latencies.reserve(kWakeRounds);
    int64_t minUs = -1;
    int64_t maxUs = 0;
    int64_t totalUs = 0;
    int sleptRounds = 0;
    for (int round = 0; round < kWakeRounds; ++round)
    {
        const uint64_t roundSeen = krkrwgpu3::platform::WakeSequence();
        std::atomic<bool> armed{false};
        std::thread waker([&, round] {
            while (!armed.load(std::memory_order_acquire))
                std::this_thread::yield();
            std::this_thread::sleep_for(std::chrono::milliseconds(1 + (round % 3)));
            krkrwgpu3::platform::Wake();
        });
        armed.store(true, std::memory_order_release);
        const auto begin = Clock::now();
        const int result = krkrwgpu3::platform::WaitEvent(ignored, kWaitPlanMs, roundSeen);
        const int64_t elapsedUs = ElapsedUs(begin);
        waker.join();
        if (result != 0)
            return Fail("wake latency WaitEvent result");
        if (elapsedUs >= 100000)
            return FailValue("wake latency exceeded 100ms (us)", elapsedUs);
        latencies.push_back(elapsedUs);
        totalUs += elapsedUs;
        if (minUs < 0 || elapsedUs < minUs)
            minUs = elapsedUs;
        if (elapsedUs > maxUs)
            maxUs = elapsedUs;
        if (elapsedUs >= 500)
            ++sleptRounds;
    }
    const double avgUs = static_cast<double>(totalUs) / static_cast<double>(latencies.size());

    const uint64_t beforeShutdown = krkrwgpu3::platform::WakeSequence();
    krkrwgpu3::platform::ShutdownPump();
    if (krkrwgpu3::platform::WakeSequence() == beforeShutdown)
        return Fail("ShutdownPump did not advance WakeSequence");

    std::printf("pump_contract: touch=%lldus resume=%lldus timer=%lldus stop=%lldus "
                "clamp100=%lldus zero=%lldus stale=%lldus bounded25=%lldus fresh30=%lldus\n",
                static_cast<long long>(touchUs), static_cast<long long>(resumeUs),
                static_cast<long long>(timerUs), static_cast<long long>(stopUs),
                static_cast<long long>(clampUs), static_cast<long long>(zeroUs),
                static_cast<long long>(staleUs), static_cast<long long>(bounded25Us),
                static_cast<long long>(fresh30Us));
    std::printf("pump_contract: wake latency rounds=%d slept=%d min=%lldus avg=%.1fus "
                "max=%lldus\n",
                kWakeRounds, sleptRounds, static_cast<long long>(minUs), avgUs,
                static_cast<long long>(maxUs));
    std::printf("pump_contract: PASS scenarios=4 bounded=16ms spurious_wakes=1 "
                "handles=%u\n",
                g_session.handleCalls.load());
    return 0;
}
