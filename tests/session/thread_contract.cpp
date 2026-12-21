#include "tjsCommHead.h"
#include "Platform.h"
#include "PlatformMutex.h"
#include "PlatformThread.h"
#include "TVPMsg.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <thread>
#include <vector>

// Minimal engine-symbol stubs so common/Threads.cpp can be linked on the host
// without building the rest of the engine.
tTJSMessageHolder TVPInternalError(TJS_N("TVPInternalError"), TJS_N("Internal error"), false);

namespace TJS
{
void TJSAddRefMessageMapper()
{
}
void TJSReleaseMessageMapper()
{
}
void TJSRegisterMessageMap(const tjs_char*, tTJSMessageHolder*)
{
}
void TJSUnregisterMessageMap(const tjs_char*)
{
}
tTJSVariantString* TJSAllocVariantString(const tjs_char*)
{
    return nullptr;
}
void tTJSVariantString::Release()
{
}
} // namespace TJS

tjs_int TVPGetProcessorNum()
{
    return 16;
}

void TVPThrowExceptionMessage(const tjs_char* msg, const ttstr& p1, tjs_int num)
{
    (void)msg;
    (void)p1;
    (void)num;
    throw std::runtime_error("TVP internal error");
}

extern int TVPDrawThreadNum;

using Clock = std::chrono::steady_clock;

static void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "ThreadContract failed: %s:%d: %s\n", file, line, expr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

