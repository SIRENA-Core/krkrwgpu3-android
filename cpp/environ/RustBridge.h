#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KR_RUST_ABI_VERSION 1u

enum { KR_START = 1, KR_EVENT, KR_TICK, KR_DESTROY };
typedef int32_t (*KrStep)(void*);
int32_t kr_rust_dispatch(uint32_t version, uint32_t phase, void* context, KrStep drain, KrStep run);

// Callback is borrowed for this call only. Never unwind across this boundary.
typedef uint32_t (*KrRustCallback)(uint32_t);
uint32_t kr_rust_version(void);
int32_t kr_rust_probe(uint32_t version, uint32_t value, KrRustCallback callback);

// Session ABI v2. Independent from KR_RUST_ABI_VERSION and the presenter krwg ABI.
#define KR_SESSION_ABI_VERSION 2u

enum
{
    KR_SESSION_CONTINUE = 0,
    KR_SESSION_SUCCESS = 1,
    KR_SESSION_FAILURE = 2
};

enum
{
    KR_SESSION_OK = 0,
    KR_SESSION_ERR_VERSION = -1,
    KR_SESSION_ERR_INVALID = -2,
    KR_SESSION_ERR_STALE = -3,
    KR_SESSION_ERR_STOPPING = -4,
    KR_SESSION_ERR_OWNER = -5
};

// Owned-by-caller event passed across the ABI. `size` must equal
// sizeof(KrEngineEvent). `text` is borrowed only for the duration of the call;
// Rust copies `text_len` bytes before returning from post/owner_event, so the
// caller may free or mutate the buffer immediately afterwards. A null `text`
// with `text_len == 0` is valid; text has no UTF-8 or NUL-termination
// requirement and is limited to 1 MiB. `reserved` must be zero.
typedef struct KrEngineEvent
{
    uint32_t size;
    uint32_t type;
    uint64_t timestamp_ns;
    uint32_t device_id;
    uint32_t pointer_id;
    uint32_t phase;
    uint32_t space;
    float x;
    float y;
    int32_t logical_w;
    int32_t logical_h;
    int32_t pixels_w;
    int32_t pixels_h;
    int32_t keycode;
    int32_t scancode;
    int32_t mod;
    const char* text;
    uint32_t text_len;
    uint32_t reserved;
} KrEngineEvent;

// Session callbacks. `size` must equal sizeof(KrSessionCallbacks) and
// `version` must equal KR_SESSION_ABI_VERSION. `context` and all four function
// pointers must be non-null. Callbacks run synchronously on the session owner
// thread except `destroy`, which may run on the thread that requested quit.
// `start_engine`, `handle_event` and `tick` return 0/1/2 (continue/success/
// failure); any other value is treated as failure. Callbacks must not unwind
// across this boundary. They are unregistered before `destroy` is invoked and
// must never be called again after it. Callback arguments are borrowed for the
// duration of the call only.
typedef struct KrSessionCallbacks
{
    uint32_t size;
    uint32_t version;
    void* context;
    int32_t (*start_engine)(void*, int, char* const*);
    int32_t (*handle_event)(void*, const KrEngineEvent*);
    int32_t (*tick)(void*);
    void (*destroy)(void*);
} KrSessionCallbacks;

