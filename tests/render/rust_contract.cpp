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
    return 0;
}
