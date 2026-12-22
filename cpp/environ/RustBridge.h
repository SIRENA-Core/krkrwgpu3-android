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
// pointers must be non-null. `start_engine`, `handle_event`, `tick` and
// `destroy` all run synchronously on the session owner thread. `destroy` runs
// exactly once on the owner thread after the outermost callback has exited
// (depth zero). Callbacks are unregistered before `destroy` is invoked and
// must never be called again after it; the old id then reports stale.
// `start_engine`, `handle_event` and `tick` return 0/1/2 (continue/success/
// failure); any other value is treated as failure. Callbacks must not unwind
// across this boundary. Callback arguments are borrowed for the duration of the
// call only.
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
// may be called from any thread: it only requests stop, clears queued events and
// wakes the owner; a non-owner call does not invoke `destroy` or unregister the
// session. The owner completes destruction on its next owner call (`start`,
// `owner_event`, `tick` or `quit`). `destroy` runs exactly once on the owner
// thread after the outermost callback exits, with callbacks unregistered first.
// Repeated quit calls and stale ids are ignored. After destruction an old id
// reports stale: post -> ERR_STALE, owner_event/tick -> FAILURE, stopping -> 1,
// pending_quit -> 0.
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
// Any thread may call; requests stop, clears queued events and wakes the owner.
void kr_session_quit(uint64_t session);
// Owner-only: installs (or clears with a null `wake`, ignoring `context`) the
// session wake callback. Stale/destroyed sessions return KR_SESSION_ERR_STALE,
// non-owner calls return KR_SESSION_ERR_OWNER and success returns KR_SESSION_OK.
// `wake` is invoked outside the session state lock after a successful post,
// when request_stop first enters stopping and when quit records the destroy
// request; it may re-enter queries/post but must not unwind. Destroy clears the
// waker before invoking the destroy callback, so it is never called afterwards.
// This does not change KR_SESSION_ABI_VERSION or any structure layout.
int32_t kr_session_set_waker(uint64_t session, void (*wake)(void*), void* context);

// Scheduler ABI v1. Shares session ids, owner checks and error codes with the
// session ABI; returns KR_SCHED_OK (0) or a negative KR_SESSION_ERR_* value.
// report_presented and next_wait_ms return a non-negative result on success.
#define KR_SCHED_ABI_VERSION 1u
#define KR_SCHED_OK 0

enum
{
    KR_SCHED_ENTER_TERMINATE = 1u << 0,
    KR_SCHED_ENTER_OUTPUT_FAILED = 1u << 1,
    KR_SCHED_ENTER_PRESENTING = 1u << 2,
    KR_SCHED_ENTER_BACKGROUND = 1u << 3,
    KR_SCHED_ENTER_GL_LOST = 1u << 4,
    KR_SCHED_ENTER_SIZE_INVALID = 1u << 5
};

enum
{
    KR_SCHED_ACTION_ADVANCE = 0,
    KR_SCHED_ACTION_WAIT = 1,
    KR_SCHED_ACTION_TERMINATE = 2,
    KR_SCHED_ACTION_FAIL = 3
};

enum
{
    KR_SCHED_REASON_NONE = 0,
    KR_SCHED_REASON_OUTPUT_FAILED = 1,
    KR_SCHED_REASON_TERMINATE = 2,
    KR_SCHED_REASON_PRESENTING = 3,
    KR_SCHED_REASON_BACKGROUND = 4,
    KR_SCHED_REASON_RETRY_WAIT = 5,
    KR_SCHED_REASON_GL_CONTEXT_LOST = 6,
    KR_SCHED_REASON_SIZE_INVALID = 7,
    KR_SCHED_REASON_ADVANCE = 8,
    KR_SCHED_REASON_KEEP_ALIVE_SKIP = 9,
    KR_SCHED_REASON_REQUESTED_PRESENT = 10,
    KR_SCHED_REASON_KEEP_ALIVE_PRESENT = 11,
    KR_SCHED_REASON_FIRST_PRESENT = 12,
    KR_SCHED_REASON_NO_WINDOW = 13,
    KR_SCHED_REASON_FATAL = 14,
    KR_SCHED_REASON_OCCLUDED = 15
};

// Every structure carries `size` = sizeof(struct). Fields are fixed-width and
// offsets are identical on 32-bit and 64-bit ABIs.
typedef struct KrSchedEnter
{
    uint32_t size;
    uint32_t flags;
    uint64_t now_ns;
} KrSchedEnter;

