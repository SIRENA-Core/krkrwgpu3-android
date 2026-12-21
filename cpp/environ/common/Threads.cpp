#include "tjsCommHead.h"
#include "Platform.h"
#include "PlatformMutex.h"
#include "PlatformThread.h"

#include "TVPMsg.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

//---------------------------------------------------------------------------
// tTVPThread : a wrapper class for thread
//---------------------------------------------------------------------------
#define THR_IMPL ((TVPThreadImpl*)_impl)
struct TVPThreadImpl
{
    std::thread thread;
    std::mutex mutex;
    std::mutex joinMutex;
    std::condition_variable cond;
    std::atomic<uint64_t> tid{0};
    std::atomic<bool> aborting{false};
    uint64_t wakeGeneration{0};
};

static std::atomic<uint64_t> TVPNextThreadId{1};

uint64_t TVPGetCurrentThreadID()
{
    static thread_local const uint64_t id =
        TVPNextThreadId.fetch_add(1, std::memory_order_relaxed);
    return id;
}

// Serialize joiners, and treat self-join as a no-op so a worker may call
// WaitFor()/StopThread() on itself without deadlocking. The unique per-thread
// id is set before the worker can run user code, so it is safe to inspect
// without touching the std::thread object from the worker itself.
static void TVPJoinThreadImpl(TVPThreadImpl* impl, bool detachSelf)
{
    if (impl->tid.load(std::memory_order_acquire) == TVPGetCurrentThreadID())
    {
        if (detachSelf && impl->thread.joinable())
            impl->thread.detach();
        return;
    }
    std::lock_guard<std::mutex> lock(impl->joinMutex);
    if (impl->thread.joinable())
        impl->thread.join();
}

