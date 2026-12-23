#include "RustBridge.h"
#include "common/EngineEvent.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

constexpr uint32_t kWorkers = 3;
constexpr uint32_t kCycles = 115;
constexpr uint32_t kPaceEvery = 25;
constexpr int kPaceMs = 2;
constexpr int kFrameMs = 16;
constexpr uint32_t kExpectedPerWorker = 1500;

constexpr uint32_t kEvPointerDown =
    static_cast<uint32_t>(krkrwgpu3::EventType::PointerDown);
constexpr uint32_t kEvPointerMove =
    static_cast<uint32_t>(krkrwgpu3::EventType::PointerMove);
constexpr uint32_t kEvPointerUp =
    static_cast<uint32_t>(krkrwgpu3::EventType::PointerUp);
constexpr uint32_t kEvPointerCancel =
    static_cast<uint32_t>(krkrwgpu3::EventType::PointerCancel);
constexpr uint32_t kEvKeyDown =
    static_cast<uint32_t>(krkrwgpu3::EventType::KeyDown);
constexpr uint32_t kEvKeyUp =
    static_cast<uint32_t>(krkrwgpu3::EventType::KeyUp);
constexpr uint32_t kEvTextInput =
    static_cast<uint32_t>(krkrwgpu3::EventType::TextInput);
constexpr uint32_t kEvClose =
    static_cast<uint32_t>(krkrwgpu3::EventType::Close);
constexpr uint32_t kPhaseNone =
    static_cast<uint32_t>(krkrwgpu3::InputPhase::None);
constexpr uint32_t kPhaseDown =
    static_cast<uint32_t>(krkrwgpu3::InputPhase::Down);
constexpr uint32_t kPhaseMove =
    static_cast<uint32_t>(krkrwgpu3::InputPhase::Move);
constexpr uint32_t kPhaseUp =
    static_cast<uint32_t>(krkrwgpu3::InputPhase::Up);
constexpr uint32_t kPhaseCancel =
    static_cast<uint32_t>(krkrwgpu3::InputPhase::Cancel);
constexpr uint32_t kSpaceNormalized =
    static_cast<uint32_t>(krkrwgpu3::CoordinateSpace::Normalized);

struct Step
{
    uint32_t type = 0;
    uint32_t phase = 0;
    uint32_t pointerId = 0;
    int32_t keycode = 0;
    int32_t scancode = 0;
    std::string text;
};

struct SessionState
{
    std::atomic<uint32_t> startCalls{0};
    std::atomic<uint32_t> tickCalls{0};
    std::atomic<uint32_t> destroyCalls{0};
    std::atomic<uint64_t> posted{0};
    std::atomic<uint64_t> handled{0};
    std::atomic<uint64_t> peakApprox{0};
    std::atomic<uint32_t> finishedWorkers{0};
    std::atomic<uint32_t> workerFailed{0};
    std::atomic<uint32_t> postFailureCode{0};
    uint64_t maxLatencyNs = 0;
    uint64_t lastLatencyNs = 0;
    uint32_t nextSeq[kWorkers] = {};
    uint32_t handledPerWorker[kWorkers] = {};
    uint32_t gestureActive[kWorkers] = {};
    uint32_t activePointer[kWorkers] = {};
    int32_t keyPending[kWorkers] = {};
    uint32_t downCount = 0;
    uint32_t moveCount = 0;
    uint32_t upCount = 0;
    uint32_t cancelCount = 0;
    uint32_t keyDownCount = 0;
    uint32_t keyUpCount = 0;
    uint32_t textCount = 0;
    uint32_t closeCount = 0;
    uint32_t handleErrors = 0;
    char handleError[256] = {};
    std::thread::id ownerThread;
    std::thread::id destroyThread;
    bool destroyThreadRecorded = false;
};

SessionState g;
std::vector<Step> g_script[kWorkers];

uint64_t ClockNowNs() noexcept
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now().time_since_epoch())
            .count());
}