typedef struct KrSchedPlan
{
    uint32_t size;
    uint32_t action;
    uint32_t wait_ms;
    uint32_t request_present;
    uint32_t reason;
    uint32_t advance;
    uint64_t next_deadline_ns;
} KrSchedPlan;

typedef struct KrSchedPresentIn
{
    uint32_t size;
    uint32_t requested;
    uint32_t surface_ready;
    uint32_t reserved;
    uint64_t now_ns;
} KrSchedPresentIn;

typedef struct KrSchedPresentOut
{
    uint32_t size;
    uint32_t present;
    uint32_t wait_ms;
    uint32_t reason;
    uint64_t next_deadline_ns;
} KrSchedPresentOut;

typedef struct KrSchedRetryOut
{
    uint32_t size;
    uint32_t first_warning;
    uint32_t fail;
    uint32_t delay_ms;
    uint32_t attempts;
    uint32_t reserved;
    uint64_t next_deadline_ns;
} KrSchedRetryOut;

typedef struct KrSchedStats
{
    uint32_t size;
    uint32_t last_reason;
    uint32_t pending_wait_ms;
    uint32_t background;
    uint64_t rounds;
    uint64_t presents;
    uint64_t retry_attempts;
    uint64_t failed_presents;
    uint64_t advance_last_ns;
    uint64_t advance_total_ns;
    uint64_t advance_max_ns;
    uint64_t queue_delay_last_ns;
    uint64_t queue_delay_max_ns;
    uint64_t next_deadline_ns;
    uint64_t last_present_ns;
    uint32_t last_wait_ms;
    uint32_t reserved;
} KrSchedStats;

// All scheduler calls execute on the session owner thread and reject stale
// sessions, wrong owners, null pointers and mismatched `size` fields.
uint32_t kr_sched_abi_version(void);
int32_t kr_sched_enter(uint64_t session, const KrSchedEnter* input, KrSchedPlan* plan);
int32_t kr_sched_present(uint64_t session,
                         const KrSchedPresentIn* input,
                         KrSchedPresentOut* out);
int32_t kr_sched_note_generation(uint64_t session, uint64_t generation, uint64_t now_ns);
// Returns the number of failed present attempts recovered (>= 0) or an error.
int32_t kr_sched_report_presented(uint64_t session, uint64_t now_ns, uint64_t generation);
int32_t kr_sched_report_occluded(uint64_t session, uint64_t now_ns, uint64_t generation);
int32_t kr_sched_report_retry(uint64_t session, uint64_t now_ns, KrSchedRetryOut* out);
int32_t kr_sched_report_no_window(uint64_t session, uint64_t now_ns);
int32_t kr_sched_report_fatal(uint64_t session, uint64_t now_ns);
int32_t kr_sched_note_advance(uint64_t session, uint64_t duration_ns);
int32_t kr_sched_note_wait(uint64_t session, uint32_t wait_ms);
int32_t kr_sched_get_stats(uint64_t session, KrSchedStats* stats);
// Returns the bounded wait in milliseconds (>= 0, 0 when stopping) or an error.
int32_t kr_sched_next_wait_ms(uint64_t session);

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

static_assert(offsetof(KrSchedEnter, size) == 0u, "KrSchedEnter::size offset");
static_assert(offsetof(KrSchedEnter, flags) == 4u, "KrSchedEnter::flags offset");
static_assert(offsetof(KrSchedEnter, now_ns) == 8u, "KrSchedEnter::now_ns offset");
static_assert(sizeof(KrSchedEnter) == 16u, "KrSchedEnter size");

static_assert(offsetof(KrSchedPlan, size) == 0u, "KrSchedPlan::size offset");
static_assert(offsetof(KrSchedPlan, action) == 4u, "KrSchedPlan::action offset");
static_assert(offsetof(KrSchedPlan, wait_ms) == 8u, "KrSchedPlan::wait_ms offset");
static_assert(offsetof(KrSchedPlan, request_present) == 12u, "KrSchedPlan::request_present offset");
static_assert(offsetof(KrSchedPlan, reason) == 16u, "KrSchedPlan::reason offset");
static_assert(offsetof(KrSchedPlan, advance) == 20u, "KrSchedPlan::advance offset");
static_assert(offsetof(KrSchedPlan, next_deadline_ns) == 24u,
              "KrSchedPlan::next_deadline_ns offset");
static_assert(sizeof(KrSchedPlan) == 32u, "KrSchedPlan size");

