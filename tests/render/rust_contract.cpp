#include "RustBridge.h"

static unsigned calls = 0;

extern "C" uint32_t increment(uint32_t value) noexcept
{
    ++calls;
    return value + 1;
}

extern "C" uint32_t unchanged(uint32_t value) noexcept
{
    return value;
}

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

static volatile int32_t status = 0;
static int32_t step(void*)
{
    ++calls;
    return status;
}

static int32_t nested(void* ctx)
{
    return kr_rust_dispatch(1, KR_TICK, ctx, step, step);
}

static double cost(bool rust)
{
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    for (unsigned i = 0; i < 1000000; ++i)
    {
        if (rust)
            kr_rust_dispatch(1, KR_TICK, &calls, step, step);
        else if (!step(&calls))
            step(&calls);
    }
    return std::chrono::duration<double, std::nano>(Clock::now() - start).count() / 1000000;
}

namespace
{
enum : uint32_t
{
    EV_POINTER_DOWN = 0,
    EV_POINTER_MOVE = 1,
    EV_POINTER_UP = 2,
    EV_POINTER_CANCEL = 3,
    EV_KEY_DOWN = 4,
    EV_KEY_UP = 5,
    EV_TEXT_INPUT = 6,
    EV_CLOSE = 7
};

enum : uint32_t
{
    PHASE_NONE = 0,
    PHASE_DOWN = 1,
    PHASE_MOVE = 2,
    PHASE_UP = 3,
    PHASE_CANCEL = 4
};

enum : uint32_t
{
    SPACE_NORMALIZED = 0
};

struct Recorded
{
    uint32_t type = 0;
    float x = 0;
    std::string text;
};

struct MockSession
{
    uint64_t id = 0;
    int startCalls = 0;
    int handleCalls = 0;
    int tickCalls = 0;
    int destroyCalls = 0;
    std::vector<Recorded> events;
    std::vector<std::string> order;
    int pendingInClose = -1;
    int postResultFromCallback = -99;
    int isOwnerInCallback = -1;
    bool finalCallbackSeen = false;
    int finalPostQueued = -99;
    int finalRequestStop = -99;
    int finalStopping = -1;
    int finalRequestStopAgain = -99;
    int finalPostAfterStop = -99;
    int destroyCallsDuringFinalCallback = -1;
    int pendingAfterQuitInside = -1;
    int handleCallsAtDestroy = -1;
    int postFromDestroy = -99;
    int ownerEventFromDestroy = -99;
    int tickFromDestroy = -99;
    int stoppingFromDestroy = -1;
    int pendingFromDestroy = -1;
};

MockSession g_mock;

KrEngineEvent MakeEvent(uint32_t type, float x = 0.0f, const char* text = nullptr,
                        uint32_t textLen = 0)
{
    KrEngineEvent event{};
    event.size = static_cast<uint32_t>(sizeof(KrEngineEvent));
    event.type = type;
    event.timestamp_ns = 0;
    event.device_id = 0;
    event.pointer_id = 0;
    event.phase = PHASE_NONE;
    event.space = SPACE_NORMALIZED;
    event.x = x;
    event.y = 0;
    event.logical_w = 0;
    event.logical_h = 0;
    event.pixels_w = 0;
    event.pixels_h = 0;
    event.keycode = 0;
    event.scancode = 0;
    event.mod = 0;
    event.text = text;
    event.text_len = textLen;
    event.reserved = 0;
    return event;
}

extern "C" int32_t mock_start(void*, int, char* const*) noexcept
{
    ++g_mock.startCalls;
    return KR_SESSION_CONTINUE;
}

extern "C" int32_t mock_handle(void*, const KrEngineEvent* raw) noexcept
{
    ++g_mock.handleCalls;
    if (!raw || raw->size != sizeof(KrEngineEvent) || (raw->text_len && !raw->text))
        return KR_SESSION_FAILURE;
    Recorded recorded;
    recorded.type = raw->type;
    recorded.x = raw->x;
    if (raw->text && raw->text_len)
        recorded.text.assign(raw->text, raw->text_len);
    g_mock.events.push_back(recorded);
    g_mock.order.push_back("handle:" + std::to_string(raw->type));
    if (raw->type == EV_CLOSE)
        g_mock.pendingInClose = kr_session_pending_quit(g_mock.id);
    if (raw->type == EV_KEY_DOWN && raw->x == 11.0f)
    {
        g_mock.isOwnerInCallback = kr_session_is_owner(g_mock.id);
        KrEngineEvent extra = MakeEvent(EV_KEY_UP, 12.5f);
        g_mock.postResultFromCallback = kr_session_post(g_mock.id, &extra);
    }
    if (raw->type == EV_KEY_DOWN && raw->x == 99.0f)
    {
        g_mock.finalCallbackSeen = true;
        g_mock.isOwnerInCallback = kr_session_is_owner(g_mock.id);
        KrEngineEvent late = MakeEvent(EV_POINTER_MOVE, 5.0f);
        KrEngineEvent late2 = MakeEvent(EV_POINTER_UP, 6.0f);
        g_mock.finalPostQueued = kr_session_post(g_mock.id, &late);
        g_mock.finalRequestStop = kr_session_request_stop(g_mock.id);
        g_mock.finalStopping = kr_session_stopping(g_mock.id);
        g_mock.finalRequestStopAgain = kr_session_request_stop(g_mock.id);
        g_mock.finalPostAfterStop = kr_session_post(g_mock.id, &late2);
        kr_session_quit(g_mock.id);
        g_mock.destroyCallsDuringFinalCallback = g_mock.destroyCalls;
        g_mock.pendingAfterQuitInside = kr_session_pending_quit(g_mock.id);
        return KR_SESSION_FAILURE;
    }
    return KR_SESSION_CONTINUE;
}

extern "C" int32_t mock_tick(void*) noexcept
{
    ++g_mock.tickCalls;
    g_mock.order.push_back("tick");
    return KR_SESSION_CONTINUE;
}

extern "C" void mock_destroy(void*) noexcept
{
    ++g_mock.destroyCalls;
    g_mock.order.push_back("destroy");
    g_mock.handleCallsAtDestroy = g_mock.handleCalls;
    KrEngineEvent raw = MakeEvent(EV_POINTER_MOVE, 7.0f);
    g_mock.postFromDestroy = kr_session_post(g_mock.id, &raw);
    g_mock.ownerEventFromDestroy = kr_session_owner_event(g_mock.id, &raw);
    g_mock.tickFromDestroy = kr_session_tick(g_mock.id);
    g_mock.stoppingFromDestroy = kr_session_stopping(g_mock.id);
    g_mock.pendingFromDestroy = kr_session_pending_quit(g_mock.id);
}

struct WorkerResult
{
    int32_t owner = -1;
    int32_t start = -1;
    int32_t tick = -1;
    int32_t ownerEvent = -1;
    int32_t post = -1;
};
} // namespace