void SamplePeak() noexcept
{
    const uint64_t posted = g.posted.load(std::memory_order_relaxed);
    const uint64_t handled = g.handled.load(std::memory_order_relaxed);
    if (posted <= handled)
        return;
    const uint64_t pending = posted - handled;
    uint64_t peak = g.peakApprox.load(std::memory_order_relaxed);
    while (pending > peak &&
           !g.peakApprox.compare_exchange_weak(peak, pending,
                                               std::memory_order_relaxed))
    {
    }
}

void RecordHandleError(const char* reason) noexcept
{
    ++g.handleErrors;
    if (g.handleErrors == 1)
        std::snprintf(g.handleError, sizeof(g.handleError), "%s", reason);
}

bool MatchesStep(const KrEngineEvent& raw, const Step& step, uint32_t worker,
                 uint32_t seq) noexcept
{
    if (raw.size != static_cast<uint32_t>(sizeof(KrEngineEvent)))
        return false;
    if (raw.type != step.type || raw.device_id != worker)
        return false;
    if (raw.pointer_id != step.pointerId || raw.phase != step.phase)
        return false;
    if (raw.space != kSpaceNormalized)
        return false;
    if (raw.x != static_cast<float>(seq) || raw.y != static_cast<float>(worker))
        return false;
    if (raw.keycode != step.keycode || raw.scancode != step.scancode)
        return false;
    if (raw.reserved != 0)
        return false;
    if (raw.text_len != static_cast<uint32_t>(step.text.size()))
        return false;
    if (step.text.empty())
        return true;
    if (!raw.text)
        return false;
    return std::memcmp(raw.text, step.text.data(), step.text.size()) == 0;
}

void VerifyTransitions(uint32_t worker, const KrEngineEvent& raw) noexcept
{
    switch (raw.type)
    {
    case kEvPointerDown:
        if (g.gestureActive[worker] != 0)
            RecordHandleError("pointer down while gesture active");
        g.gestureActive[worker] = 1;
        g.activePointer[worker] = raw.pointer_id;
        ++g.downCount;
        break;
    case kEvPointerMove:
        if (g.gestureActive[worker] == 0 ||
            g.activePointer[worker] != raw.pointer_id)
            RecordHandleError("pointer move without matching down");
        ++g.moveCount;
        break;
    case kEvPointerUp:
        if (g.gestureActive[worker] == 0 ||
            g.activePointer[worker] != raw.pointer_id)
            RecordHandleError("pointer up without matching down");
        g.gestureActive[worker] = 0;
        ++g.upCount;
        break;
    case kEvPointerCancel:
        if (g.gestureActive[worker] == 0 ||
            g.activePointer[worker] != raw.pointer_id)
            RecordHandleError("pointer cancel without matching down");
        g.gestureActive[worker] = 0;
        ++g.cancelCount;
        break;
    case kEvKeyDown:
        if (g.keyPending[worker] != 0)
            RecordHandleError("key down while key active");
        g.keyPending[worker] = raw.keycode;
        ++g.keyDownCount;
        break;
    case kEvKeyUp:
        if (g.keyPending[worker] == 0 ||
            g.keyPending[worker] != raw.keycode)
            RecordHandleError("key up without matching down");
        g.keyPending[worker] = 0;
        ++g.keyUpCount;
        break;
    case kEvTextInput:
        ++g.textCount;
        break;
    case kEvClose:
        ++g.closeCount;
        break;
    default:
        RecordHandleError("unexpected event type");
        break;
    }
}

int32_t StartCallback(void*, int, char* const*) noexcept
{
    g.startCalls.fetch_add(1, std::memory_order_relaxed);
    return KR_SESSION_CONTINUE;
}

