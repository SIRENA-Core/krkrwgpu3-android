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

#include <sys/wait.h>
#include <unistd.h>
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
    int schedWaitAtStop = -99;
    std::thread::id createThread;
    std::thread::id destroyThread;
    bool destroyThreadRecorded = false;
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
        g_mock.schedWaitAtStop = kr_sched_next_wait_ms(g_mock.id);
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
    g_mock.destroyThread = std::this_thread::get_id();
    g_mock.destroyThreadRecorded = true;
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

struct ChildCtx
{
    int startCalls = 0;
    int tickCalls = 0;
    int destroyCalls = 0;
    std::thread::id createThread;
    std::thread::id destroyThread;
    bool destroyThreadRecorded = false;
};

ChildCtx g_child;

extern "C" int32_t child_start(void*, int, char* const*) noexcept
{
    ++g_child.startCalls;
    return KR_SESSION_CONTINUE;
}

extern "C" int32_t child_handle(void*, const KrEngineEvent*) noexcept
{
    return KR_SESSION_CONTINUE;
}

extern "C" int32_t child_tick(void*) noexcept
{
    ++g_child.tickCalls;
    return KR_SESSION_CONTINUE;
}

extern "C" void child_destroy(void*) noexcept
{
    ++g_child.destroyCalls;
    g_child.destroyThread = std::this_thread::get_id();
    g_child.destroyThreadRecorded = true;
}