tTVPThread::tTVPThread(const char* name)
{
    (void)name;
    Terminated = false;
    Suspended = true;

    TVPThreadImpl* impl = nullptr;
    try
    {
        impl = new TVPThreadImpl();
    }
    catch (...)
    {
        _impl = nullptr;
        TVPThrowInternalError;
    }
    _impl = impl;
    try
    {
        impl->thread = std::thread(StartProc, this);
    }
    catch (...)
    {
        _impl = nullptr;
        delete impl;
        TVPThrowInternalError;
    }
}
//---------------------------------------------------------------------------
tTVPThread::~tTVPThread()
{
    TVPThreadImpl* impl = THR_IMPL;
    if (impl)
    {
        // Wake a worker still waiting for Resume()/StopThread so it can exit
        // without invoking virtual Execute()/OnExit() on a destroyed object.
        {
            std::lock_guard<std::mutex> lock(impl->mutex);
            Terminated = true;
            impl->aborting.store(true, std::memory_order_release);
            ++impl->wakeGeneration;
        }
        impl->cond.notify_all();
        TVPJoinThreadImpl(impl, true);
        delete impl;
    }
    _impl = nullptr;
}
//---------------------------------------------------------------------------
void tTVPThread::Terminate()
{
    TVPThreadImpl* impl = THR_IMPL;
    if (impl)
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        Terminated = true;
    }
    else
    {
        Terminated = true;
    }
}
void tTVPThread::StopThread()
{
    TVPThreadImpl* impl = THR_IMPL;
    if (!impl)
    {
        Terminated = true;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        Terminated = true;
        ++impl->wakeGeneration;
    }
    impl->cond.notify_all();
    TVPJoinThreadImpl(impl, false);
}
//---------------------------------------------------------------------------
void tTVPThread::Sleep(unsigned int milliseconds)
{
    if (!IsCurrentThread())
    {
        TVPSleepFor(milliseconds);
        return;
    }
    TVPThreadImpl* impl = THR_IMPL;
    if (!impl)
    {
        TVPSleepFor(milliseconds);
        return;
    }
    std::unique_lock<std::mutex> lock(impl->mutex);
    const uint64_t generation = impl->wakeGeneration;
    impl->cond.wait_for(lock, std::chrono::milliseconds(milliseconds), [&] {
        return Terminated || impl->wakeGeneration != generation ||
               impl->aborting.load(std::memory_order_acquire);
    });
}
//---------------------------------------------------------------------------
bool tTVPThread::IsCurrentThread()
{
    TVPThreadImpl* impl = THR_IMPL;
    if (!impl)
        return false;
    return impl->tid.load(std::memory_order_acquire) == TVPGetCurrentThreadID();
}
//---------------------------------------------------------------------------
int tTVPThread::StartProc(void* arg)
{
    tTVPThread* _this = static_cast<tTVPThread*>(arg);
    TVPThreadImpl* impl = (TVPThreadImpl*)_this->_impl;
    if (!impl)
        return 0;

    impl->tid.store(TVPGetCurrentThreadID(), std::memory_order_release);

    // 等待恢复；若启动前已被终止或对象正在析构，直接退出，
    // 不调用 Execute/OnExit，避免访问尚未准备或已销毁的状态。
    bool run = false;
    {
        std::unique_lock<std::mutex> lock(impl->mutex);
        impl->cond.wait(lock, [&] {
            return !_this->Suspended || _this->Terminated ||
                   impl->aborting.load(std::memory_order_acquire);
        });
        run = !_this->Suspended && !_this->Terminated &&
              !impl->aborting.load(std::memory_order_acquire);
    }
    if (!run)
        return 0;
    _this->Execute();
    _this->OnExit();
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        _this->Terminated = false;
    }
    TVPOnThreadExited();

    return 0;
}
//---------------------------------------------------------------------------
void tTVPThread::WaitFor()
{
    TVPThreadImpl* impl = THR_IMPL;
    if (!impl)
        return;
    TVPJoinThreadImpl(impl, false);
}
//---------------------------------------------------------------------------
tTVPThreadPriority tTVPThread::GetPriority()
{
    // do nothing
    return ttpNormal;
}
//---------------------------------------------------------------------------
void tTVPThread::SetPriority(tTVPThreadPriority pri)
{
    (void)pri;
    // do nothing
}
//---------------------------------------------------------------------------
void tTVPThread::Resume()
{
    TVPThreadImpl* impl = THR_IMPL;
    if (!impl)
    {
        Suspended = false;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        Suspended = false;
        ++impl->wakeGeneration;
    }
    impl->cond.notify_all();
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPThreadEvent
//---------------------------------------------------------------------------
#define EVT_IMPL ((TVPThreadEventImpl*)_impl)
struct TVPThreadEventImpl
{
    std::mutex mutex;
    std::condition_variable cond;
};

tTVPThreadEvent::tTVPThreadEvent()
{
    _impl = new TVPThreadEventImpl;
}

tTVPThreadEvent::~tTVPThreadEvent()
{
    delete EVT_IMPL;
    _impl = nullptr;
}

void tTVPThreadEvent::Set()
{
    TVPThreadEventImpl* impl = EVT_IMPL;
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->cond.notify_one();
    }
}
//---------------------------------------------------------------------------
bool tTVPThreadEvent::WaitFor(int timeout)
{
    // wait for event;
    // returns true if the event is set, otherwise (when timed out) returns false.

    TVPThreadEventImpl* impl = EVT_IMPL;
    std::unique_lock<std::mutex> lock(impl->mutex);
    bool result;
    if (timeout > 0)
    {
        result = impl->cond.wait_for(lock, std::chrono::milliseconds(timeout)) !=
                 std::cv_status::timeout;
    }
    else
    {
        impl->cond.wait(lock);
        result = true;
    }
    return result;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
int TVPDrawThreadNum = 1;

//---------------------------------------------------------------------------
int TVPGetThreadNum(void)
{
    tjs_int threadNum = TVPDrawThreadNum ? TVPDrawThreadNum : TVPGetProcessorNum();
#ifdef _KRKRWGPU3_ANDROID
    // On mobile, using every logical core for one blend competes with the
    // script, audio and render threads, and frequently wakes efficiency cores.
    // Explicit -drawthread values remain authoritative; only auto is capped.
    if (!TVPDrawThreadNum)
        threadNum = std::min<tjs_int>(threadNum, 4);
#endif
    threadNum = std::min(threadNum, TVPMaxThreadNum);
    return threadNum;
}

//---------------------------------------------------------------------------
void TVPExecThreadTask(int numThreads, TVP_THREAD_TASK_FUNC func)
{
    if (numThreads == 1)
    {
        func(0);
        return;
    }

#pragma omp parallel for schedule(static)
    for (int i = 0; i < numThreads; ++i)
        func(i);
}
//---------------------------------------------------------------------------

// xp3filter cleaner
std::vector<std::function<void()>> _OnThreadExitedEvents;

static std::mutex& TVPThreadExitEventMutex()
{
    static std::mutex mutex;
    return mutex;
}

void TVPOnThreadExited()
{
    std::vector<std::function<void()>> events;
    {
        std::lock_guard<std::mutex> lock(TVPThreadExitEventMutex());
        events = _OnThreadExitedEvents;
    }
    for (const auto& ev : events)
    {
        if (ev)
            ev();
    }
}

void TVPAddOnThreadExitEvent(const std::function<void()>& ev)
{
    std::lock_guard<std::mutex> lock(TVPThreadExitEventMutex());
    _OnThreadExitedEvents.emplace_back(ev);
}

void TVPSleepFor(uint32_t ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

//---------------------------------------------------------------------------
// tTJSCriticalSection
//---------------------------------------------------------------------------
struct tTJSCriticalSectionImpl
{
    std::mutex mutex;
    std::atomic<uint64_t> owner{0};

    tTJSCriticalSectionImpl() = default;
    ~tTJSCriticalSectionImpl()
    {
        // 析构前仅清理由当前线程持有的锁，避免销毁仍被其他线程持有的互斥量
        if (owner.load(std::memory_order_acquire) == TVPGetCurrentThreadID())
        {
            owner.store(0, std::memory_order_release);
            mutex.unlock();
        }
    }

    bool lock()
    {
        const uint64_t id = TVPGetCurrentThreadID();
        if (owner.load(std::memory_order_acquire) == id)
            return false;

        mutex.lock();
        owner.store(id, std::memory_order_release);
        return true;
    }
    void unlock()
    {
        if (owner.load(std::memory_order_acquire) != TVPGetCurrentThreadID())
            return;
        owner.store(0, std::memory_order_release);
        mutex.unlock();
    }
};

bool tTJSCriticalSection::lock()
{
    return _impl->lock();
}
void tTJSCriticalSection::unlock()
{
    _impl->unlock();
}
tTJSCriticalSection::tTJSCriticalSection()
{
    _impl = new tTJSCriticalSectionImpl;
}
tTJSCriticalSection::~tTJSCriticalSection()
{
    delete _impl;
    _impl = nullptr;
}

//---------------------------------------------------------------------------
// tTJSCriticalSectionHolder
//---------------------------------------------------------------------------
tTJSCriticalSectionHolder::tTJSCriticalSectionHolder(tTJSCriticalSection& cs)
{
    if (cs.lock())
    {
        _cs = &cs;
    }
    else
    {
        _cs = nullptr;
    }
}
tTJSCriticalSectionHolder::~tTJSCriticalSectionHolder()
{
    if (_cs)
        _cs->unlock();
}

//---------------------------------------------------------------------------
// tTJSUniqueLock
//---------------------------------------------------------------------------
tTJSUniqueLock::tTJSUniqueLock(tTJSCriticalSection& cs) : owns(false)
{
    if (cs.lock())
    {
        _cs = &cs;
        owns = true;
    }
    else
    {
        _cs = nullptr;
    }
}
tTJSUniqueLock::~tTJSUniqueLock()
{
    if (owns && _cs)
        _cs->unlock();
}
void tTJSUniqueLock::unlock()
{
    if (!owns)
        return;
    owns = false;
    if (_cs)
        _cs->unlock();
}
void tTJSUniqueLock::lock()
{
    if (owns)
        return;
    if (_cs && _cs->lock())
        owns = true;
}

//---------------------------------------------------------------------------
// tTVPCondition
//---------------------------------------------------------------------------
struct TVPConditionImpl
{
    std::condition_variable cond;
};

tTVPCondition::tTVPCondition() : _impl(new TVPConditionImpl())
{
}
tTVPCondition::~tTVPCondition()
{
    delete static_cast<TVPConditionImpl*>(_impl);
    _impl = nullptr;
}
void tTVPCondition::notify_one()
{
    TVPConditionImpl* impl = static_cast<TVPConditionImpl*>(_impl);
    if (impl)
        impl->cond.notify_one();
}
void tTVPCondition::notify_all()
{
    TVPConditionImpl* impl = static_cast<TVPConditionImpl*>(_impl);
    if (impl)
        impl->cond.notify_all();
}
void tTVPCondition::Wait(tTJSCriticalSection& cs)
{
    TVPConditionImpl* impl = static_cast<TVPConditionImpl*>(_impl);
    tTJSCriticalSectionImpl* csImpl = cs._impl;
    if (!impl || !csImpl)
        return;
    const uint64_t id = TVPGetCurrentThreadID();
    if (csImpl->owner.load(std::memory_order_acquire) != id)
        return; // 调用方必须持有 cs，避免误清其他线程的 owner
    // 调用方持有 cs 锁；等待期间释放底层 mutex 并清除 owner，
    // 被唤醒并重新持有 mutex 后恢复 owner，保持与 tTJSCriticalSection 一致。
    csImpl->owner.store(0, std::memory_order_release);
    std::unique_lock<std::mutex> lock(csImpl->mutex, std::adopt_lock);
    try
    {
        impl->cond.wait(lock);
    }
    catch (...)
    {
        if (lock.owns_lock())
        {
            csImpl->owner.store(id, std::memory_order_release);
            lock.release();
        }
        throw;
    }
    csImpl->owner.store(id, std::memory_order_release);
    lock.release();
}
bool tTVPCondition::WaitFor(tTJSCriticalSection& cs, unsigned int ms)
{
    TVPConditionImpl* impl = static_cast<TVPConditionImpl*>(_impl);
    tTJSCriticalSectionImpl* csImpl = cs._impl;
    if (!impl || !csImpl)
        return false;
    const uint64_t id = TVPGetCurrentThreadID();
    if (csImpl->owner.load(std::memory_order_acquire) != id)
        return false; // 调用方必须持有 cs
    csImpl->owner.store(0, std::memory_order_release);
    std::unique_lock<std::mutex> lock(csImpl->mutex, std::adopt_lock);
    std::cv_status status = std::cv_status::timeout;
    try
    {
        status = impl->cond.wait_for(lock, std::chrono::milliseconds(ms));
    }
    catch (...)
    {
        if (lock.owns_lock())
        {
            csImpl->owner.store(id, std::memory_order_release);
            lock.release();
        }
        throw;
    }
    csImpl->owner.store(id, std::memory_order_release);
    lock.release();
    return status == std::cv_status::no_timeout;
}

//---------------------------------------------------------------------------
// tTJSSpinLock
//---------------------------------------------------------------------------
void tTJSSpinLock::lock()
{
    while (__atomic_exchange_n(&splock, 1, __ATOMIC_ACQUIRE) != 0)
    {
        while (__atomic_load_n(&splock, __ATOMIC_RELAXED) != 0)
        {
#if defined(__aarch64__) || defined(__arm__) || defined(__i386__) || defined(__x86_64__)
#if defined(__aarch64__) || defined(__arm__)
            __asm__ __volatile__("yield");
#else
            __asm__ __volatile__("pause");
#endif
#endif
        }
    }
}
void tTJSSpinLock::unlock()
{
    __atomic_store_n(&splock, 0, __ATOMIC_RELEASE);
}
tTJSSpinLock::tTJSSpinLock()
{
    splock = 0;
}

tTJSSpinLockHolder::tTJSSpinLockHolder(tTJSSpinLock& lock)
{
    lock.lock();
    Lock = &lock;
}
tTJSSpinLockHolder::~tTJSSpinLockHolder()
{
    if (Lock)
    {
        Lock->unlock();
    }
}
//---------------------------------------------------------------------------