int32_t HandleCallback(void*, const KrEngineEvent* raw) noexcept
{
    if (!raw)
    {
        RecordHandleError("null event");
        g.handled.fetch_add(1, std::memory_order_relaxed);
        return KR_SESSION_CONTINUE;
    }
    const uint64_t nowNs = ClockNowNs();
    if (raw->timestamp_ns != 0 && nowNs > raw->timestamp_ns)
    {
        const uint64_t delayNs = nowNs - raw->timestamp_ns;
        g.lastLatencyNs = delayNs;
        if (delayNs > g.maxLatencyNs)
            g.maxLatencyNs = delayNs;
    }
    const uint32_t worker = raw->device_id;
    if (worker >= kWorkers)
    {
        RecordHandleError("unknown device id");
    }
    else if (!(raw->x >= 0.0f) || raw->x > 1000000.0f)
    {
        RecordHandleError("invalid sequence field");
    }
    else
    {
        const uint32_t seq = static_cast<uint32_t>(raw->x);
        if (raw->x != static_cast<float>(seq))
        {
            RecordHandleError("non-integer sequence field");
        }
        else if (seq != g.nextSeq[worker])
        {
            RecordHandleError("per-worker order violation");
        }
        else if (seq >= static_cast<uint32_t>(g_script[worker].size()))
        {
            RecordHandleError("sequence out of range");
        }
        else
        {
            const Step& step = g_script[worker][seq];
            if (!MatchesStep(*raw, step, worker, seq))
            {
                RecordHandleError("event field mismatch");
            }
            else
            {
                VerifyTransitions(worker, *raw);
            }
            ++g.handledPerWorker[worker];
            g.nextSeq[worker] = seq + 1;
        }
    }
    g.handled.fetch_add(1, std::memory_order_relaxed);
    SamplePeak();
    return KR_SESSION_CONTINUE;
}

int32_t TickCallback(void*) noexcept
{
    g.tickCalls.fetch_add(1, std::memory_order_relaxed);
    return KR_SESSION_CONTINUE;
}

void DestroyCallback(void*) noexcept
{
    g.destroyCalls.fetch_add(1, std::memory_order_relaxed);
    g.destroyThread = std::this_thread::get_id();
    g.destroyThreadRecorded = true;
}

void AddStep(std::vector<Step>& script, uint32_t type, uint32_t phase,
             uint32_t pointerId, int32_t keycode, int32_t scancode,
             const std::string& text)
{
    Step step{};
    step.type = type;
    step.phase = phase;
    step.pointerId = pointerId;
    step.keycode = keycode;
    step.scancode = scancode;
    step.text = text;
    script.push_back(step);
}

std::vector<Step> BuildScript(uint32_t worker)
{
    const std::string prefix("\xe6\xb5\x8b\xe8\xaf\x95\xe6\x97\xa5\xe6\x9c\xac", 12);
    std::vector<Step> script;
    script.reserve(kExpectedPerWorker);
    for (uint32_t cycle = 0; cycle < kCycles; ++cycle)
    {
        const uint32_t pointerId = 1 + (cycle % 4);
        const bool cancel = (cycle % 2) != 0;
        AddStep(script, kEvPointerDown, kPhaseDown, pointerId, 0, 0, "");
        for (uint32_t move = 0; move < 8; ++move)
            AddStep(script, kEvPointerMove, kPhaseMove, pointerId, 0, 0, "");
        AddStep(script, cancel ? kEvPointerCancel : kEvPointerUp,
                cancel ? kPhaseCancel : kPhaseUp, pointerId, 0, 0, "");
        const int32_t keycode = 4 + static_cast<int32_t>(cycle % 26);
        const int32_t scancode = 30 + static_cast<int32_t>(cycle % 26);
        AddStep(script, kEvKeyDown, kPhaseNone, 0, keycode, scancode, "");
        AddStep(script, kEvKeyUp, kPhaseNone, 0, keycode, scancode, "");
        std::string text = prefix + ":w" + std::to_string(worker) + ":c" +
                           std::to_string(cycle);
        AddStep(script, kEvTextInput, kPhaseNone, 0, 0, 0, text);
        if (cycle % 30 == 29)
            AddStep(script, kEvClose, kPhaseNone, 0, 0, 0, "");
    }
    AddStep(script, kEvKeyDown, kPhaseNone, 0, 40, 40, "");
    AddStep(script, kEvKeyUp, kPhaseNone, 0, 40, 40, "");
    return script;
}