int RunWorkerQuitContract(bool finishWithOwnerQuit)
{
    g_child = ChildCtx{};
    g_child.createThread = std::this_thread::get_id();
    const std::thread::id ownerThread = g_child.createThread;

    KrSessionCallbacks callbacks{};
    callbacks.size = static_cast<uint32_t>(sizeof(KrSessionCallbacks));
    callbacks.version = KR_SESSION_ABI_VERSION;
    callbacks.context = &g_child;
    callbacks.start_engine = child_start;
    callbacks.handle_event = child_handle;
    callbacks.tick = child_tick;
    callbacks.destroy = child_destroy;
    const uint64_t id = kr_session_create(KR_SESSION_ABI_VERSION, &callbacks);
    if (!id)
        return 51;
    if (kr_session_is_owner(id) != 1 || kr_session_start(id, 0, nullptr) != KR_SESSION_CONTINUE)
        return 52;
    KrEngineEvent close = MakeEvent(EV_CLOSE, 0.0f);
    if (kr_session_post(id, &close) != KR_SESSION_OK || kr_session_pending_quit(id) != 1)
        return 53;

    int32_t workerPost = -99;
    int32_t workerRequestStop = -99;
    int32_t workerOwnerEvent = -99;
    int32_t workerStart = -99;
    int32_t workerTick = -99;
    int32_t workerIsOwner = -1;
    std::thread::id workerId;
    std::thread worker([&] {
        workerId = std::this_thread::get_id();
        kr_session_quit(id);
        kr_session_quit(id);
        KrEngineEvent probe = MakeEvent(EV_POINTER_MOVE, 1.0f);
        workerPost = kr_session_post(id, &probe);
        workerRequestStop = kr_session_request_stop(id);
        workerOwnerEvent = kr_session_owner_event(id, &probe);
        workerStart = kr_session_start(id, 0, nullptr);
        workerTick = kr_session_tick(id);
        workerIsOwner = kr_session_is_owner(id);
    });
    worker.join();
    if (workerId == ownerThread)
        return 54;
    if (workerPost != KR_SESSION_ERR_STOPPING || workerRequestStop != KR_SESSION_OK ||
        workerOwnerEvent != KR_SESSION_FAILURE || workerStart != KR_SESSION_FAILURE ||
        workerTick != KR_SESSION_FAILURE || workerIsOwner != 0)
        return 55;
    if (g_child.destroyCalls != 0 || g_child.destroyThreadRecorded ||
        kr_session_stopping(id) != 1 || kr_session_pending_quit(id) != 0 ||
        kr_session_is_owner(id) != 1)
        return 56;
    KrEngineEvent probe = MakeEvent(EV_POINTER_MOVE, 2.0f);
    if (kr_session_post(id, &probe) != KR_SESSION_ERR_STOPPING)
        return 57;

    // Concurrent workers quit and stop without destroying off the owner thread.
    std::vector<std::thread> workers;
    std::vector<int32_t> stopResults(4, -1);
    std::vector<int32_t> postResults(4, -1);
    std::vector<std::thread::id> workerIds(4);
    for (size_t i = 0; i < 4; ++i)
    {
        workers.emplace_back([&, i] {
            workerIds[i] = std::this_thread::get_id();
            bool stopOk = true;
            bool postOk = true;
            for (int j = 0; j < 16; ++j)
            {
                kr_session_quit(id);
                if (kr_session_request_stop(id) != KR_SESSION_OK)
                    stopOk = false;
                if (kr_session_post(id, &probe) != KR_SESSION_ERR_STOPPING)
                    postOk = false;
            }
            stopResults[i] = stopOk ? KR_SESSION_OK : -1;
            postResults[i] = postOk ? KR_SESSION_ERR_STOPPING : -1;
        });
    }
    for (std::thread& concurrent : workers)
        concurrent.join();
    for (size_t i = 0; i < workerIds.size(); ++i)
    {
        if (workerIds[i] == ownerThread || stopResults[i] != KR_SESSION_OK ||
            postResults[i] != KR_SESSION_ERR_STOPPING)
            return 58;
    }
    if (g_child.destroyCalls != 0 || g_child.destroyThreadRecorded ||
        kr_session_stopping(id) != 1 || kr_session_pending_quit(id) != 0)
        return 59;

    if (finishWithOwnerQuit)
    {
        kr_session_quit(id);
    }
    else if (kr_session_tick(id) != KR_SESSION_SUCCESS)
    {
        return 60;
    }
    if (g_child.startCalls != 1 || g_child.tickCalls != 0 || g_child.destroyCalls != 1 ||
        !g_child.destroyThreadRecorded || g_child.destroyThread != g_child.createThread ||
        g_child.destroyThread != ownerThread || g_child.destroyThread == workerId)
        return 61;
    for (const std::thread::id& concurrentId : workerIds)
        if (concurrentId == g_child.destroyThread)
            return 62;

    kr_session_quit(id);
    kr_session_quit(id);
    kr_session_quit(id + 1);
    if (g_child.destroyCalls != 1)
        return 63;
    if (kr_session_post(id, &probe) != KR_SESSION_ERR_STALE ||
        kr_session_post(id, nullptr) != KR_SESSION_ERR_INVALID)
        return 64;
    if (kr_session_owner_event(id, &probe) != KR_SESSION_FAILURE ||
        kr_session_tick(id) != KR_SESSION_FAILURE)
        return 65;
    if (kr_session_stopping(id) != 1 || kr_session_pending_quit(id) != 0)
        return 66;
    if (kr_session_request_stop(id) != KR_SESSION_ERR_STALE || kr_session_is_owner(id) != 0 ||
        kr_session_start(id, 0, nullptr) != KR_SESSION_FAILURE)
        return 66;
    if (kr_session_create(KR_SESSION_ABI_VERSION, &callbacks) != 0)
        return 67;
    return 0;
}

bool RunForkedContract(bool finishWithOwnerQuit)
{
    const pid_t pid = fork();
    if (pid < 0)
        return false;
    if (pid == 0)
        _exit(RunWorkerQuitContract(finishWithOwnerQuit));
    int status = 0;
    if (waitpid(pid, &status, 0) != pid)
        return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
} // namespace

