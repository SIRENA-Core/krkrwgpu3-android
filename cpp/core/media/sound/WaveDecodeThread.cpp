#include "tjsCommHead.h"
#include "WaveDecodeThread.h"

#include <algorithm>
#include <atomic>
#include <vector>

#include "Platform.h"
#include "PlatformThread.h"
#include "tjsNativeWaveSoundBuffer.h"

static int TVPDecodeThreadCount = 0; // 0 = auto
static bool TVPDecodeThreadCountExplicit = false;

static int TVPNormalizeDecodeThreadCount(int count, bool explicitOption)
{
    int maxCount = TVPMaxThreadNum;
#if defined(_KRKRWGPU3_ANDROID)
    // Audio decode workers compete with software blending, script and SDL
    // audio threads on mobile SoCs. Keep auto conservative; still allow a
    // bounded explicit override for heavier audio workloads.
    maxCount = (explicitOption && count > 0) ? 4 : 2;
#endif
    maxCount = std::min(maxCount, TVPMaxThreadNum);

    if (count <= 0)
        count = std::max(1, TVPGetProcessorNum());

    return std::min(std::max(count, 1), maxCount);
}

void TVPSetWaveDecodeThreadCount(int count)
{
    TVPDecodeThreadCount = count;
    TVPDecodeThreadCountExplicit = true;
}

//---------------------------------------------------------------------------
// tTVPWaveSoundBufferDecodePool : shared decode thread pool
//---------------------------------------------------------------------------
class tTVPWaveSoundBufferDecodePool
{
    friend class tTVPWaveSoundBufferDecodePoolWorker;

    class tTVPWaveSoundBufferDecodePoolWorker : public tTVPThread
    {
        tTVPWaveSoundBufferDecodePool* Pool;

    public:
        tTVPWaveSoundBufferDecodePoolWorker(tTVPWaveSoundBufferDecodePool* pool)
          : tTVPThread("TVPWaveSoundBufferDecodePool"),
            Pool(pool)
        {
            Resume();
        }

        ~tTVPWaveSoundBufferDecodePoolWorker()
        {
            Terminate();
            Resume();
            WaitFor();
        }

        void Execute() override
        {
            while (!GetTerminated())
                Pool->WorkerLoop();
        }
    };

    tTJSCriticalSection _cs;
    tTVPThreadEvent _wakeEvent;
    std::vector<tTVPWaveSoundBufferDecodePoolWorker*> _workers;
    std::vector<tTJSNI_WaveSoundBuffer*> _buffers;
    std::atomic_size_t _nextCheck{0};

public:
    tTVPWaveSoundBufferDecodePool()
    {
        int n =
            TVPNormalizeDecodeThreadCount(TVPDecodeThreadCount, TVPDecodeThreadCountExplicit);
        _workers.resize(n);
        for (int i = 0; i < n; i++)
            _workers[i] = new tTVPWaveSoundBufferDecodePoolWorker(this);
    }

    ~tTVPWaveSoundBufferDecodePool()
    {
        _wakeEvent.Set();
        for (auto* w : _workers)
            delete w;
    }

    void AddBuffer(tTJSNI_WaveSoundBuffer* buf)
    {
        tTJSCriticalSectionHolder holder(_cs);
        _buffers.push_back(buf);
    }

    void WaitForIdle(tTJSNI_WaveSoundBuffer* buf)
    {
        // Wait for any in-flight decode on this buffer to complete before the
        // owner can destroy its decoder, L2 buffer, or critical sections.
        while (buf->DecodeInProgress.load(std::memory_order_acquire))
            TVPSleepFor(1);
    }

    void DeactivateBuffer(tTJSNI_WaveSoundBuffer* buf)
    {
        {
            tTJSCriticalSectionHolder holder(_cs);
            buf->DecodeActive.store(false, std::memory_order_release);
        }

        WaitForIdle(buf);
    }

    void RemoveBuffer(tTJSNI_WaveSoundBuffer* buf)
    {
        {
            tTJSCriticalSectionHolder holder(_cs);
            buf->DecodeActive.store(false, std::memory_order_release);
            for (auto it = _buffers.begin(); it != _buffers.end(); ++it)
            {
                if (*it == buf)
                {
                    _buffers.erase(it);
                    break;
                }
            }
        }

        WaitForIdle(buf);
    }

    void Wake()
    {
        _wakeEvent.Set();
    }

private:
    void WorkerLoop()
    {
        tTJSNI_WaveSoundBuffer* target = nullptr;
        do
        {
            tTJSCriticalSectionHolder holder(_cs);
            size_t n = _buffers.size();
            if (n == 0)
                break;

            size_t start = _nextCheck.fetch_add(1, std::memory_order_relaxed) % n;
            for (size_t i = 0; i < n; i++)
            {
                size_t idx = (start + i) % n;
                auto* buf = _buffers[idx];
                if (buf->DecodeActive.load(std::memory_order_acquire))
                {
                    bool expected = false;
                    if (buf->DecodeInProgress.compare_exchange_strong(expected, true,
                                                                      std::memory_order_acq_rel))
                    {
                        target = buf;
                        break;
                    }
                }
            }
        } while (false);

        if (target)
        {
            bool filled = false;
            try
            {
                if (target->DecodeActive.load(std::memory_order_acquire))
                    filled = target->FillL2Buffer(false, true);
            }
            catch (...)
            {
                // Keep the worker alive; the regular fill path will surface
                // decode errors on the owning sound buffer.
            }
            target->DecodeInProgress.store(false, std::memory_order_release);
            if (!filled)
                _wakeEvent.WaitFor(2);
        }
        else
        {
            _wakeEvent.WaitFor(10);
        }
    }
};

static tTVPWaveSoundBufferDecodePool* TVPWaveSoundBufferDecodePool = nullptr;

void TVPInitWaveDecodeThread()
{
    if (!TVPWaveSoundBufferDecodePool)
        TVPWaveSoundBufferDecodePool = new tTVPWaveSoundBufferDecodePool();
}

void TVPUninitWaveDecodeThread()
{
    if (TVPWaveSoundBufferDecodePool)
    {
        delete TVPWaveSoundBufferDecodePool;
        TVPWaveSoundBufferDecodePool = nullptr;
    }
}

void TVPAddDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer)
{
    TVPInitWaveDecodeThread();
    TVPWaveSoundBufferDecodePool->AddBuffer(buffer);
}

void TVPDeactivateDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer)
{
    if (TVPWaveSoundBufferDecodePool)
        TVPWaveSoundBufferDecodePool->DeactivateBuffer(buffer);
}

void TVPRemoveDecodeSoundBuffer(tTJSNI_WaveSoundBuffer* buffer)
{
    if (TVPWaveSoundBufferDecodePool)
        TVPWaveSoundBufferDecodePool->RemoveBuffer(buffer);
}

void TVPWakeDecodeSoundBuffer()
{
    if (TVPWaveSoundBufferDecodePool)
        TVPWaveSoundBufferDecodePool->Wake();
}