static_assert(offsetof(KrSchedPresentIn, size) == 0u, "KrSchedPresentIn::size offset");
static_assert(offsetof(KrSchedPresentIn, requested) == 4u, "KrSchedPresentIn::requested offset");
static_assert(offsetof(KrSchedPresentIn, surface_ready) == 8u,
              "KrSchedPresentIn::surface_ready offset");
static_assert(offsetof(KrSchedPresentIn, reserved) == 12u, "KrSchedPresentIn::reserved offset");
static_assert(offsetof(KrSchedPresentIn, now_ns) == 16u, "KrSchedPresentIn::now_ns offset");
static_assert(sizeof(KrSchedPresentIn) == 24u, "KrSchedPresentIn size");

static_assert(offsetof(KrSchedPresentOut, size) == 0u, "KrSchedPresentOut::size offset");
static_assert(offsetof(KrSchedPresentOut, present) == 4u, "KrSchedPresentOut::present offset");
static_assert(offsetof(KrSchedPresentOut, wait_ms) == 8u, "KrSchedPresentOut::wait_ms offset");
static_assert(offsetof(KrSchedPresentOut, reason) == 12u, "KrSchedPresentOut::reason offset");
static_assert(offsetof(KrSchedPresentOut, next_deadline_ns) == 16u,
              "KrSchedPresentOut::next_deadline_ns offset");
static_assert(sizeof(KrSchedPresentOut) == 24u, "KrSchedPresentOut size");

static_assert(offsetof(KrSchedRetryOut, size) == 0u, "KrSchedRetryOut::size offset");
static_assert(offsetof(KrSchedRetryOut, first_warning) == 4u,
              "KrSchedRetryOut::first_warning offset");
static_assert(offsetof(KrSchedRetryOut, fail) == 8u, "KrSchedRetryOut::fail offset");
static_assert(offsetof(KrSchedRetryOut, delay_ms) == 12u, "KrSchedRetryOut::delay_ms offset");
static_assert(offsetof(KrSchedRetryOut, attempts) == 16u, "KrSchedRetryOut::attempts offset");
static_assert(offsetof(KrSchedRetryOut, reserved) == 20u, "KrSchedRetryOut::reserved offset");
static_assert(offsetof(KrSchedRetryOut, next_deadline_ns) == 24u,
              "KrSchedRetryOut::next_deadline_ns offset");
static_assert(sizeof(KrSchedRetryOut) == 32u, "KrSchedRetryOut size");

static_assert(offsetof(KrSchedStats, size) == 0u, "KrSchedStats::size offset");
static_assert(offsetof(KrSchedStats, last_reason) == 4u, "KrSchedStats::last_reason offset");
static_assert(offsetof(KrSchedStats, pending_wait_ms) == 8u,
              "KrSchedStats::pending_wait_ms offset");
static_assert(offsetof(KrSchedStats, background) == 12u, "KrSchedStats::background offset");
static_assert(offsetof(KrSchedStats, rounds) == 16u, "KrSchedStats::rounds offset");
static_assert(offsetof(KrSchedStats, presents) == 24u, "KrSchedStats::presents offset");
static_assert(offsetof(KrSchedStats, retry_attempts) == 32u,
              "KrSchedStats::retry_attempts offset");
static_assert(offsetof(KrSchedStats, failed_presents) == 40u,
              "KrSchedStats::failed_presents offset");
static_assert(offsetof(KrSchedStats, advance_last_ns) == 48u,
              "KrSchedStats::advance_last_ns offset");
static_assert(offsetof(KrSchedStats, advance_total_ns) == 56u,
              "KrSchedStats::advance_total_ns offset");
static_assert(offsetof(KrSchedStats, advance_max_ns) == 64u,
              "KrSchedStats::advance_max_ns offset");
static_assert(offsetof(KrSchedStats, queue_delay_last_ns) == 72u,
              "KrSchedStats::queue_delay_last_ns offset");
static_assert(offsetof(KrSchedStats, queue_delay_max_ns) == 80u,
              "KrSchedStats::queue_delay_max_ns offset");
static_assert(offsetof(KrSchedStats, next_deadline_ns) == 88u,
              "KrSchedStats::next_deadline_ns offset");
static_assert(offsetof(KrSchedStats, last_present_ns) == 96u,
              "KrSchedStats::last_present_ns offset");
static_assert(offsetof(KrSchedStats, last_wait_ms) == 104u, "KrSchedStats::last_wait_ms offset");
static_assert(offsetof(KrSchedStats, reserved) == 108u, "KrSchedStats::reserved offset");
static_assert(sizeof(KrSchedStats) == 112u, "KrSchedStats size");
#endif
