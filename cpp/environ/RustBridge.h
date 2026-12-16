#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KR_RUST_ABI_VERSION 1u

// Callback is borrowed for this call only. Never unwind across this boundary.
typedef uint32_t (*KrRustCallback)(uint32_t);
uint32_t kr_rust_version(void);
int32_t kr_rust_probe(uint32_t version, uint32_t value, KrRustCallback callback);

#ifdef __cplusplus
}
#endif