int main()
{
    // Run single-session quit/owner contracts in forked children before this
    // process claims its own session slot or starts any threads.
    if (!RunForkedContract(false))
        return 50;
    if (!RunForkedContract(true))
        return 51;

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

    g_mock.createThread = std::this_thread::get_id();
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
    std::thread::id workerId;
    WorkerResult worker_result;
    std::thread worker([&] {
        workerId = std::this_thread::get_id();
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
    if (workerId == g_mock.createThread)
        return 52;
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

    // S3 scheduler ABI contract on the live session.
    if (kr_sched_abi_version() != KR_SCHED_ABI_VERSION || KR_SCHED_ABI_VERSION != 1u)
        return 30;
    if (KR_SCHED_OK != 0 || KR_SCHED_ACTION_ADVANCE != 0 || KR_SCHED_ACTION_WAIT != 1 ||
        KR_SCHED_ACTION_TERMINATE != 2 || KR_SCHED_ACTION_FAIL != 3)
        return 31;
    if (KR_SCHED_REASON_NONE != 0 || KR_SCHED_REASON_OUTPUT_FAILED != 1 ||
        KR_SCHED_REASON_TERMINATE != 2 || KR_SCHED_REASON_PRESENTING != 3 ||
        KR_SCHED_REASON_BACKGROUND != 4 || KR_SCHED_REASON_RETRY_WAIT != 5 ||
        KR_SCHED_REASON_GL_CONTEXT_LOST != 6 || KR_SCHED_REASON_SIZE_INVALID != 7 ||
        KR_SCHED_REASON_ADVANCE != 8 || KR_SCHED_REASON_KEEP_ALIVE_SKIP != 9 ||
        KR_SCHED_REASON_REQUESTED_PRESENT != 10 || KR_SCHED_REASON_KEEP_ALIVE_PRESENT != 11 ||
        KR_SCHED_REASON_FIRST_PRESENT != 12 || KR_SCHED_REASON_NO_WINDOW != 13 ||
        KR_SCHED_REASON_FATAL != 14)
        return 31;
    if (sizeof(KrSchedEnter) != 16u || offsetof(KrSchedEnter, flags) != 4u ||
        offsetof(KrSchedEnter, now_ns) != 8u || sizeof(KrSchedPlan) != 32u ||
        offsetof(KrSchedPlan, action) != 4u || offsetof(KrSchedPlan, advance) != 20u ||
        offsetof(KrSchedPlan, next_deadline_ns) != 24u || sizeof(KrSchedPresentIn) != 24u ||
        offsetof(KrSchedPresentIn, surface_ready) != 8u ||
        offsetof(KrSchedPresentIn, now_ns) != 16u || sizeof(KrSchedPresentOut) != 24u ||
        offsetof(KrSchedPresentOut, wait_ms) != 8u ||
        offsetof(KrSchedPresentOut, next_deadline_ns) != 16u || sizeof(KrSchedRetryOut) != 32u ||
        offsetof(KrSchedRetryOut, fail) != 8u || offsetof(KrSchedRetryOut, attempts) != 16u ||
        sizeof(KrSchedStats) != 112u || offsetof(KrSchedStats, rounds) != 16u ||
        offsetof(KrSchedStats, last_present_ns) != 96u ||
        offsetof(KrSchedStats, last_wait_ms) != 104u)
        return 32;

    const uint64_t schedNow = 10000000000ull;
    const uint64_t ms = 1000000ull;
    KrSchedEnter enter{};
    enter.size = static_cast<uint32_t>(sizeof(enter));
    enter.flags = 0;
    enter.now_ns = schedNow;
    KrSchedPlan plan{};
    plan.size = static_cast<uint32_t>(sizeof(plan));
    if (kr_sched_enter(id, nullptr, &plan) != KR_SESSION_ERR_INVALID ||
        kr_sched_enter(id, &enter, nullptr) != KR_SESSION_ERR_INVALID ||
        kr_sched_enter(0, &enter, &plan) != KR_SESSION_ERR_STALE ||
        kr_sched_get_stats(id, nullptr) != KR_SESSION_ERR_INVALID)
        return 33;
    KrSchedEnter badEnter = enter;
    badEnter.size = 0;
    if (kr_sched_enter(id, &badEnter, &plan) != KR_SESSION_ERR_INVALID)
        return 33;
    badEnter = enter;
    badEnter.flags = 1u << 20;
    if (kr_sched_enter(id, &badEnter, &plan) != KR_SESSION_ERR_INVALID)
        return 33;
    KrSchedPlan badPlan{};
    badPlan.size = 0;
    if (kr_sched_enter(id, &enter, &badPlan) != KR_SESSION_ERR_INVALID)
        return 33;
    int32_t ownerCode = 0;
    std::thread schedWorker([&] {
        KrSchedPlan workerPlan{};
        workerPlan.size = static_cast<uint32_t>(sizeof(workerPlan));
        ownerCode = kr_sched_enter(id, &enter, &workerPlan);
        KrSchedStats workerStats{};
        workerStats.size = static_cast<uint32_t>(sizeof(workerStats));
        if (ownerCode == KR_SESSION_ERR_OWNER &&
            kr_sched_get_stats(id, &workerStats) != KR_SESSION_ERR_OWNER)
            ownerCode = -100;
        if (kr_sched_next_wait_ms(id) != KR_SESSION_ERR_OWNER)
            ownerCode = -101;
    });
    schedWorker.join();
    if (ownerCode != KR_SESSION_ERR_OWNER)
        return 34;

    auto enterWith = [&](uint32_t flags, uint64_t now) {
        KrSchedEnter in{};
        in.size = static_cast<uint32_t>(sizeof(in));
        in.flags = flags;
        in.now_ns = now;
        plan = KrSchedPlan{};
        plan.size = static_cast<uint32_t>(sizeof(plan));
        return kr_sched_enter(id, &in, &plan) == KR_SCHED_OK;
    };
    const uint32_t allFlags = KR_SCHED_ENTER_OUTPUT_FAILED | KR_SCHED_ENTER_TERMINATE |
                              KR_SCHED_ENTER_PRESENTING | KR_SCHED_ENTER_BACKGROUND |
                              KR_SCHED_ENTER_GL_LOST | KR_SCHED_ENTER_SIZE_INVALID;
    if (!enterWith(allFlags, schedNow) || plan.action != KR_SCHED_ACTION_FAIL ||
        plan.reason != KR_SCHED_REASON_OUTPUT_FAILED || plan.wait_ms != 0 ||
        plan.advance != 0 || plan.next_deadline_ns != schedNow)
        return 35;
    if (!enterWith(KR_SCHED_ENTER_TERMINATE | KR_SCHED_ENTER_PRESENTING |
                       KR_SCHED_ENTER_BACKGROUND | KR_SCHED_ENTER_GL_LOST |
                       KR_SCHED_ENTER_SIZE_INVALID,
                   schedNow + ms) ||
        plan.action != KR_SCHED_ACTION_TERMINATE || plan.reason != KR_SCHED_REASON_TERMINATE ||
        plan.wait_ms != 0 || plan.advance != 0)
        return 35;
    if (!enterWith(KR_SCHED_ENTER_PRESENTING | KR_SCHED_ENTER_GL_LOST |
                       KR_SCHED_ENTER_SIZE_INVALID,
                   schedNow + 2 * ms) ||
        plan.action != KR_SCHED_ACTION_WAIT || plan.reason != KR_SCHED_REASON_PRESENTING ||
        plan.wait_ms != 0 || plan.request_present != 0)
        return 35;
    if (!enterWith(KR_SCHED_ENTER_BACKGROUND | KR_SCHED_ENTER_GL_LOST, schedNow + 3 * ms) ||
        plan.action != KR_SCHED_ACTION_WAIT || plan.reason != KR_SCHED_REASON_BACKGROUND ||
        plan.wait_ms != 8 || plan.advance != 0 ||
        plan.next_deadline_ns != schedNow + 3 * ms + 8 * ms)
        return 36;
    if (!enterWith(0, schedNow + 12 * ms) || plan.action != KR_SCHED_ACTION_ADVANCE ||
        plan.reason != KR_SCHED_REASON_ADVANCE || plan.advance != 1 || plan.wait_ms != 0)
        return 36;
    if (!enterWith(KR_SCHED_ENTER_GL_LOST | KR_SCHED_ENTER_SIZE_INVALID, schedNow + 13 * ms) ||
        plan.action != KR_SCHED_ACTION_FAIL || plan.reason != KR_SCHED_REASON_GL_CONTEXT_LOST)
        return 37;
    if (!enterWith(KR_SCHED_ENTER_SIZE_INVALID, schedNow + 14 * ms) ||
        plan.action != KR_SCHED_ACTION_WAIT || plan.reason != KR_SCHED_REASON_SIZE_INVALID ||
        plan.wait_ms != 16 || plan.request_present != 1 || plan.advance != 0 ||
        plan.next_deadline_ns != schedNow + 14 * ms + 16 * ms)
        return 37;
    if (!enterWith(0, schedNow + 31 * ms) || plan.action != KR_SCHED_ACTION_ADVANCE ||
        plan.reason != KR_SCHED_REASON_ADVANCE || plan.advance != 1)
        return 37;

    const uint64_t presentBase = 12000000000ull;
    KrSchedPresentIn pin{};
    pin.size = static_cast<uint32_t>(sizeof(pin));
    pin.requested = 0;
    pin.surface_ready = 1;
    pin.reserved = 0;
    pin.now_ns = presentBase;
    KrSchedPresentOut pout{};
    pout.size = static_cast<uint32_t>(sizeof(pout));
    if (kr_sched_present(id, &pin, &pout) != KR_SCHED_OK || pout.present != 1 ||
        pout.reason != KR_SCHED_REASON_FIRST_PRESENT || pout.wait_ms != 0 ||
        pout.next_deadline_ns != presentBase)
        return 38;
    if (kr_sched_report_presented(id, presentBase, 4) != 0)
        return 38;
    pin.now_ns = presentBase + 499 * ms;
    if (kr_sched_present(id, &pin, &pout) != KR_SCHED_OK || pout.present != 0 ||
        pout.reason != KR_SCHED_REASON_KEEP_ALIVE_SKIP || pout.wait_ms != 1 ||
        pout.next_deadline_ns != presentBase + 500 * ms)
        return 38;
    pin.now_ns = presentBase + 500 * ms;
    if (kr_sched_present(id, &pin, &pout) != KR_SCHED_OK || pout.present != 1 ||
        pout.reason != KR_SCHED_REASON_KEEP_ALIVE_PRESENT)
        return 39;
    pin.requested = 1;
    pin.now_ns = presentBase + 510 * ms;
    if (kr_sched_present(id, &pin, &pout) != KR_SCHED_OK || pout.present != 1 ||
        pout.reason != KR_SCHED_REASON_REQUESTED_PRESENT)
        return 39;
    pin.requested = 0;
    pin.surface_ready = 0;
    pin.now_ns = presentBase + 520 * ms;
    if (kr_sched_present(id, &pin, &pout) != KR_SCHED_OK || pout.present != 1)
        return 39;
    KrSchedPresentIn badPin = pin;
    badPin.size = 0;
    if (kr_sched_present(id, &badPin, &pout) != KR_SESSION_ERR_INVALID)
        return 40;
    badPin = pin;
    badPin.reserved = 1;
    if (kr_sched_present(id, &badPin, &pout) != KR_SESSION_ERR_INVALID)
        return 40;
    badPin = pin;
    badPin.requested = 2;
    if (kr_sched_present(id, &badPin, &pout) != KR_SESSION_ERR_INVALID)
        return 40;
    KrSchedPresentOut badPout{};
    badPout.size = 0;
    pin = KrSchedPresentIn{};
    pin.size = static_cast<uint32_t>(sizeof(pin));
    pin.surface_ready = 1;
    pin.now_ns = presentBase + 530 * ms;
    if (kr_sched_present(id, &pin, &badPout) != KR_SESSION_ERR_INVALID)
        return 40;

    const uint64_t retryBase = 14000000000ull;
    KrSchedRetryOut retry{};
    retry.size = static_cast<uint32_t>(sizeof(retry));
    if (kr_sched_report_retry(id, retryBase, &retry) != KR_SCHED_OK ||
        retry.attempts != 1 || retry.first_warning != 1 || retry.fail != 0 ||
        retry.delay_ms != 16 || retry.next_deadline_ns != retryBase + 16 * ms)
        return 41;
    KrSchedRetryOut badRetry{};
    badRetry.size = 0;
    if (kr_sched_report_retry(id, retryBase, &badRetry) != KR_SESSION_ERR_INVALID ||
        kr_sched_report_retry(id, retryBase, nullptr) != KR_SESSION_ERR_INVALID)
        return 41;
    if (!enterWith(0, retryBase + 8 * ms) || plan.action != KR_SCHED_ACTION_WAIT ||
        plan.reason != KR_SCHED_REASON_RETRY_WAIT || plan.wait_ms != 8 || plan.advance != 0)
        return 42;
    if (kr_sched_report_no_window(id, retryBase + 9 * ms) != KR_SCHED_OK ||
        kr_sched_note_generation(id, 7, retryBase + 10 * ms) != KR_SCHED_OK)
        return 42;
    if (!enterWith(0, retryBase + 11 * ms) || plan.action != KR_SCHED_ACTION_ADVANCE ||
        plan.advance != 1)
        return 42;
    if (kr_sched_report_retry(id, retryBase + 20 * ms, &retry) != KR_SCHED_OK ||
        retry.attempts != 1 || retry.first_warning != 1 || retry.delay_ms != 16)
        return 43;
    if (kr_sched_report_retry(id, retryBase + 40 * ms, &retry) != KR_SCHED_OK ||
        retry.attempts != 2 || retry.first_warning != 0 || retry.delay_ms != 16 ||
        retry.fail != 0)
        return 43;
    for (uint32_t attempt = 3; attempt <= 9; ++attempt)
    {
        if (kr_sched_report_retry(id, retryBase + 100 * ms, &retry) != KR_SCHED_OK ||
            retry.attempts != attempt || retry.first_warning != 0 ||
            retry.delay_ms != 500 || retry.fail != (attempt == 9 ? 1u : 0u))
            return 43;
    }
    if (kr_sched_report_presented(id, retryBase + 200 * ms, 7) != 9)
        return 44;
    if (kr_sched_note_advance(id, 500) != KR_SCHED_OK ||
        kr_sched_note_advance(id, 1200) != KR_SCHED_OK ||
        kr_sched_note_generation(id, 8, retryBase + 205 * ms) != KR_SCHED_OK)
        return 44;
    KrSchedStats stats{};
    stats.size = static_cast<uint32_t>(sizeof(stats));
    if (kr_sched_get_stats(id, &stats) != KR_SCHED_OK || stats.rounds != 10 ||
        stats.presents != 2 || stats.retry_attempts != 10 || stats.failed_presents != 0 ||
        stats.advance_last_ns != 1200 || stats.advance_total_ns != 1700 ||
        stats.advance_max_ns != 1200 || stats.queue_delay_max_ns != 0 ||
        stats.background != 0 || stats.last_present_ns != retryBase + 200 * ms ||
        stats.next_deadline_ns != retryBase + 200 * ms + 500 * ms ||
        kr_sched_next_wait_ms(id) != 0)
        return 45;
    if (kr_sched_note_wait(id, 3) != KR_SCHED_OK || kr_sched_next_wait_ms(id) != 3 ||
        kr_sched_note_wait(id, 100) != KR_SCHED_OK || kr_sched_next_wait_ms(id) != 16)
        return 45;
    if (kr_sched_report_fatal(id, retryBase + 300 * ms) != KR_SCHED_OK ||
        kr_sched_next_wait_ms(id) != 0)
        return 46;
    if (kr_sched_get_stats(id, &stats) != KR_SCHED_OK ||
        stats.last_reason != KR_SCHED_REASON_FATAL || stats.pending_wait_ms != 0 ||
        stats.last_wait_ms != 0 || stats.next_deadline_ns != retryBase + 300 * ms)
        return 46;
    if (!enterWith(0, retryBase + 310 * ms) || plan.action != KR_SCHED_ACTION_FAIL ||
        plan.reason != KR_SCHED_REASON_FATAL || plan.advance != 0)
        return 47;
    if (kr_sched_get_stats(id, &stats) != KR_SCHED_OK || stats.rounds != 11)
        return 47;

    if (g_mock.destroyCalls != 0 || g_mock.destroyThreadRecorded)
        return 52;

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
        g_mock.schedWaitAtStop != 0 ||
        g_mock.finalRequestStopAgain != KR_SESSION_OK ||
        g_mock.finalPostAfterStop != KR_SESSION_ERR_STOPPING)
        return 23;
    if (g_mock.destroyCallsDuringFinalCallback != 0 || g_mock.pendingAfterQuitInside != 0)
        return 24;
    if (g_mock.destroyCalls != 1 || g_mock.handleCallsAtDestroy != g_mock.handleCalls)
        return 24;
    if (!g_mock.destroyThreadRecorded || g_mock.destroyThread != g_mock.createThread ||
        g_mock.createThread != std::this_thread::get_id() || g_mock.destroyThread == workerId)
        return 52;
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
    KrSchedEnter staleEnter{};
    staleEnter.size = static_cast<uint32_t>(sizeof(staleEnter));
    KrSchedPlan stalePlan{};
    stalePlan.size = static_cast<uint32_t>(sizeof(stalePlan));
    KrSchedPresentIn stalePin{};
    stalePin.size = static_cast<uint32_t>(sizeof(stalePin));
    KrSchedPresentOut stalePout{};
    stalePout.size = static_cast<uint32_t>(sizeof(stalePout));
    KrSchedRetryOut staleRetry{};
    staleRetry.size = static_cast<uint32_t>(sizeof(staleRetry));
    KrSchedStats staleStats{};
    staleStats.size = static_cast<uint32_t>(sizeof(staleStats));
    if (kr_sched_enter(id, &staleEnter, &stalePlan) != KR_SESSION_ERR_STALE ||
        kr_sched_present(id, &stalePin, &stalePout) != KR_SESSION_ERR_STALE ||
        kr_sched_note_generation(id, 1, 1) != KR_SESSION_ERR_STALE ||
        kr_sched_report_presented(id, 1, 1) != KR_SESSION_ERR_STALE ||
        kr_sched_report_retry(id, 1, &staleRetry) != KR_SESSION_ERR_STALE ||
        kr_sched_report_no_window(id, 1) != KR_SESSION_ERR_STALE ||
        kr_sched_report_fatal(id, 1) != KR_SESSION_ERR_STALE ||
        kr_sched_note_advance(id, 1) != KR_SESSION_ERR_STALE ||
        kr_sched_note_wait(id, 1) != KR_SESSION_ERR_STALE ||
        kr_sched_get_stats(id, &staleStats) != KR_SESSION_ERR_STALE ||
        kr_sched_next_wait_ms(id) != KR_SESSION_ERR_STALE)
        return 30;
    if (kr_session_create(KR_SESSION_ABI_VERSION, &callbacks) != 0)
        return 29;
    return 0;
}