void WorkerMain(uint64_t id, uint32_t worker)
{
    const std::vector<Step>& script = g_script[worker];
    for (size_t i = 0; i < script.size(); ++i)
    {
        if (g.workerFailed.load(std::memory_order_relaxed) != 0)
            break;
        const Step& step = script[i];
        KrEngineEvent raw{};
        raw.size = static_cast<uint32_t>(sizeof(KrEngineEvent));
        raw.type = step.type;
        raw.timestamp_ns = ClockNowNs();
        raw.device_id = worker;
        raw.pointer_id = step.pointerId;
        raw.phase = step.phase;
        raw.space = kSpaceNormalized;
        raw.x = static_cast<float>(i);
        raw.y = static_cast<float>(worker);
        raw.keycode = step.keycode;
        raw.scancode = step.scancode;
        raw.text = step.text.empty() ? nullptr : step.text.data();
        raw.text_len = static_cast<uint32_t>(step.text.size());
        raw.reserved = 0;
        const int32_t result = kr_session_post(id, &raw);
        if (result != KR_SESSION_OK)
        {
            uint32_t expected = 0;
            g.postFailureCode.compare_exchange_strong(
                expected, static_cast<uint32_t>(result));
            g.workerFailed.store(1, std::memory_order_relaxed);
            break;
        }
        g.posted.fetch_add(1, std::memory_order_relaxed);
        if ((i + 1) % kPaceEvery == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(kPaceMs));
    }
    g.finishedWorkers.fetch_add(1, std::memory_order_relaxed);
}

KrEngineEvent MakeResidualEvent(uint32_t type, uint32_t index)
{
    KrEngineEvent raw{};
    raw.size = static_cast<uint32_t>(sizeof(KrEngineEvent));
    raw.type = type;
    raw.timestamp_ns = ClockNowNs();
    raw.device_id = 0;
    raw.pointer_id = 1;
    raw.phase = type == kEvPointerMove ? kPhaseMove : kPhaseNone;
    raw.space = kSpaceNormalized;
    raw.x = static_cast<float>(index);
    raw.y = 0.0f;
    raw.reserved = 0;
    return raw;
}

int Fail(const char* reason)
{
    std::fprintf(stderr, "queue_contract: FAIL %s\n", reason);
    return 1;
}

int FailValue(const char* reason, long long value)
{
    std::fprintf(stderr, "queue_contract: FAIL %s (%lld)\n", reason, value);
    return 1;
}
} // namespace