int main()
{
    if (kr_rust_version() != KR_RUST_ABI_VERSION)
        return 1;
    if (kr_rust_probe(0, 0, increment) != -1 || calls != 0)
        return 2;
    if (kr_rust_probe(KR_RUST_ABI_VERSION, 0, nullptr) != -2)
        return 3;
    if (kr_rust_probe(KR_RUST_ABI_VERSION, 0, unchanged) != -3)
        return 4;
    if (kr_rust_probe(KR_RUST_ABI_VERSION, UINT32_MAX, increment) || calls != 1)
        return 5;
    calls = 0;
    if (kr_rust_dispatch(0, KR_START, &calls, nullptr, step) != 2 ||
        kr_rust_dispatch(1, KR_EVENT, &calls, nullptr, step) != 2 ||
        kr_rust_dispatch(1, KR_TICK, nullptr, step, step) != 2 ||
        kr_rust_dispatch(1, KR_DESTROY, &calls, nullptr, nullptr) != 2 || calls)
        return 6;
    if (kr_rust_dispatch(1, KR_START, &calls, nullptr, nested) || calls != 2)
        return 7;
    status = 1;
    if (kr_rust_dispatch(1, KR_EVENT, &calls, step, step) != 1 || calls != 3)
        return 8;
    status = -1;
    if (kr_rust_dispatch(1, KR_TICK, &calls, step, step) != 2 || calls != 4)
        return 9;
    status = 0;
    for (int i = 0; i < 7; ++i)
    {
        double direct = cost(false);
        double dispatch = cost(true);
        std::printf("direct %.2f ns, dispatch %.2f ns\n", direct, dispatch);
    }

    // S2 session ABI contract.
    if (kr_session_abi_version() != KR_SESSION_ABI_VERSION || KR_SESSION_ABI_VERSION != 2u)
        return 10;
    if (KR_SESSION_CONTINUE != 0 || KR_SESSION_SUCCESS != 1 || KR_SESSION_FAILURE != 2 ||
        KR_SESSION_OK != 0 || KR_SESSION_ERR_VERSION != -1 ||
        KR_SESSION_ERR_INVALID != -2 || KR_SESSION_ERR_STALE != -3 ||
        KR_SESSION_ERR_STOPPING != -4 || KR_SESSION_ERR_OWNER != -5)
        return 11;
    if (sizeof(KrEngineEvent) != (sizeof(void*) == 8 ? 88u : 80u) ||
        offsetof(KrEngineEvent, timestamp_ns) != 8u ||
        offsetof(KrEngineEvent, text) != (sizeof(void*) == 8 ? 72u : 68u) ||
        offsetof(KrEngineEvent, text_len) != (sizeof(void*) == 8 ? 80u : 72u) ||
        sizeof(KrSessionCallbacks) != (sizeof(void*) == 8 ? 48u : 28u) ||
        offsetof(KrSessionCallbacks, context) != 8u ||
        offsetof(KrSessionCallbacks, handle_event) != (sizeof(void*) == 8 ? 24u : 16u) ||
        offsetof(KrSessionCallbacks, destroy) != (sizeof(void*) == 8 ? 40u : 24u))
        return 12;

    KrSessionCallbacks callbacks{};
    callbacks.size = static_cast<uint32_t>(sizeof(KrSessionCallbacks));
    callbacks.version = KR_SESSION_ABI_VERSION;
    callbacks.context = &g_mock;
    callbacks.start_engine = mock_start;
    callbacks.handle_event = mock_handle;
    callbacks.tick = mock_tick;
    callbacks.destroy = mock_destroy;

    if (kr_session_create(KR_SESSION_ABI_VERSION, nullptr) != 0)
        return 13;
    if (kr_session_create(0, &callbacks) != 0)
        return 13;
    KrSessionCallbacks bad = callbacks;
    bad.size = static_cast<uint32_t>(sizeof(KrSessionCallbacks) - 1);
    if (kr_session_create(KR_SESSION_ABI_VERSION, &bad) != 0)
        return 13;
    bad = callbacks;
    bad.version = 0;
    if (kr_session_create(KR_SESSION_ABI_VERSION, &bad) != 0)
        return 13;
    bad = callbacks;
    bad.context = nullptr;
    if (kr_session_create(KR_SESSION_ABI_VERSION, &bad) != 0)
        return 13;
    bad = callbacks;
    bad.destroy = nullptr;
    if (kr_session_create(KR_SESSION_ABI_VERSION, &bad) != 0)
        return 13;

    const uint64_t id = kr_session_create(KR_SESSION_ABI_VERSION, &callbacks);
    if (!id)
        return 14;
    g_mock.id = id;
    if (kr_session_create(KR_SESSION_ABI_VERSION, &callbacks) != 0)
        return 14;
    if (kr_session_is_owner(id) != 1)
        return 15;
    if (kr_session_stopping(id) != 0 || kr_session_pending_quit(id) != 0)
        return 15;
    if (kr_session_start(id, 0, nullptr) != KR_SESSION_CONTINUE || g_mock.startCalls != 1)
        return 15;

    // Non-owner calls reject mutating entry points; post copies text before returning.
    WorkerResult worker_result;
    std::thread worker([&] {
        worker_result.owner = kr_session_is_owner(id);
        worker_result.start = kr_session_start(id, 0, nullptr);
        worker_result.tick = kr_session_tick(id);
        KrEngineEvent lifecycle = MakeEvent(EV_KEY_DOWN, 0.0f);
        worker_result.ownerEvent = kr_session_owner_event(id, &lifecycle);
        char textBuf[7] = {'w', 'o', 'r', 'k', 'e', 'r', '\xff'};
        KrEngineEvent text = MakeEvent(EV_TEXT_INPUT, 0.0f, textBuf, sizeof(textBuf));
        worker_result.post = kr_session_post(id, &text);
        for (char& c : textBuf)
            c = 'Z';
    });
    worker.join();
    if (worker_result.owner != 0 || worker_result.start != KR_SESSION_FAILURE ||
        worker_result.tick != KR_SESSION_FAILURE ||
        worker_result.ownerEvent != KR_SESSION_FAILURE || worker_result.post != KR_SESSION_OK)
        return 16;
    if (g_mock.startCalls != 1)
        return 16;

    if (kr_session_tick(id) != KR_SESSION_CONTINUE)
        return 17;
    if (g_mock.handleCalls != 1 || g_mock.tickCalls != 1 || g_mock.events.size() != 1)
        return 17;
    if (g_mock.events[0].type != EV_TEXT_INPUT ||
        g_mock.events[0].text != std::string("worker\xff", 7) ||
        g_mock.order.size() != 2 || g_mock.order[0] != "handle:6" ||
        g_mock.order[1] != "tick")
        return 17;

    // Queue order: queued events drain in FIFO order before the direct event.
    g_mock.events.clear();
    g_mock.order.clear();
    KrEngineEvent down = MakeEvent(EV_POINTER_DOWN, 1.0f);
    down.phase = PHASE_DOWN;
    down.device_id = 3;
    down.pointer_id = 7;
    if (kr_session_post(id, &down) != KR_SESSION_OK)
        return 18;
    std::string queued_text = "queued-text";
    KrEngineEvent text = MakeEvent(EV_TEXT_INPUT, 0.0f, queued_text.data(),
                                   static_cast<uint32_t>(queued_text.size()));
    if (kr_session_post(id, &text) != KR_SESSION_OK)
        return 18;
    queued_text.assign("mutated");
    KrEngineEvent direct = MakeEvent(EV_POINTER_MOVE, 3.0f);
    direct.phase = PHASE_MOVE;
    if (kr_session_owner_event(id, &direct) != KR_SESSION_CONTINUE)
        return 18;
    if (g_mock.events.size() != 3 || g_mock.events[0].type != EV_POINTER_DOWN ||
        g_mock.events[0].x != 1.0f || g_mock.events[1].type != EV_TEXT_INPUT ||
        g_mock.events[1].text != "queued-text" ||
        g_mock.events[2].type != EV_POINTER_MOVE || g_mock.events[2].x != 3.0f)
        return 19;
    if (g_mock.order.size() != 3 || g_mock.order[0] != "handle:0" ||
        g_mock.order[1] != "handle:6" || g_mock.order[2] != "handle:1")
        return 19;

    // Close counts queued quits and drain decrements before the callback.
    g_mock.events.clear();
    g_mock.order.clear();
    g_mock.pendingInClose = -1;
    KrEngineEvent close = MakeEvent(EV_CLOSE, 0.0f);
    if (kr_session_post(id, &close) != KR_SESSION_OK)
        return 20;
    if (kr_session_pending_quit(id) != 1)
        return 20;
    if (kr_session_tick(id) != KR_SESSION_CONTINUE)
        return 20;
    if (g_mock.pendingInClose != 0 || kr_session_pending_quit(id) != 0)
        return 20;
    if (g_mock.events.size() != 1 || g_mock.events[0].type != EV_CLOSE ||
        g_mock.order.size() != 2 || g_mock.order[0] != "handle:7" ||
        g_mock.order[1] != "tick")
        return 20;

    // Re-entrant post from handle_event queues the next event for the next drain.
    g_mock.events.clear();
    g_mock.order.clear();
    g_mock.postResultFromCallback = -99;
    g_mock.isOwnerInCallback = -1;
    KrEngineEvent trigger = MakeEvent(EV_KEY_DOWN, 11.0f);
    if (kr_session_owner_event(id, &trigger) != KR_SESSION_CONTINUE)
        return 21;
    if (g_mock.postResultFromCallback != KR_SESSION_OK || g_mock.isOwnerInCallback != 1 ||
        g_mock.events.size() != 1)
        return 21;
    if (kr_session_tick(id) != KR_SESSION_CONTINUE)
        return 22;
    if (g_mock.events.size() != 2 || g_mock.events[0].type != EV_KEY_DOWN ||
        g_mock.events[0].x != 11.0f || g_mock.events[1].type != EV_KEY_UP ||
        g_mock.events[1].x != 12.5f)
        return 22;

    // Re-entrant stop/quit/failure: nested quit defers destroy until the outer
    // callback returns; destroy callback re-entry observes stale semantics.
    g_mock.events.clear();
    g_mock.order.clear();
    KrEngineEvent finalEvent = MakeEvent(EV_KEY_DOWN, 99.0f);
    const int32_t finalResult = kr_session_owner_event(id, &finalEvent);
    if (finalResult != KR_SESSION_FAILURE || !g_mock.finalCallbackSeen ||
        g_mock.isOwnerInCallback != 1)
        return 23;
    if (g_mock.finalPostQueued != KR_SESSION_OK ||
        g_mock.finalRequestStop != KR_SESSION_OK || g_mock.finalStopping != 1 ||
        g_mock.finalRequestStopAgain != KR_SESSION_OK ||
        g_mock.finalPostAfterStop != KR_SESSION_ERR_STOPPING)
        return 23;
    if (g_mock.destroyCallsDuringFinalCallback != 0 || g_mock.pendingAfterQuitInside != 0)
        return 24;
    if (g_mock.destroyCalls != 1 || g_mock.handleCallsAtDestroy != g_mock.handleCalls)
        return 24;
    if (g_mock.postFromDestroy != KR_SESSION_ERR_STALE ||
        g_mock.ownerEventFromDestroy != KR_SESSION_FAILURE ||
        g_mock.tickFromDestroy != KR_SESSION_FAILURE ||
        g_mock.stoppingFromDestroy != 1 || g_mock.pendingFromDestroy != 0)
        return 25;
    if (g_mock.events.size() != 1 || g_mock.events[0].x != 99.0f ||
        g_mock.order.size() != 2 || g_mock.order[0] != "handle:4" ||
        g_mock.order[1] != "destroy")
        return 25;

    // Destroyed session reports stale; repeated quit and create stay rejected.
    kr_session_quit(id);
    kr_session_quit(id);
    if (g_mock.destroyCalls != 1)
        return 26;
    KrEngineEvent valid = MakeEvent(EV_POINTER_MOVE, 1.0f);
    if (kr_session_post(id, &valid) != KR_SESSION_ERR_STALE)
        return 27;
    if (kr_session_post(id, nullptr) != KR_SESSION_ERR_INVALID)
        return 27;
    if (kr_session_owner_event(id, &valid) != KR_SESSION_FAILURE ||
        kr_session_tick(id) != KR_SESSION_FAILURE)
        return 27;
    if (kr_session_stopping(id) != 1 || kr_session_pending_quit(id) != 0)
        return 28;
    if (kr_session_request_stop(id) != KR_SESSION_ERR_STALE ||
        kr_session_is_owner(id) != 0 ||
        kr_session_start(id, 0, nullptr) != KR_SESSION_FAILURE)
        return 28;
    if (kr_session_create(KR_SESSION_ABI_VERSION, &callbacks) != 0)
        return 29;
    return 0;
}