// One session per process, including failed starts. `kr_session_create` returns
// 0 for invalid arguments or when the process slot is already claimed. A
// non-zero id carries the session generation. `start`, `owner_event` and `tick`
// must be called on the owner thread and return 0/1/2 (failure on wrong owner
// or stale id). `post` and `request_stop` may be called from any thread. `quit`
// stops the session, clears queued events, unregisters callbacks and invokes
// `destroy` exactly once after nested callbacks unwind; repeated calls ignore
// stale ids. After destruction an old id reports stale: post -> ERR_STALE,
// owner_event/tick -> FAILURE, stopping -> 1, pending_quit -> 0.
uint32_t kr_session_abi_version(void);
uint64_t kr_session_create(uint32_t version, const KrSessionCallbacks* callbacks);
int32_t kr_session_is_owner(uint64_t session);
int32_t kr_session_start(uint64_t session, int argc, char* const* argv);
int32_t kr_session_post(uint64_t session, const KrEngineEvent* event);
int32_t kr_session_owner_event(uint64_t session, const KrEngineEvent* event);
int32_t kr_session_tick(uint64_t session);
int32_t kr_session_request_stop(uint64_t session);
int32_t kr_session_stopping(uint64_t session);
int32_t kr_session_pending_quit(uint64_t session);
void kr_session_quit(uint64_t session);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
// Layout shared with rust/src/event.rs and rust/src/ffi.rs. Rust only targets
// 64-bit Android; the 32-bit formulas keep the compatibility ABI buildable.
static_assert(offsetof(KrEngineEvent, size) == 0u, "KrEngineEvent::size offset");
static_assert(offsetof(KrEngineEvent, type) == 4u, "KrEngineEvent::type offset");
static_assert(offsetof(KrEngineEvent, timestamp_ns) == 8u, "KrEngineEvent::timestamp_ns offset");
static_assert(offsetof(KrEngineEvent, device_id) == 16u, "KrEngineEvent::device_id offset");
static_assert(offsetof(KrEngineEvent, pointer_id) == 20u, "KrEngineEvent::pointer_id offset");
static_assert(offsetof(KrEngineEvent, phase) == 24u, "KrEngineEvent::phase offset");
static_assert(offsetof(KrEngineEvent, space) == 28u, "KrEngineEvent::space offset");
static_assert(offsetof(KrEngineEvent, x) == 32u, "KrEngineEvent::x offset");
static_assert(offsetof(KrEngineEvent, y) == 36u, "KrEngineEvent::y offset");
static_assert(offsetof(KrEngineEvent, logical_w) == 40u, "KrEngineEvent::logical_w offset");
static_assert(offsetof(KrEngineEvent, logical_h) == 44u, "KrEngineEvent::logical_h offset");
static_assert(offsetof(KrEngineEvent, pixels_w) == 48u, "KrEngineEvent::pixels_w offset");
static_assert(offsetof(KrEngineEvent, pixels_h) == 52u, "KrEngineEvent::pixels_h offset");
static_assert(offsetof(KrEngineEvent, keycode) == 56u, "KrEngineEvent::keycode offset");
static_assert(offsetof(KrEngineEvent, scancode) == 60u, "KrEngineEvent::scancode offset");
static_assert(offsetof(KrEngineEvent, mod) == 64u, "KrEngineEvent::mod offset");
static_assert(offsetof(KrEngineEvent, text) == (sizeof(void*) == 8u ? 72u : 68u),
              "KrEngineEvent::text offset");
static_assert(offsetof(KrEngineEvent, text_len) == (sizeof(void*) == 8u ? 80u : 72u),
              "KrEngineEvent::text_len offset");
static_assert(offsetof(KrEngineEvent, reserved) == (sizeof(void*) == 8u ? 84u : 76u),
              "KrEngineEvent::reserved offset");
static_assert(sizeof(KrEngineEvent) == (sizeof(void*) == 8u ? 88u : 80u), "KrEngineEvent size");

static_assert(offsetof(KrSessionCallbacks, size) == 0u, "KrSessionCallbacks::size offset");
static_assert(offsetof(KrSessionCallbacks, version) == 4u, "KrSessionCallbacks::version offset");
static_assert(offsetof(KrSessionCallbacks, context) == 8u, "KrSessionCallbacks::context offset");
static_assert(offsetof(KrSessionCallbacks, start_engine) == (sizeof(void*) == 8u ? 16u : 12u),
              "KrSessionCallbacks::start_engine offset");
static_assert(offsetof(KrSessionCallbacks, handle_event) == (sizeof(void*) == 8u ? 24u : 16u),
              "KrSessionCallbacks::handle_event offset");
static_assert(offsetof(KrSessionCallbacks, tick) == (sizeof(void*) == 8u ? 32u : 20u),
              "KrSessionCallbacks::tick offset");
static_assert(offsetof(KrSessionCallbacks, destroy) == (sizeof(void*) == 8u ? 40u : 24u),
              "KrSessionCallbacks::destroy offset");
static_assert(sizeof(KrSessionCallbacks) == (sizeof(void*) == 8u ? 48u : 28u),
              "KrSessionCallbacks size");
#endif