int main()
{
    g.ownerThread = std::this_thread::get_id();
    if (kr_session_abi_version() != KR_SESSION_ABI_VERSION)
        return Fail("unexpected session ABI version");
    for (uint32_t worker = 0; worker < kWorkers; ++worker)
        g_script[worker] = BuildScript(worker);

    uint64_t expectedTotal = 0;
    uint32_t expectedMoves = 0;
    uint32_t expectedDowns = 0;
    uint32_t expectedUps = 0;
    uint32_t expectedCancels = 0;
    uint32_t expectedKeyDowns = 0;
    uint32_t expectedKeyUps = 0;
    uint32_t expectedTexts = 0;
    uint32_t expectedCloses = 0;
    for (uint32_t worker = 0; worker < kWorkers; ++worker)
    {
        if (g_script[worker].size() !=
            static_cast<size_t>(kExpectedPerWorker))
            return FailValue("unexpected script length",
                             static_cast<long long>(g_script[worker].size()));
        expectedTotal += g_script[worker].size();
        for (const Step& step : g_script[worker])
        {
            switch (step.type)
            {
            case kEvPointerDown:
                ++expectedDowns;
                break;
            case kEvPointerMove:
                ++expectedMoves;
                break;
            case kEvPointerUp:
                ++expectedUps;
                break;
            case kEvPointerCancel:
                ++expectedCancels;
                break;
            case kEvKeyDown:
                ++expectedKeyDowns;
                break;
            case kEvKeyUp:
                ++expectedKeyUps;
                break;
            case kEvTextInput:
                ++expectedTexts;
                break;
            case kEvClose:
                ++expectedCloses;
                break;
            default:
                return Fail("unexpected script event type");
            }
        }
    }

    KrSessionCallbacks callbacks{};
    callbacks.size = static_cast<uint32_t>(sizeof(KrSessionCallbacks));
    callbacks.version = KR_SESSION_ABI_VERSION;
    callbacks.context = &g;
    callbacks.start_engine = StartCallback;
    callbacks.handle_event = HandleCallback;
    callbacks.tick = TickCallback;
    callbacks.destroy = DestroyCallback;
    const uint64_t id = kr_session_create(KR_SESSION_ABI_VERSION, &callbacks);
    if (!id)
        return Fail("kr_session_create failed");
    if (kr_session_is_owner(id) != 1)
        return Fail("kr_session_is_owner rejected the owner thread");
    if (kr_session_start(id, 0, nullptr) != KR_SESSION_CONTINUE)
        return Fail("kr_session_start did not continue");
    if (g.startCalls.load(std::memory_order_relaxed) != 1)
        return Fail("start callback count");

    std::vector<std::thread> workers;
    workers.reserve(kWorkers);
    for (uint32_t worker = 0; worker < kWorkers; ++worker)
        workers.emplace_back([id, worker] { WorkerMain(id, worker); });

    uint64_t ownerTicks = 0;
    const char* tickFailure = nullptr;
    auto nextFrame = Clock::now();
    while (g.finishedWorkers.load(std::memory_order_relaxed) < kWorkers)
    {
        SamplePeak();
        nextFrame += std::chrono::milliseconds(kFrameMs);
        std::this_thread::sleep_until(nextFrame);
        SamplePeak();
        if (kr_session_tick(id) != KR_SESSION_CONTINUE)
        {
            tickFailure = "frame tick did not continue";
            break;
        }
        ++ownerTicks;
    }
    for (std::thread& worker : workers)
        worker.join();
    if (tickFailure)
        return Fail(tickFailure);
    if (g.workerFailed.load(std::memory_order_relaxed) != 0)
        return FailValue("worker post failed",
                         static_cast<long long>(static_cast<int32_t>(
                             g.postFailureCode.load(std::memory_order_relaxed))));
    SamplePeak();
    while (g.handled.load(std::memory_order_relaxed) <
           g.posted.load(std::memory_order_relaxed))
    {
        if (kr_session_tick(id) != KR_SESSION_CONTINUE)
            return Fail("drain tick did not continue");
        ++ownerTicks;
        if (ownerTicks > 100000)
            return Fail("drain tick did not converge");
    }
    if (kr_session_pending_quit(id) != 0)
        return Fail("pending_quit not cleared after drain");
    if (kr_session_stopping(id) != 0)
        return Fail("session entered stopping before quit");
    if (kr_session_tick(id) != KR_SESSION_CONTINUE)
        return Fail("post-drain tick did not continue");
    ++ownerTicks;

    if (g.handleErrors != 0)
    {
        std::fprintf(stderr, "queue_contract: FAIL handle verification: %s\n",
                     g.handleError[0] ? g.handleError : "unknown");
        return 1;
    }
    if (g.tickCalls.load(std::memory_order_relaxed) != ownerTicks)
        return Fail("tick callback count mismatch");
    if (g.destroyCalls.load(std::memory_order_relaxed) != 0)
        return Fail("destroy ran before quit");
    const uint64_t posted = g.posted.load(std::memory_order_relaxed);
    const uint64_t handled = g.handled.load(std::memory_order_relaxed);
    if (posted != expectedTotal)
        return FailValue("posted count mismatch",
                         static_cast<long long>(posted));
    if (handled != posted)
        return FailValue("handled count mismatch",
                         static_cast<long long>(handled));
    for (uint32_t worker = 0; worker < kWorkers; ++worker)
    {
        const uint32_t scriptSize =
            static_cast<uint32_t>(g_script[worker].size());
        if (g.nextSeq[worker] != scriptSize)
            return FailValue("per-worker sequence count", worker);
        if (g.handledPerWorker[worker] != scriptSize)
            return FailValue("per-worker handled count", worker);
        if (g.gestureActive[worker] != 0 || g.keyPending[worker] != 0)
            return Fail("unbalanced input state after drain");
    }
    if (g.moveCount != expectedMoves || g.downCount != expectedDowns ||
        g.upCount != expectedUps || g.cancelCount != expectedCancels ||
        g.keyDownCount != expectedKeyDowns || g.keyUpCount != expectedKeyUps ||
        g.textCount != expectedTexts || g.closeCount != expectedCloses)
        return FailValue("event category count mismatch",
                         static_cast<long long>(g.closeCount));
    const uint64_t oldestNs = g.maxLatencyNs;
    if (oldestNs >= 5000000000ull)
        return FailValue("oldest latency exceeded 5s (ns)",
                         static_cast<long long>(oldestNs));
    const uint64_t ticks = g.tickCalls.load(std::memory_order_relaxed);
    const uint64_t peakApprox = g.peakApprox.load(std::memory_order_relaxed);
    if (peakApprox > posted)
        return FailValue("approximate peak exceeded posted count",
                         static_cast<long long>(peakApprox));

    // Exit contract: a queued batch must be discarded by quit without callbacks.
    const uint64_t handledBeforeQuit = handled;
    const uint64_t ticksBeforeQuit = ticks;
    uint32_t residualCloses = 0;
    for (uint32_t i = 0; i < 64; ++i)
    {
        KrEngineEvent residual = MakeResidualEvent(kEvPointerMove, i);
        if (kr_session_post(id, &residual) != KR_SESSION_OK)
            return Fail("residual post failed");
    }
    for (uint32_t i = 0; i < 3; ++i)
    {
        KrEngineEvent close = MakeResidualEvent(kEvClose, i);
        if (kr_session_post(id, &close) != KR_SESSION_OK)
            return Fail("residual close post failed");
        ++residualCloses;
    }
    if (kr_session_pending_quit(id) != static_cast<int32_t>(residualCloses))
        return Fail("pending_quit did not count residual closes");
    kr_session_quit(id);
    if (g.destroyCalls.load(std::memory_order_relaxed) != 1)
        return Fail("destroy callback count after quit");
    if (!g.destroyThreadRecorded || g.destroyThread != g.ownerThread)
        return Fail("destroy did not run on the owner thread");
    if (g.handled.load(std::memory_order_relaxed) != handledBeforeQuit)
        return Fail("residual events reached handle after quit");
    if (g.tickCalls.load(std::memory_order_relaxed) != ticksBeforeQuit)
        return Fail("tick callback ran after quit");
    KrEngineEvent stale = MakeResidualEvent(kEvPointerMove, 99);
    if (kr_session_post(id, &stale) != KR_SESSION_ERR_STALE)
        return Fail("post after quit did not return stale");
    if (kr_session_tick(id) != KR_SESSION_FAILURE)
        return Fail("tick after quit did not fail");
    if (kr_session_owner_event(id, &stale) != KR_SESSION_FAILURE)
        return Fail("owner_event after quit did not fail");
    if (kr_session_pending_quit(id) != 0)
        return Fail("pending_quit after quit not zero");
    if (kr_session_stopping(id) != 1)
        return Fail("stopping after quit not set");
    kr_session_quit(id);
    kr_session_quit(id);
    if (g.destroyCalls.load(std::memory_order_relaxed) != 1)
        return Fail("repeated quit called destroy again");

    std::printf("queue_contract: posted=%llu handled=%llu ticks=%llu "
                "oldest_ms=%.3f peak_approx=%llu\n",
                static_cast<unsigned long long>(posted),
                static_cast<unsigned long long>(handled),
                static_cast<unsigned long long>(ticks),
                static_cast<double>(oldestNs) / 1000000.0,
                static_cast<unsigned long long>(peakApprox));
    std::printf("queue_contract: PASS\n");
    return 0;
}