template <typename Pred>
static bool WaitUntil(Pred&& pred, int timeoutMs = 2000)
{
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!pred())
    {
        if (Clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

static long long ElapsedMs(Clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

static void CheckOwnedByCurrentThread(tTJSCriticalSection& cs)
{
    // Recursive lock() returns false only when the current thread holds cs.
    CHECK(!cs.lock());
}

//---------------------------------------------------------------------------
// 线程标识与延迟
//---------------------------------------------------------------------------
static void TestThreadId()
{
    const uint64_t mainId = TVPGetCurrentThreadID();
    CHECK(mainId != 0);
    CHECK(mainId == TVPGetCurrentThreadID());

    constexpr int kCount = 4;
    std::array<uint64_t, kCount> ids{};
    std::array<bool, kCount> stable{};
    std::vector<std::thread> threads;
    for (int i = 0; i < kCount; ++i)
    {
        threads.emplace_back([&, i] {
            ids[i] = TVPGetCurrentThreadID();
            stable[i] = ids[i] != 0 && ids[i] == TVPGetCurrentThreadID();
        });
    }
    for (auto& t : threads)
        t.join();

    for (int i = 0; i < kCount; ++i)
    {
        CHECK(stable[i]);
        CHECK(ids[i] != mainId);
        for (int j = i + 1; j < kCount; ++j)
            CHECK(ids[i] != ids[j]);
    }

    // 主线程标识在多次调用间保持不变
    CHECK(TVPGetCurrentThreadID() == mainId);
}
//---------------------------------------------------------------------------
static void TestSleepFor()
{
    const auto start = Clock::now();
    TVPSleepFor(40);
    const long long ms = ElapsedMs(start);
    CHECK(ms >= 20);
    CHECK(ms < 2000);

    const auto zeroStart = Clock::now();
    TVPSleepFor(0);
    CHECK(ElapsedMs(zeroStart) < 1000);
}

//---------------------------------------------------------------------------
// 临界区与锁定器
//---------------------------------------------------------------------------
static void TestCriticalSection()
{
    tTJSCriticalSection cs;
    CHECK(cs.lock());
    CHECK(!cs.lock()); // 同线程重入返回 false，且不重复加锁

    std::atomic<bool> entered{false};
    std::atomic<bool> acquired{false};
    std::thread contender([&] {
        entered.store(true, std::memory_order_release);
        const bool locked = cs.lock();
        acquired.store(locked, std::memory_order_release);
        if (locked)
            cs.unlock();
    });
    CHECK(WaitUntil([&] { return entered.load(std::memory_order_acquire); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK(!acquired.load(std::memory_order_acquire)); // 跨线程互斥
    cs.unlock();
    contender.join();
    CHECK(acquired.load(std::memory_order_acquire));

    CHECK(cs.lock());
    cs.unlock();

    // Holder 重入失败时不得解锁外层持有的锁
    tTJSCriticalSection holderCs;
    {
        tTJSCriticalSectionHolder outer(holderCs);
        {
            tTJSCriticalSectionHolder inner(holderCs);
            CHECK(!holderCs.lock());
        }
        CheckOwnedByCurrentThread(holderCs);
    }
    CHECK(holderCs.lock());
    holderCs.unlock();

    // 异常路径释放
    tTJSCriticalSection exceptionCs;
    try
    {
        tTJSCriticalSectionHolder holder(exceptionCs);
        throw std::runtime_error("unwind");
    }
    catch (...)
    {
    }
    CHECK(exceptionCs.lock());
    exceptionCs.unlock();

    // 析构时当前线程仍持有锁：析构器清理，不留下未释放的互斥量
    tTJSCriticalSection* heapCs = new tTJSCriticalSection();
    CHECK(heapCs->lock());
    delete heapCs;
}
//---------------------------------------------------------------------------
static void TestUniqueLock()
{
    tTJSCriticalSection cs;
    {
        tTJSUniqueLock lock(cs);
        CheckOwnedByCurrentThread(cs);

        // unlock 后其他线程可持有，再 lock 转移回当前线程
        lock.unlock();
        std::atomic<bool> otherHeld{false};
        std::thread other([&] {
            tTJSUniqueLock inner(cs);
            CheckOwnedByCurrentThread(cs);
            otherHeld.store(true, std::memory_order_release);
        });
        other.join();
        CHECK(otherHeld.load(std::memory_order_acquire));

        lock.lock();
        CheckOwnedByCurrentThread(cs);

        // 递归构造失败时，内部锁不得释放外层锁
        tTJSUniqueLock nested(cs);
        CheckOwnedByCurrentThread(cs);
    }
    CHECK(cs.lock());
    cs.unlock();

    // 重入失败构造的锁不拥有任何锁
    tTJSCriticalSection recursiveCs;
    {
        tTJSUniqueLock outer(recursiveCs);
        {
            tTJSUniqueLock failed(recursiveCs);
            failed.unlock();
            failed.lock();
            CheckOwnedByCurrentThread(recursiveCs);
        }
        CheckOwnedByCurrentThread(recursiveCs);
    }
    CHECK(recursiveCs.lock());
    recursiveCs.unlock();
}

//---------------------------------------------------------------------------
// 条件变量
//---------------------------------------------------------------------------
static void TestConditionTimeoutAndOwner()
{
    tTJSCriticalSection cs;
    tTVPCondition cond;
    {
        tTJSUniqueLock lock(cs);
        CheckOwnedByCurrentThread(cs);
        const auto start = Clock::now();
        const bool signaled = cond.WaitFor(cs, 40);
        const long long ms = ElapsedMs(start);
        CHECK(!signaled);
        CHECK(ms >= 20);
        CHECK(ms < 2000);
        CheckOwnedByCurrentThread(cs);
    }
    CHECK(cs.lock());
    cs.unlock();

    // 调用方循环按截止时间等待，容忍虚假唤醒/早醒并检查 owner 恢复
    {
        tTJSUniqueLock lock(cs);
        const auto start = Clock::now();
        const auto deadline = start + std::chrono::milliseconds(90);
        while (Clock::now() < deadline)
        {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - Clock::now());
            if (left.count() <= 0)
                break;
            cond.WaitFor(cs, static_cast<unsigned int>(left.count()));
            CheckOwnedByCurrentThread(cs);
        }
        CHECK(ElapsedMs(start) >= 70);
        CheckOwnedByCurrentThread(cs);
    }
    CHECK(cs.lock());
    cs.unlock();
}
//---------------------------------------------------------------------------
static void TestConditionWaitReleasesSection()
{
    tTJSCriticalSection cs;
    tTVPCondition cond;
    std::atomic<bool> waiterEntered{false};
    std::atomic<bool> waiterWoke{false};

    std::thread waiter([&] {
        tTJSUniqueLock lock(cs);
        waiterEntered.store(true, std::memory_order_release);
        const bool signaled = cond.WaitFor(cs, 3000);
        CheckOwnedByCurrentThread(cs);
        waiterWoke.store(signaled, std::memory_order_release);
    });

    CHECK(WaitUntil([&] { return waiterEntered.load(std::memory_order_acquire); }));
    {
        // 能取得 cs 说明 WaitFor 在等待期间释放了互斥量并清除了 owner
        tTJSUniqueLock lock(cs);
        CHECK(!waiterWoke.load(std::memory_order_acquire));
        cond.notify_all();
    }
    waiter.join();
    CHECK(waiterWoke.load(std::memory_order_acquire));

    // 无限 Wait 同样释放 cs，并被 notify_one 唤醒后恢复 owner
    tTJSCriticalSection waitCs;
    tTVPCondition waitCond;
    std::atomic<bool> infiniteEntered{false};
    std::atomic<bool> infiniteWoke{false};
    std::thread infiniteWaiter([&] {
        tTJSUniqueLock lock(waitCs);
        infiniteEntered.store(true, std::memory_order_release);
        waitCond.Wait(waitCs);
        CheckOwnedByCurrentThread(waitCs);
        infiniteWoke.store(true, std::memory_order_release);
    });
    CHECK(WaitUntil([&] { return infiniteEntered.load(std::memory_order_acquire); }));
    {
        tTJSUniqueLock lock(waitCs);
    }
    waitCond.notify_one();
    infiniteWaiter.join();
    CHECK(infiniteWoke.load(std::memory_order_acquire));
}
//---------------------------------------------------------------------------
static void TestConditionNotifyOneAndAll()
{
    tTJSCriticalSection cs;
    tTVPCondition cond;
    constexpr int kWaiterCount = 3;
    std::atomic<int> waiting{0};
    std::atomic<int> woken{0};
    std::atomic<bool> timedOut{false};
    int releaseBudget = 0; // guarded by cs

    auto waiter = [&] {
        tTJSUniqueLock lock(cs);
        waiting.fetch_add(1, std::memory_order_release);
        while (releaseBudget == 0)
        {
            if (!cond.WaitFor(cs, 3000))
                timedOut.store(true, std::memory_order_release);
            CheckOwnedByCurrentThread(cs);
        }
        --releaseBudget;
        woken.fetch_add(1, std::memory_order_release);
    };

    std::vector<std::thread> waiters;
    for (int i = 0; i < kWaiterCount; ++i)
        waiters.emplace_back(waiter);

    CHECK(WaitUntil([&] {
        return waiting.load(std::memory_order_acquire) == kWaiterCount;
    }));
    {
        // 获取 cs 确保所有等待者都已进入 WaitFor 并释放临界区
        tTJSUniqueLock lock(cs);
        releaseBudget = 1;
        cond.notify_one();
    }
    CHECK(WaitUntil([&] { return woken.load(std::memory_order_acquire) == 1; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(woken.load(std::memory_order_acquire) == 1);

    {
        tTJSUniqueLock lock(cs);
        releaseBudget = kWaiterCount - 1;
        cond.notify_all();
    }
    for (auto& t : waiters)
        t.join();
    CHECK(!timedOut.load(std::memory_order_acquire));
    CHECK(woken.load(std::memory_order_acquire) == kWaiterCount);
}

//---------------------------------------------------------------------------
// tTVPThreadEvent
//---------------------------------------------------------------------------
static void TestThreadEvent()
{
    tTVPThreadEvent ev;

    // 连续 Set 在无等待者时不阻塞、不崩溃
    ev.Set();
    ev.Set();

    const auto timeoutStart = Clock::now();
    CHECK(!ev.WaitFor(40));
    const long long timeoutMs = ElapsedMs(timeoutStart);
    CHECK(timeoutMs >= 20);
    CHECK(timeoutMs < 2000);

    // timeout=0 无限等待由 Set 唤醒
    for (int i = 0; i < 3; ++i)
    {
        std::atomic<bool> ready{false};
        std::atomic<int> result{-1};
        std::thread waiter([&] {
            ready.store(true, std::memory_order_release);
            result.store(ev.WaitFor(0) ? 1 : 0, std::memory_order_release);
        });
        CHECK(WaitUntil([&] { return ready.load(std::memory_order_acquire); }));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ev.Set();
        waiter.join();
        CHECK(result.load(std::memory_order_acquire) == 1);
    }

    // 两个等待者被连续两次 Set 唤醒
    tTVPThreadEvent ev2;
    std::atomic<int> ready2{0};
    std::atomic<int> woken2{0};
    auto waiter2 = [&] {
        ready2.fetch_add(1, std::memory_order_release);
        if (ev2.WaitFor(2000))
            woken2.fetch_add(1, std::memory_order_release);
    };
    std::thread first(waiter2);
    std::thread second(waiter2);
    CHECK(WaitUntil([&] { return ready2.load(std::memory_order_acquire) == 2; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ev2.Set();
    ev2.Set();
    first.join();
    second.join();
    CHECK(woken2.load(std::memory_order_acquire) == 2);

    // 调用方以谓词循环处理超时/早醒
    tTVPThreadEvent ev3;
    std::atomic<bool> flag{false};
    std::atomic<bool> sawTimeout{false};
    std::atomic<bool> done{false};
    std::thread poller([&] {
        while (!flag.load(std::memory_order_acquire))
        {
            if (!ev3.WaitFor(20))
                sawTimeout.store(true, std::memory_order_release);
        }
        done.store(true, std::memory_order_release);
    });
    CHECK(WaitUntil([&] { return sawTimeout.load(std::memory_order_acquire); }));
    CHECK(!done.load(std::memory_order_acquire));
    flag.store(true, std::memory_order_release);
    ev3.Set();
    poller.join();
    CHECK(done.load(std::memory_order_acquire));
}

//---------------------------------------------------------------------------
// 自旋锁
//---------------------------------------------------------------------------
static void TestSpinLock()
{
    tTJSSpinLock spin;
    constexpr int kThreads = 4;
    constexpr int kIterations = 10000;
    int shared = 0;
    std::vector<std::thread> workers;
    for (int i = 0; i < kThreads; ++i)
    {
        workers.emplace_back([&] {
            for (int j = 0; j < kIterations; ++j)
            {
                tTJSSpinLockHolder holder(spin);
                ++shared;
            }
        });
    }
    for (auto& t : workers)
        t.join();
    CHECK(shared == kThreads * kIterations);

    tTJSSpinLock basic;
    basic.lock();
    basic.unlock();
}

//---------------------------------------------------------------------------
// tTVPThread
//---------------------------------------------------------------------------
class RecordThread : public tTVPThread
{
public:
    std::atomic<int> executed{0};
    std::atomic<int> exited{0};
    std::atomic<bool> currentInside{false};
    std::atomic<bool> currentInCtor{true};

    RecordThread() : tTVPThread("record")
    {
        currentInCtor.store(IsCurrentThread(), std::memory_order_release);
    }

protected:
    void Execute() override
    {
        executed.fetch_add(1, std::memory_order_release);
        currentInside.store(IsCurrentThread(), std::memory_order_release);
    }
    void OnExit() override
    {
        exited.fetch_add(1, std::memory_order_release);
    }
};
//---------------------------------------------------------------------------
class SleepWakeThread : public tTVPThread
{
public:
    std::atomic<bool> sleeping{false};
    std::atomic<bool> sleepReturned{false};
    std::atomic<int> exited{0};

    SleepWakeThread() : tTVPThread("sleep") {}

protected:
    void Execute() override
    {
        sleeping.store(true, std::memory_order_release);
        Sleep(5000);
        sleepReturned.store(true, std::memory_order_release);
    }
    void OnExit() override
    {
        exited.fetch_add(1, std::memory_order_release);
    }
};
//---------------------------------------------------------------------------
class SelfWaitThread : public tTVPThread
{
public:
    std::atomic<bool> executed{false};
    std::atomic<bool> currentInside{false};
    std::atomic<bool> waitForReturned{false};
    std::atomic<bool> stopThreadReturned{false};
    std::atomic<bool> sawTerminated{false};
    std::atomic<int> exited{0};

    SelfWaitThread() : tTVPThread("selfwait") {}

protected:
    void Execute() override
    {
        executed.store(true, std::memory_order_release);
        currentInside.store(IsCurrentThread(), std::memory_order_release);
        WaitFor(); // 自等待不应死锁
        waitForReturned.store(true, std::memory_order_release);
        StopThread(); // 自 join 不应死锁
        stopThreadReturned.store(true, std::memory_order_release);
        sawTerminated.store(GetTerminated(), std::memory_order_release);
    }
    void OnExit() override
    {
        exited.fetch_add(1, std::memory_order_release);
    }
};
//---------------------------------------------------------------------------
class TerminateThread : public tTVPThread
{
public:
    std::atomic<bool> started{false};
    std::atomic<bool> sawTerminated{false};
    std::atomic<int> exited{0};

    TerminateThread() : tTVPThread("terminate") {}

protected:
    void Execute() override
    {
        started.store(true, std::memory_order_release);
        while (!GetTerminated())
            Sleep(2);
        sawTerminated.store(true, std::memory_order_release);
    }
    void OnExit() override
    {
        exited.fetch_add(1, std::memory_order_release);
    }
};
//---------------------------------------------------------------------------
struct SharedFlags
{
    std::atomic<int> executed{0};
    std::atomic<int> exited{0};
};

class AbortOnDestroyThread : public tTVPThread
{
    SharedFlags* flags;

public:
    explicit AbortOnDestroyThread(SharedFlags* f) : tTVPThread("never"), flags(f) {}

protected:
    void Execute() override
    {
        flags->executed.fetch_add(1, std::memory_order_release);
    }
    void OnExit() override
    {
        flags->exited.fetch_add(1, std::memory_order_release);
    }
};
//---------------------------------------------------------------------------
static void TestThread()
{
    // 默认 Suspended，Resume 后执行并 OnExit，WaitFor 只 join
    {
        RecordThread th;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        CHECK(th.executed.load(std::memory_order_acquire) == 0);
        CHECK(!th.IsCurrentThread());
        CHECK(!th.IsRunning());
        th.SetPriority(ttpHighest);
        CHECK(th.GetPriority() == ttpNormal);
        th.Resume();
        CHECK(th.IsRunning());
        th.WaitFor();
        th.WaitFor(); // 重复 join 安全
        CHECK(th.executed.load(std::memory_order_acquire) == 1);
        CHECK(th.exited.load(std::memory_order_acquire) == 1);
        CHECK(th.currentInside.load(std::memory_order_acquire));
        CHECK(!th.currentInCtor.load(std::memory_order_acquire));
        CHECK(!th.IsCurrentThread());
    }

    // Sleep 可被其他线程的 StopThread 唤醒（含唤醒与进入等待竞争）
    for (int i = 0; i < 10; ++i)
    {
        SleepWakeThread th;
        th.Resume();
        CHECK(WaitUntil([&] { return th.sleeping.load(std::memory_order_acquire); }));
        if ((i & 1) == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const auto stopStart = Clock::now();
        th.StopThread();
        const long long stopMs = ElapsedMs(stopStart);
        CHECK(stopMs < 1000);
        CHECK(th.sleepReturned.load(std::memory_order_acquire));
        CHECK(th.exited.load(std::memory_order_acquire) == 1);
        th.StopThread(); // 多次 StopThread 安全
        th.WaitFor();
    }

    // 自等待与自行 StopThread 不阻塞自身
    {
        SelfWaitThread th;
        th.Resume();
        th.WaitFor();
        CHECK(th.executed.load(std::memory_order_acquire));
        CHECK(th.currentInside.load(std::memory_order_acquire));
        CHECK(th.waitForReturned.load(std::memory_order_acquire));
        CHECK(th.stopThreadReturned.load(std::memory_order_acquire));
        CHECK(th.sawTerminated.load(std::memory_order_acquire));
        CHECK(th.exited.load(std::memory_order_acquire) == 1);
    }

    // Terminate 仅置位，Execute 观察后退出，WaitFor join
    {
        TerminateThread th;
        th.Resume();
        CHECK(WaitUntil([&] { return th.started.load(std::memory_order_acquire); }));
        th.Terminate();
        CHECK(th.GetTerminated());
        th.WaitFor();
        CHECK(th.sawTerminated.load(std::memory_order_acquire));
        CHECK(th.exited.load(std::memory_order_acquire) == 1);
    }

    // 析构未 Resume 的线程：唤醒等待中的工作线程并安全 join
    for (int i = 0; i < 50; ++i)
    {
        SharedFlags flags;
        {
            AbortOnDestroyThread th(&flags);
        }
        CHECK(flags.executed.load(std::memory_order_acquire) == 0);
        CHECK(flags.exited.load(std::memory_order_acquire) == 0);
    }
}

//---------------------------------------------------------------------------
// 线程数 / 并行任务
//---------------------------------------------------------------------------
static void TestThreadNumAndTasks()
{
    const int savedDrawThreadNum = TVPDrawThreadNum;
    TVPDrawThreadNum = 2;
    CHECK(TVPGetThreadNum() == 2);
    TVPDrawThreadNum = TVPMaxThreadNum + 3;
    CHECK(TVPGetThreadNum() == TVPMaxThreadNum);
    TVPDrawThreadNum = 0;
    const int autoNum = TVPGetThreadNum();
    CHECK(autoNum >= 1);
    CHECK(autoNum <= TVPMaxThreadNum);
#ifdef _KRKRWGPU3_ANDROID
    CHECK(autoNum <= 4);
#endif
    TVPDrawThreadNum = savedDrawThreadNum;

    std::array<int, 9> hits{};
    hits.fill(0);
    TVPExecThreadTask(1, [&](int i) {
        if (i >= 0 && i < static_cast<int>(hits.size()))
            ++hits[static_cast<size_t>(i)];
    });
    CHECK(hits[0] == 1);
    for (size_t i = 1; i < hits.size(); ++i)
        CHECK(hits[i] == 0);

    hits.fill(0);
    int total = 0;
    TVPExecThreadTask(5, [&](int i) {
        ++total;
        if (i >= 0 && i < static_cast<int>(hits.size()))
            ++hits[static_cast<size_t>(i)];
    });
    CHECK(total == 5);
    for (size_t i = 0; i < 5; ++i)
        CHECK(hits[i] == 1);
    for (size_t i = 5; i < hits.size(); ++i)
        CHECK(hits[i] == 0);

    std::atomic<int> concurrent{0};
    std::thread a([&] {
        TVPExecThreadTask(4, [&](int) { concurrent.fetch_add(1, std::memory_order_relaxed); });
    });
    std::thread b([&] {
        TVPExecThreadTask(3, [&](int) { concurrent.fetch_add(1, std::memory_order_relaxed); });
    });
    a.join();
    b.join();
    CHECK(concurrent.load(std::memory_order_acquire) == 7);

    const uint64_t callerId = TVPGetCurrentThreadID();
    uint64_t taskId = 0;
    TVPExecThreadTask(1, [&](int) { taskId = TVPGetCurrentThreadID(); });
    CHECK(taskId == callerId);
}

//---------------------------------------------------------------------------
// 线程退出回调
//---------------------------------------------------------------------------
static std::atomic<int> g_exitEvents{0};

class ExitThread : public tTVPThread
{
public:
    ExitThread() : tTVPThread("exit") {}

protected:
    void Execute() override {}
};

static void TestExitEvents()
{
    TVPAddOnThreadExitEvent([] { g_exitEvents.fetch_add(1, std::memory_order_relaxed); });
    CHECK(g_exitEvents.load(std::memory_order_acquire) == 0);
    TVPOnThreadExited();
    CHECK(g_exitEvents.load(std::memory_order_acquire) == 1);
    TVPOnThreadExited();
    CHECK(g_exitEvents.load(std::memory_order_acquire) == 2);

    {
        ExitThread th;
        th.Resume();
        th.WaitFor();
    }
    CHECK(g_exitEvents.load(std::memory_order_acquire) == 3);

    TVPOnThreadExited();
    CHECK(g_exitEvents.load(std::memory_order_acquire) == 4);
}

int main()
{
    TestThreadId();
    TestSleepFor();
    TestCriticalSection();
    TestUniqueLock();
    TestConditionTimeoutAndOwner();
    TestConditionWaitReleasesSection();
    TestConditionNotifyOneAndAll();
    TestThreadEvent();
    TestSpinLock();
    TestThread();
    TestThreadNumAndTasks();
    TestExitEvents();
    std::puts("ThreadContract passed");
    return 0;
}
