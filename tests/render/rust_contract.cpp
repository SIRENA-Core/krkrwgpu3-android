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
#include <cstdio>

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
    return 0;
}
