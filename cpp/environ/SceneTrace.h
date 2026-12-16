#pragma once

#ifdef KR_SCENE_TRACE
#include <android/log.h>
#include <chrono>
#include <cstdint>
#include <ctime>

namespace kr_scene
{
using Clock = std::chrono::steady_clock;
using Ns = std::chrono::nanoseconds;
struct Counter
{
    int64_t wall = 0;
    int64_t cpu = 0;
    unsigned calls = 0;
};

struct Period
{
    Clock::time_point start = Clock::now();
    Counter run, compose, upload, mirror, begin, draw, present;
    int64_t mirrorBytes = 0;
};
inline thread_local Period stats;

inline int64_t ThreadTime()
{
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

struct Timer
{
    Counter& counter;
    Clock::time_point start = Clock::now();
    int64_t cpu = ThreadTime();

    ~Timer()
    {
        counter.cpu += ThreadTime() - cpu;
        counter.wall += std::chrono::duration_cast<Ns>(Clock::now() - start).count();
        ++counter.calls;
    }
};

// Inclusive totals. Run contains compose and upload, upload contains mirror.
// This trace is for the single non-modal SDLThread test workload only.
inline void Flush()
{
    auto& s = stats;
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - s.start);
    if (us.count() < 1000000)
        return;
    __android_log_print(ANDROID_LOG_INFO, "KRScene",
                        "us=%lld frames=%u run=%lld compose=%lld cpu=%lld updates=%u "
                        "upload=%lld mirror=%lld bytes=%lld begin=%lld draw=%lld present=%lld",
                        (long long)us.count(), s.present.calls, (long long)s.run.wall / 1000,
                        (long long)s.compose.wall / 1000, (long long)s.compose.cpu / 1000,
                        s.upload.calls, (long long)s.upload.wall / 1000,
                        (long long)s.mirror.wall / 1000, (long long)s.mirrorBytes,
                        (long long)s.begin.wall / 1000, (long long)s.draw.wall / 1000,
                        (long long)s.present.wall / 1000);
    s = Period{};
}
} // namespace kr_scene

#define KR_SCENE_TIME(field, call) \
    ([&]() { kr_scene::Timer timer{kr_scene::stats.field}; return (call); }())
#else
#define KR_SCENE_TIME(field, call) (call)
#endif
