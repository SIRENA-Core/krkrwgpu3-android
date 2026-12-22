//! Global session registry and the `kr_session_*` C ABI.
//!
//! The registry mutex only protects lookup/insert/remove. Every call clones the
//! session `Arc` and releases the registry lock before invoking session methods
//! or user callbacks, so re-entrant FFI calls from callbacks cannot deadlock.

use std::ffi::{c_char, c_void};
use std::mem::size_of;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread;

use crate::clock::{Clock, SystemClock};
use crate::event::KrEngineEvent;
use crate::scheduler::FLAG_MASK;
use crate::session::{
    CONTINUE, ERR_INVALID, ERR_STALE, ERR_STOPPING, FAILURE, Session, WakeFn,
};

pub const SESSION_ABI_VERSION: u32 = 2;
#[cfg_attr(not(test), allow(dead_code))]
pub const SESSION_ERR_VERSION: i32 = -1;
pub const SESSION_OK: i32 = 0;
pub const SESSION_ERR_INVALID: i32 = ERR_INVALID;
pub const SESSION_ERR_STALE: i32 = ERR_STALE;
#[cfg_attr(not(test), allow(dead_code))]
pub const SESSION_ERR_STOPPING: i32 = ERR_STOPPING;
#[cfg_attr(not(test), allow(dead_code))]
pub const SESSION_ERR_OWNER: i32 = crate::session::ERR_OWNER;

/// Independent scheduler ABI version, sharing session ids and error codes.
pub const SCHED_ABI_VERSION: u32 = 1;

/// Scheduler ABI structures. Field order and sizes must match RustBridge.h.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrSchedEnter {
    pub size: u32,
    pub flags: u32,
    pub now_ns: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrSchedPlan {
    pub size: u32,
    pub action: u32,
    pub wait_ms: u32,
    pub request_present: u32,
    pub reason: u32,
    pub advance: u32,
    pub next_deadline_ns: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrSchedPresentIn {
    pub size: u32,
    pub requested: u32,
    pub surface_ready: u32,
    pub reserved: u32,
    pub now_ns: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrSchedPresentOut {
    pub size: u32,
    pub present: u32,
    pub wait_ms: u32,
    pub reason: u32,
    pub next_deadline_ns: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrSchedRetryOut {
    pub size: u32,
    pub first_warning: u32,
    pub fail: u32,
    pub delay_ms: u32,
    pub attempts: u32,
    pub reserved: u32,
    pub next_deadline_ns: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrSchedStats {
    pub size: u32,
    pub last_reason: u32,
    pub pending_wait_ms: u32,
    pub background: u32,
    pub rounds: u64,
    pub presents: u64,
    pub retry_attempts: u64,
    pub failed_presents: u64,
    pub advance_last_ns: u64,
    pub advance_total_ns: u64,
    pub advance_max_ns: u64,
    pub queue_delay_last_ns: u64,
    pub queue_delay_max_ns: u64,
    pub next_deadline_ns: u64,
    pub last_present_ns: u64,
    pub last_wait_ms: u32,
    pub reserved: u32,
}

pub type RawStartEngineFn = unsafe extern "C" fn(*mut c_void, i32, *const *mut c_char) -> i32;
pub type RawHandleEventFn = unsafe extern "C" fn(*mut c_void, *const KrEngineEvent) -> i32;
pub type RawTickFn = unsafe extern "C" fn(*mut c_void) -> i32;
pub type RawDestroyFn = unsafe extern "C" fn(*mut c_void);

/// C ABI callback table. `size` and `version` must match the running ABI.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrSessionCallbacks {
    pub size: u32,
    pub version: u32,
    pub context: *mut c_void,
    pub start_engine: Option<RawStartEngineFn>,
    pub handle_event: Option<RawHandleEventFn>,
    pub tick: Option<RawTickFn>,
    pub destroy: Option<RawDestroyFn>,
}

/// One process-wide claim flag plus the active session. Kept instantiable so
/// tests can exercise generation/stale semantics without shared state.
pub struct Registry {
    claimed: bool,
    active: Option<Arc<Session>>,
}

impl Registry {
    pub const fn new() -> Self {
        Self {
            claimed: false,
            active: None,
        }
    }

    /// Claim the process slot and create the single session. Rejects with
    /// `None` once claimed, including after a failed start or destroyed session.
    pub fn create(
        &mut self,
        clock: Arc<dyn Clock>,
        callbacks: crate::session::EngineCallbacks,
    ) -> Option<Arc<Session>> {
        if self.claimed {
            return None;
        }
        self.claimed = true;
        let id = allocate_session_id();
        let session = Arc::new(Session::new(
            id,
            thread::current().id(),
            clock,
            callbacks,
        ));
        self.active = Some(session.clone());
        Some(session)
    }

    /// Look up an active, non-destroyed session. A destroyed session is removed
    /// and reported stale; lookups never hold the registry lock while calling
    /// session code.
    pub fn lookup(&mut self, id: u64) -> Option<Arc<Session>> {
        let session = match self.active.as_ref() {
            Some(session) if session.id() == id => session.clone(),
            _ => return None,
        };
        if session.is_destroyed() {
            self.active = None;
            return None;
        }
        Some(session)
    }

    pub fn remove_if_destroyed(&mut self, id: u64) {
        let remove = match self.active.as_ref() {
            Some(session) => session.id() == id && session.is_destroyed(),
            None => false,
        };
        if remove {
            self.active = None;
        }
    }

    #[cfg(test)]
    pub fn is_claimed(&self) -> bool {
        self.claimed
    }
}

static NEXT_SESSION_ID: AtomicU64 = AtomicU64::new(0);

fn allocate_session_id() -> u64 {
    let counter = NEXT_SESSION_ID.fetch_add(1, Ordering::Relaxed);
    let sequence = ((counter & 0xffff_ffff) + 1) & 0xffff_ffff;
    let generation = (counter >> 32) + 1;
    (generation << 32) | sequence
}

static REGISTRY: Mutex<Registry> = Mutex::new(Registry::new());

fn lock_registry() -> MutexGuard<'static, Registry> {
    REGISTRY
        .lock()
        .unwrap_or_else(|poison| poison.into_inner())
}

fn lookup_session(id: u64) -> Option<Arc<Session>> {
    let mut registry = lock_registry();
    registry.lookup(id)
}

fn cleanup_session(id: u64) {
    let mut registry = lock_registry();
    registry.remove_if_destroyed(id);
}

fn cleanup_if_destroyed(id: u64, session: &Session) {
    if session.is_destroyed() {
        cleanup_session(id);
    }
}

fn validate_result(code: i32) -> i32 {
    if (CONTINUE..=FAILURE).contains(&code) {
        code
    } else {
        FAILURE
    }
}

fn convert_callbacks(raw: &KrSessionCallbacks) -> Option<crate::session::EngineCallbacks> {
    if raw.version != SESSION_ABI_VERSION || raw.context.is_null() {
        return None;
    }
    let (Some(start_engine), Some(handle_event), Some(tick), Some(destroy)) =
        (raw.start_engine, raw.handle_event, raw.tick, raw.destroy)
    else {
        return None;
    };
    Some(crate::session::EngineCallbacks {
        context: raw.context,
        start_engine,
        handle_event,
        tick,
        destroy,
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_abi_version() -> u32 {
    SESSION_ABI_VERSION
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_create(
    version: u32,
    callbacks: *const KrSessionCallbacks,
) -> u64 {
    if version != SESSION_ABI_VERSION || callbacks.is_null() {
        return 0;
    }
    // SAFETY: callers provide a valid callback table pointer. Check the size
    // field before reading any of the other fields.
    let size = unsafe { (*callbacks).size };
    if size != size_of::<KrSessionCallbacks>() as u32 {
        return 0;
    }
    let raw = unsafe { &*callbacks };
    let Some(callbacks) = convert_callbacks(raw) else {
        return 0;
    };
    let session = {
        let mut registry = lock_registry();
        registry.create(Arc::new(SystemClock::new()), callbacks)
    };
    match session {
        Some(session) => session.id(),
        None => 0,
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_is_owner(session: u64) -> i32 {
    match lookup_session(session) {
        Some(state) => i32::from(state.is_owner()),
        None => 0,
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_start(
    session: u64,
    argc: i32,
    argv: *const *mut c_char,
) -> i32 {
    let Some(state) = lookup_session(session) else {
        return FAILURE;
    };
    if !state.is_owner() {
        return FAILURE;
    }
    let code = validate_result(state.start(argc, argv));
    cleanup_if_destroyed(session, &state);
    code
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_post(session: u64, event: *const KrEngineEvent) -> i32 {
    if event.is_null() {
        return SESSION_ERR_INVALID;
    }
    let Some(state) = lookup_session(session) else {
        return SESSION_ERR_STALE;
    };
    let code = state.post(unsafe { &*event });
    cleanup_if_destroyed(session, &state);
    code
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_owner_event(session: u64, event: *const KrEngineEvent) -> i32 {
    if event.is_null() {
        return FAILURE;
    }
    let Some(state) = lookup_session(session) else {
        return FAILURE;
    };
    if !state.is_owner() {
        return FAILURE;
    }
    let code = validate_result(state.owner_event(unsafe { &*event }));
    cleanup_if_destroyed(session, &state);
    code
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_tick(session: u64) -> i32 {
    let Some(state) = lookup_session(session) else {
        return FAILURE;
    };
    if !state.is_owner() {
        return FAILURE;
    }
    let code = validate_result(state.tick());
    cleanup_if_destroyed(session, &state);
    code
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_request_stop(session: u64) -> i32 {
    let Some(state) = lookup_session(session) else {
        return SESSION_ERR_STALE;
    };
    if state.is_destroyed() {
        cleanup_session(session);
        return SESSION_ERR_STALE;
    }
    state.request_stop();
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_stopping(session: u64) -> i32 {
    match lookup_session(session) {
        Some(state) => i32::from(state.stopping()),
        None => 1,
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_pending_quit(session: u64) -> i32 {
    match lookup_session(session) {
        Some(state) => state.pending_quit() as i32,
        None => 0,
    }
}

/// Any thread may request termination. `destroy` only runs on the owner
/// thread, so a non-owner call leaves the session registered until the owner
/// completes destruction through a later owner call or its own quit.
#[unsafe(no_mangle)]
pub extern "C" fn kr_session_quit(session: u64) {
    let Some(state) = lookup_session(session) else {
        return;
    };
    state.quit();
    cleanup_if_destroyed(session, &state);
}

/// Owner-only wake callback registration. A null `waker` clears the callback;
/// `context` is passed through unchanged. Stale/destroyed sessions report
/// `SESSION_ERR_STALE`, non-owner calls `SESSION_ERR_OWNER` and success
/// `SESSION_OK`.
#[unsafe(no_mangle)]
pub extern "C" fn kr_session_set_waker(
    session: u64,
    waker: Option<WakeFn>,
    context: *mut c_void,
) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    let code = state.set_waker(waker, context);
    cleanup_if_destroyed(session, &state);
    if code == crate::session::SUCCESS {
        SESSION_OK
    } else {
        SESSION_ERR_STALE
    }
}

fn lookup_owner_session(session: u64) -> Result<Arc<Session>, i32> {
    let Some(state) = lookup_session(session) else {
        return Err(SESSION_ERR_STALE);
    };
    if state.is_destroyed() {
        cleanup_session(session);
        return Err(SESSION_ERR_STALE);
    }
    if !state.is_owner() {
        return Err(SESSION_ERR_OWNER);
    }
    Ok(state)
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_abi_version() -> u32 {
    SCHED_ABI_VERSION
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_enter(
    session: u64,
    input: *const KrSchedEnter,
    plan: *mut KrSchedPlan,
) -> i32 {
    if input.is_null() || plan.is_null() {
        return SESSION_ERR_INVALID;
    }
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    let input = unsafe { &*input };
    let plan = unsafe { &mut *plan };
    if input.size != size_of::<KrSchedEnter>() as u32
        || plan.size != size_of::<KrSchedPlan>() as u32
        || (input.flags & !FLAG_MASK) != 0
    {
        return SESSION_ERR_INVALID;
    }
    let result = state.with_scheduler(|scheduler| scheduler.plan_enter(input.now_ns, input.flags));
    plan.action = result.action as u32;
    plan.wait_ms = result.wait_ms;
    plan.request_present = u32::from(result.request_present);
    plan.reason = result.reason as u32;
    plan.advance = u32::from(result.advance);
    plan.next_deadline_ns = result.next_deadline_ns;
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_present(
    session: u64,
    input: *const KrSchedPresentIn,
    out: *mut KrSchedPresentOut,
) -> i32 {
    if input.is_null() || out.is_null() {
        return SESSION_ERR_INVALID;
    }
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    let input = unsafe { &*input };
    let out = unsafe { &mut *out };
    if input.size != size_of::<KrSchedPresentIn>() as u32
        || out.size != size_of::<KrSchedPresentOut>() as u32
        || input.reserved != 0
        || input.requested > 1
        || input.surface_ready > 1
    {
        return SESSION_ERR_INVALID;
    }
    let result = state.with_scheduler(|scheduler| {
        scheduler.plan_present(input.now_ns, input.requested != 0, input.surface_ready != 0)
    });
    out.present = u32::from(result.present);
    out.wait_ms = result.wait_ms;
    out.reason = result.reason as u32;
    out.next_deadline_ns = result.next_deadline_ns;
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_note_generation(session: u64, generation: u64, now_ns: u64) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    state.with_scheduler(|scheduler| scheduler.note_generation(generation, now_ns));
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_report_presented(session: u64, now_ns: u64, generation: u64) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    state.with_scheduler(|scheduler| scheduler.report_presented(now_ns, generation)) as i32
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_report_occluded(session: u64, now_ns: u64, generation: u64) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    state.with_scheduler(|scheduler| scheduler.report_occluded(now_ns, generation));
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_report_retry(
    session: u64,
    now_ns: u64,
    out: *mut KrSchedRetryOut,
) -> i32 {
    if out.is_null() {
        return SESSION_ERR_INVALID;
    }
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    let out = unsafe { &mut *out };
    if out.size != size_of::<KrSchedRetryOut>() as u32 {
        return SESSION_ERR_INVALID;
    }
    let result = state.with_scheduler(|scheduler| scheduler.report_retry(now_ns));
    out.first_warning = u32::from(result.first_warning);
    out.fail = u32::from(result.fail);
    out.delay_ms = result.delay_ms;
    out.attempts = result.attempts;
    out.reserved = 0;
    out.next_deadline_ns = result.next_deadline_ns;
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_report_no_window(session: u64, now_ns: u64) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    state.with_scheduler(|scheduler| scheduler.report_no_window(now_ns));
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_report_fatal(session: u64, now_ns: u64) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    state.with_scheduler(|scheduler| scheduler.report_fatal(now_ns));
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_note_advance(session: u64, duration_ns: u64) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    state.with_scheduler(|scheduler| scheduler.note_advance(duration_ns));
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_note_wait(session: u64, wait_ms: u32) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    state.with_scheduler(|scheduler| scheduler.note_external_wait(wait_ms));
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_get_stats(session: u64, stats: *mut KrSchedStats) -> i32 {
    if stats.is_null() {
        return SESSION_ERR_INVALID;
    }
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    let stats = unsafe { &mut *stats };
    if stats.size != size_of::<KrSchedStats>() as u32 {
        return SESSION_ERR_INVALID;
    }
    let data = state.with_scheduler(|scheduler| scheduler.stats());
    stats.last_reason = data.last_reason;
    stats.pending_wait_ms = data.pending_wait_ms;
    stats.background = u32::from(data.background);
    stats.rounds = data.rounds;
    stats.presents = data.presents;
    stats.retry_attempts = data.retry_attempts;
    stats.failed_presents = data.failed_presents;
    stats.advance_last_ns = data.advance_last_ns;
    stats.advance_total_ns = data.advance_total_ns;
    stats.advance_max_ns = data.advance_max_ns;
    stats.queue_delay_last_ns = data.queue_delay_last_ns;
    stats.queue_delay_max_ns = data.queue_delay_max_ns;
    stats.next_deadline_ns = data.next_deadline_ns;
    stats.last_present_ns = data.last_present_ns;
    stats.last_wait_ms = data.last_wait_ms;
    stats.reserved = 0;
    SESSION_OK
}

#[unsafe(no_mangle)]
pub extern "C" fn kr_sched_next_wait_ms(session: u64) -> i32 {
    let state = match lookup_owner_session(session) {
        Ok(state) => state,
        Err(code) => return code,
    };
    state.next_wait_ms()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::clock::ManualClock;
    use crate::event::{EngineEvent, EventType};
    use crate::session::SUCCESS;
    use std::mem::{offset_of, size_of};
    use std::sync::Weak;
    use std::sync::atomic::AtomicU32;

    struct FfiCtx {
        session: Mutex<Option<Weak<Session>>>,
        create_thread: Mutex<Option<thread::ThreadId>>,
        destroy_thread: Mutex<Option<thread::ThreadId>>,
        handle_calls: AtomicU32,
        tick_calls: AtomicU32,
        destroy_calls: AtomicU32,
        wake_calls: AtomicU32,
        last_text: Mutex<Vec<u8>>,
        handle_kinds: Mutex<Vec<u32>>,
        post_in_destroy: Mutex<Option<i32>>,
        tick_in_destroy: Mutex<Option<i32>>,
        stopping_in_destroy: Mutex<Option<i32>>,
        pending_in_destroy: Mutex<Option<u32>>,
    }

    impl FfiCtx {
        fn new() -> Self {
            Self {
                session: Mutex::new(None),
                create_thread: Mutex::new(None),
                destroy_thread: Mutex::new(None),
                handle_calls: AtomicU32::new(0),
                tick_calls: AtomicU32::new(0),
                destroy_calls: AtomicU32::new(0),
                wake_calls: AtomicU32::new(0),
                last_text: Mutex::new(Vec::new()),
                handle_kinds: Mutex::new(Vec::new()),
                post_in_destroy: Mutex::new(None),
                tick_in_destroy: Mutex::new(None),
                stopping_in_destroy: Mutex::new(None),
                pending_in_destroy: Mutex::new(None),
            }
        }

        fn session(&self) -> Option<Arc<Session>> {
            self.session
                .lock()
                .unwrap()
                .as_ref()
                .and_then(Weak::upgrade)
        }

        fn create_thread(&self) -> Option<thread::ThreadId> {
            *self.create_thread.lock().unwrap()
        }

        fn destroy_thread(&self) -> Option<thread::ThreadId> {
            *self.destroy_thread.lock().unwrap()
        }
    }

    unsafe extern "C" fn test_start(
        _context: *mut c_void,
        _argc: i32,
        _argv: *const *mut c_char,
    ) -> i32 {
        CONTINUE
    }

    unsafe extern "C" fn test_handle(context: *mut c_void, raw: *const KrEngineEvent) -> i32 {
        let ctx = unsafe { &*(context as *const FfiCtx) };
        ctx.handle_calls.fetch_add(1, Ordering::SeqCst);
        let event = unsafe { EngineEvent::from_raw(&*raw) }.expect("valid raw");
        ctx.handle_kinds.lock().unwrap().push(event.r#type as u32);
        *ctx.last_text.lock().unwrap() = event.text;
        CONTINUE
    }

    extern "C" fn test_wake(context: *mut c_void) {
        let ctx = unsafe { &*(context as *const FfiCtx) };
        ctx.wake_calls.fetch_add(1, Ordering::SeqCst);
    }

    unsafe extern "C" fn test_tick(context: *mut c_void) -> i32 {
        let ctx = unsafe { &*(context as *const FfiCtx) };
        ctx.tick_calls.fetch_add(1, Ordering::SeqCst);
        CONTINUE
    }

    unsafe extern "C" fn test_destroy(context: *mut c_void) {
        let ctx = unsafe { &*(context as *const FfiCtx) };
        ctx.destroy_calls.fetch_add(1, Ordering::SeqCst);
        *ctx.destroy_thread.lock().unwrap() = Some(thread::current().id());
        if let Some(session) = ctx.session() {
            let mut raw = EngineEvent::new(EventType::PointerMove);
            raw.x = 9.0;
            let post = raw.with_raw(|raw| session.post(raw));
            *ctx.post_in_destroy.lock().unwrap() = Some(post);
            *ctx.tick_in_destroy.lock().unwrap() = Some(session.tick());
            *ctx.stopping_in_destroy.lock().unwrap() = Some(i32::from(session.stopping()));
            *ctx.pending_in_destroy.lock().unwrap() = Some(session.pending_quit());
        }
    }

    fn callbacks_for(ctx: &Arc<FfiCtx>) -> crate::session::EngineCallbacks {
        crate::session::EngineCallbacks {
            context: Arc::as_ptr(ctx) as *mut c_void,
            start_engine: test_start,
            handle_event: test_handle,
            tick: test_tick,
            destroy: test_destroy,
        }
    }

    fn raw_callbacks(ctx: &Arc<FfiCtx>) -> KrSessionCallbacks {
        KrSessionCallbacks {
            size: size_of::<KrSessionCallbacks>() as u32,
            version: SESSION_ABI_VERSION,
            context: Arc::as_ptr(ctx) as *mut c_void,
            start_engine: Some(test_start),
            handle_event: Some(test_handle),
            tick: Some(test_tick),
            destroy: Some(test_destroy),
        }
    }

    fn new_sched_plan() -> KrSchedPlan {
        KrSchedPlan {
            size: size_of::<KrSchedPlan>() as u32,
            action: 0,
            wait_ms: 0,
            request_present: 0,
            reason: 0,
            advance: 0,
            next_deadline_ns: 0,
        }
    }

    fn new_sched_present_in(requested: u32, surface_ready: u32, now_ns: u64) -> KrSchedPresentIn {
        KrSchedPresentIn {
            size: size_of::<KrSchedPresentIn>() as u32,
            requested,
            surface_ready,
            reserved: 0,
            now_ns,
        }
    }

    fn new_sched_present_out() -> KrSchedPresentOut {
        KrSchedPresentOut {
            size: size_of::<KrSchedPresentOut>() as u32,
            present: 0,
            wait_ms: 0,
            reason: 0,
            next_deadline_ns: 0,
        }
    }

    fn new_sched_retry_out() -> KrSchedRetryOut {
        KrSchedRetryOut {
            size: size_of::<KrSchedRetryOut>() as u32,
            first_warning: 0,
            fail: 0,
            delay_ms: 0,
            attempts: 0,
            reserved: 0,
            next_deadline_ns: 0,
        }
    }

    fn new_sched_stats() -> KrSchedStats {
        KrSchedStats {
            size: size_of::<KrSchedStats>() as u32,
            last_reason: 0,
            pending_wait_ms: 0,
            background: 0,
            rounds: 0,
            presents: 0,
            retry_attempts: 0,
            failed_presents: 0,
            advance_last_ns: 0,
            advance_total_ns: 0,
            advance_max_ns: 0,
            queue_delay_last_ns: 0,
            queue_delay_max_ns: 0,
            next_deadline_ns: 0,
            last_present_ns: 0,
            last_wait_ms: 0,
            reserved: 0,
        }
    }

    #[cfg(target_pointer_width = "64")]
    #[test]
    fn callbacks_layout_matches_cpp() {
        assert_eq!(size_of::<KrSessionCallbacks>(), 48);
        assert_eq!(offset_of!(KrSessionCallbacks, size), 0);
        assert_eq!(offset_of!(KrSessionCallbacks, version), 4);
        assert_eq!(offset_of!(KrSessionCallbacks, context), 8);
        assert_eq!(offset_of!(KrSessionCallbacks, start_engine), 16);
        assert_eq!(offset_of!(KrSessionCallbacks, handle_event), 24);
        assert_eq!(offset_of!(KrSessionCallbacks, tick), 32);
        assert_eq!(offset_of!(KrSessionCallbacks, destroy), 40);
    }

    #[test]
    fn scheduler_layout_matches_cpp() {
        assert_eq!(size_of::<KrSchedEnter>(), 16);
        assert_eq!(offset_of!(KrSchedEnter, size), 0);
        assert_eq!(offset_of!(KrSchedEnter, flags), 4);
        assert_eq!(offset_of!(KrSchedEnter, now_ns), 8);

        assert_eq!(size_of::<KrSchedPlan>(), 32);
        assert_eq!(offset_of!(KrSchedPlan, size), 0);
        assert_eq!(offset_of!(KrSchedPlan, action), 4);
        assert_eq!(offset_of!(KrSchedPlan, wait_ms), 8);
        assert_eq!(offset_of!(KrSchedPlan, request_present), 12);
        assert_eq!(offset_of!(KrSchedPlan, reason), 16);
        assert_eq!(offset_of!(KrSchedPlan, advance), 20);
        assert_eq!(offset_of!(KrSchedPlan, next_deadline_ns), 24);

        assert_eq!(size_of::<KrSchedPresentIn>(), 24);
        assert_eq!(offset_of!(KrSchedPresentIn, size), 0);
        assert_eq!(offset_of!(KrSchedPresentIn, requested), 4);
        assert_eq!(offset_of!(KrSchedPresentIn, surface_ready), 8);
        assert_eq!(offset_of!(KrSchedPresentIn, reserved), 12);
        assert_eq!(offset_of!(KrSchedPresentIn, now_ns), 16);

        assert_eq!(size_of::<KrSchedPresentOut>(), 24);
        assert_eq!(offset_of!(KrSchedPresentOut, size), 0);
        assert_eq!(offset_of!(KrSchedPresentOut, present), 4);
        assert_eq!(offset_of!(KrSchedPresentOut, wait_ms), 8);
        assert_eq!(offset_of!(KrSchedPresentOut, reason), 12);
        assert_eq!(offset_of!(KrSchedPresentOut, next_deadline_ns), 16);

        assert_eq!(size_of::<KrSchedRetryOut>(), 32);
        assert_eq!(offset_of!(KrSchedRetryOut, size), 0);
        assert_eq!(offset_of!(KrSchedRetryOut, first_warning), 4);
        assert_eq!(offset_of!(KrSchedRetryOut, fail), 8);
        assert_eq!(offset_of!(KrSchedRetryOut, delay_ms), 12);
        assert_eq!(offset_of!(KrSchedRetryOut, attempts), 16);
        assert_eq!(offset_of!(KrSchedRetryOut, reserved), 20);
        assert_eq!(offset_of!(KrSchedRetryOut, next_deadline_ns), 24);

        assert_eq!(size_of::<KrSchedStats>(), 112);
        assert_eq!(offset_of!(KrSchedStats, size), 0);
        assert_eq!(offset_of!(KrSchedStats, last_reason), 4);
        assert_eq!(offset_of!(KrSchedStats, pending_wait_ms), 8);
        assert_eq!(offset_of!(KrSchedStats, background), 12);
        assert_eq!(offset_of!(KrSchedStats, rounds), 16);
        assert_eq!(offset_of!(KrSchedStats, presents), 24);
        assert_eq!(offset_of!(KrSchedStats, retry_attempts), 32);
        assert_eq!(offset_of!(KrSchedStats, failed_presents), 40);
        assert_eq!(offset_of!(KrSchedStats, advance_last_ns), 48);
        assert_eq!(offset_of!(KrSchedStats, advance_total_ns), 56);
        assert_eq!(offset_of!(KrSchedStats, advance_max_ns), 64);
        assert_eq!(offset_of!(KrSchedStats, queue_delay_last_ns), 72);
        assert_eq!(offset_of!(KrSchedStats, queue_delay_max_ns), 80);
        assert_eq!(offset_of!(KrSchedStats, next_deadline_ns), 88);
        assert_eq!(offset_of!(KrSchedStats, last_present_ns), 96);
        assert_eq!(offset_of!(KrSchedStats, last_wait_ms), 104);
        assert_eq!(offset_of!(KrSchedStats, reserved), 108);
    }

    #[test]
    fn scheduler_constants_match_header() {
        use crate::scheduler::{EnterAction, Reason};
        assert_eq!(kr_sched_abi_version(), 1);
        assert_eq!(kr_sched_abi_version(), SCHED_ABI_VERSION);
        assert_eq!(SESSION_OK, 0);
        assert_eq!(EnterAction::Advance as u32, 0);
        assert_eq!(EnterAction::Wait as u32, 1);
        assert_eq!(EnterAction::TerminateSuccess as u32, 2);
        assert_eq!(EnterAction::Fail as u32, 3);
        assert_eq!(Reason::None as u32, 0);
        assert_eq!(Reason::OutputFailed as u32, 1);
        assert_eq!(Reason::Terminate as u32, 2);
        assert_eq!(Reason::Presenting as u32, 3);
        assert_eq!(Reason::Background as u32, 4);
        assert_eq!(Reason::RetryWait as u32, 5);
        assert_eq!(Reason::GlContextLost as u32, 6);
        assert_eq!(Reason::SizeInvalid as u32, 7);
        assert_eq!(Reason::Advance as u32, 8);
        assert_eq!(Reason::KeepAliveSkip as u32, 9);
        assert_eq!(Reason::RequestedPresent as u32, 10);
        assert_eq!(Reason::KeepAlivePresent as u32, 11);
        assert_eq!(Reason::FirstPresent as u32, 12);
        assert_eq!(Reason::NoWindow as u32, 13);
        assert_eq!(Reason::Fatal as u32, 14);
    }

    #[test]
    fn abi_version_and_error_constants() {
        assert_eq!(kr_session_abi_version(), 2);
        assert_eq!(kr_session_abi_version(), SESSION_ABI_VERSION);
        assert_eq!(SESSION_OK, 0);
        assert_eq!(SESSION_ERR_VERSION, -1);
        assert_eq!(SESSION_ERR_INVALID, -2);
        assert_eq!(SESSION_ERR_STALE, -3);
        assert_eq!(SESSION_ERR_STOPPING, -4);
        assert_eq!(SESSION_ERR_OWNER, -5);
    }

    #[test]
    fn registry_enforces_single_claim_and_rejects_stale_ids() {
        let ctx = Arc::new(FfiCtx::new());
        let mut registry = Registry::new();
        let clock: Arc<dyn Clock> = Arc::new(ManualClock::new(10));
        let session = registry
            .create(clock, callbacks_for(&ctx))
            .expect("first create succeeds");
        *ctx.session.lock().unwrap() = Some(Arc::downgrade(&session));
        let id = session.id();
        assert_ne!(id, 0);
        assert!(registry.is_claimed());
        assert!(registry.lookup(id).is_some());
        assert!(registry.lookup(id.wrapping_add(1)).is_none());
        assert!(
            registry
                .create(Arc::new(ManualClock::new(0)), callbacks_for(&ctx))
                .is_none()
        );

        session.quit();
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.post_in_destroy.lock().unwrap().unwrap(), ERR_STALE);
        assert_eq!(ctx.tick_in_destroy.lock().unwrap().unwrap(), FAILURE);
        assert_eq!(ctx.stopping_in_destroy.lock().unwrap().unwrap(), 1);
        assert_eq!(ctx.pending_in_destroy.lock().unwrap().unwrap(), 0);
        assert!(registry.lookup(id).is_none());
        registry.remove_if_destroyed(id);
        assert!(registry.lookup(id).is_none());
        assert!(
            registry
                .create(Arc::new(ManualClock::new(0)), callbacks_for(&ctx))
                .is_none()
        );
        session.quit();
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);

        let ctx2 = Arc::new(FfiCtx::new());
        let mut registry2 = Registry::new();
        let session2 = registry2
            .create(Arc::new(ManualClock::new(0)), callbacks_for(&ctx2))
            .unwrap();
        assert_ne!(session2.id(), 0);
        assert_ne!(session2.id(), id);
        assert_ne!(session2.id() >> 32, 0);
    }

    #[test]
    fn global_ffi_lifecycle_and_stale_semantics() {
        let ctx = Arc::new(FfiCtx::new());
        *ctx.create_thread.lock().unwrap() = Some(thread::current().id());
        let raw = raw_callbacks(&ctx);

        // Invalid create attempts do not claim the process slot.
        assert_eq!(kr_session_create(SESSION_ABI_VERSION, std::ptr::null()), 0);
        assert_eq!(kr_session_create(0, &raw), 0);
        let mut bad_size = raw;
        bad_size.size = 0;
        assert_eq!(kr_session_create(SESSION_ABI_VERSION, &bad_size), 0);
        let mut bad_cb_version = raw;
        bad_cb_version.version = 0;
        assert_eq!(kr_session_create(SESSION_ABI_VERSION, &bad_cb_version), 0);
        let mut null_context = raw;
        null_context.context = std::ptr::null_mut();
        assert_eq!(kr_session_create(SESSION_ABI_VERSION, &null_context), 0);
        let mut null_destroy = raw;
        null_destroy.destroy = None;
        assert_eq!(kr_session_create(SESSION_ABI_VERSION, &null_destroy), 0);

        let id = kr_session_create(SESSION_ABI_VERSION, &raw);
        assert_ne!(id, 0);
        assert_eq!(kr_session_create(SESSION_ABI_VERSION, &raw), 0);
        let session = { lock_registry().lookup(id).unwrap() };
        *ctx.session.lock().unwrap() = Some(Arc::downgrade(&session));
        assert_eq!(kr_session_is_owner(id), 1);
        assert_eq!(kr_session_stopping(id), 0);
        assert_eq!(kr_session_pending_quit(id), 0);
        let ctx_ptr = Arc::as_ptr(&ctx) as *mut c_void;
        let ctx_addr = ctx_ptr as usize;
        assert_eq!(
            kr_session_set_waker(id, Some(test_wake), ctx_ptr),
            SESSION_OK
        );
        assert_eq!(
            kr_session_set_waker(id.wrapping_add(1), Some(test_wake), ctx_ptr),
            SESSION_ERR_STALE
        );

        // Non-owner calls are rejected; non-owner posts copy text immediately.
        let worker = thread::spawn(move || {
            let owner = kr_session_is_owner(id);
            let set_waker =
                kr_session_set_waker(id, Some(test_wake), ctx_addr as *mut c_void);
            let start = kr_session_start(id, 0, std::ptr::null());
            let tick = kr_session_tick(id);
            let close = EngineEvent::new(EventType::Close);
            let owner_event = close.with_raw(|raw| kr_session_owner_event(id, raw));
            let text = EngineEvent {
                text: vec![0xff, 0, b'o', b'k'],
                ..EngineEvent::new(EventType::TextInput)
            };
            let posted = text.with_raw(|raw| kr_session_post(id, raw));
            let enter_in = KrSchedEnter {
                size: size_of::<KrSchedEnter>() as u32,
                flags: 0,
                now_ns: 1,
            };
            let mut plan = new_sched_plan();
            let sched_enter = kr_sched_enter(id, &enter_in, &mut plan);
            let mut stats = new_sched_stats();
            let sched_stats = kr_sched_get_stats(id, &mut stats);
            let sched_wait = kr_sched_next_wait_ms(id);
            let sched_advance = kr_sched_note_advance(id, 1);
            (
                owner,
                set_waker,
                start,
                tick,
                owner_event,
                posted,
                sched_enter,
                sched_stats,
                sched_wait,
                sched_advance,
            )
        });
        let (
            owner,
            set_waker,
            start,
            tick,
            owner_event,
            posted,
            sched_enter,
            sched_stats,
            sched_wait,
            sched_advance,
        ) = worker.join().unwrap();
        assert_eq!(owner, 0);
        assert_eq!(set_waker, SESSION_ERR_OWNER);
        assert_eq!(start, FAILURE);
        assert_eq!(tick, FAILURE);
        assert_eq!(owner_event, FAILURE);
        assert_eq!(posted, SESSION_OK);
        assert_eq!(sched_enter, SESSION_ERR_OWNER);
        assert_eq!(sched_stats, SESSION_ERR_OWNER);
        assert_eq!(sched_wait, SESSION_ERR_OWNER);
        assert_eq!(sched_advance, SESSION_ERR_OWNER);
        assert_eq!(ctx.wake_calls.load(Ordering::SeqCst), 1);

        // Invalid post/event inputs are reported without crashing.
        let mut bad_event = EngineEvent::new(EventType::PointerMove).to_raw();
        bad_event.size = 0;
        assert_eq!(kr_session_post(id, &bad_event), SESSION_ERR_INVALID);
        assert_eq!(kr_session_post(id, std::ptr::null()), SESSION_ERR_INVALID);
        assert_eq!(kr_session_owner_event(id, std::ptr::null()), FAILURE);

        assert_eq!(kr_session_tick(id), CONTINUE);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.tick_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.last_text.lock().unwrap().as_slice(), &[0xff, 0, b'o', b'k']);

        // Queued Close increments pending_quit and drain decrements it.
        let close = EngineEvent::new(EventType::Close);
        assert_eq!(
            close.with_raw(|raw| kr_session_post(id, raw)),
            SESSION_OK
        );
        assert_eq!(kr_session_pending_quit(id), 1);
        let direct = EngineEvent::new(EventType::PointerMove);
        assert_eq!(
            direct.with_raw(|raw| kr_session_owner_event(id, raw)),
            CONTINUE
        );
        assert_eq!(kr_session_pending_quit(id), 0);
        let kinds = ctx.handle_kinds.lock().unwrap().clone();
        assert_eq!(
            kinds,
            vec![
                EventType::TextInput as u32,
                EventType::Close as u32,
                EventType::PointerMove as u32
            ]
        );
        assert_eq!(ctx.tick_calls.load(Ordering::SeqCst), 1);

        // S3 scheduler ABI on the live session.
        use crate::scheduler::{EnterAction, Reason};
        let sched_now = 10_000_000_000u64;
        let mut plan = new_sched_plan();
        let enter_in = KrSchedEnter {
            size: size_of::<KrSchedEnter>() as u32,
            flags: 0,
            now_ns: sched_now,
        };
        assert_eq!(
            kr_sched_enter(id, std::ptr::null(), &mut plan),
            SESSION_ERR_INVALID
        );
        assert_eq!(
            kr_sched_enter(id, &enter_in, std::ptr::null_mut()),
            SESSION_ERR_INVALID
        );
        let bad_enter = KrSchedEnter {
            size: 0,
            ..enter_in
        };
        assert_eq!(
            kr_sched_enter(id, &bad_enter, &mut plan),
            SESSION_ERR_INVALID
        );
        let bad_flags = KrSchedEnter {
            flags: 1 << 20,
            ..enter_in
        };
        assert_eq!(
            kr_sched_enter(id, &bad_flags, &mut plan),
            SESSION_ERR_INVALID
        );
        let live_plan = new_sched_plan();
        plan = KrSchedPlan {
            size: 0,
            ..live_plan
        };
        assert_eq!(
            kr_sched_enter(id, &enter_in, &mut plan),
            SESSION_ERR_INVALID
        );
        plan = live_plan;
        assert_eq!(
            kr_sched_enter(id.wrapping_add(1), &enter_in, &mut plan),
            SESSION_ERR_STALE
        );
        assert_eq!(
            kr_sched_present(id, std::ptr::null(), std::ptr::null_mut()),
            SESSION_ERR_INVALID
        );
        let pin = new_sched_present_in(0, 1, sched_now);
        let mut pout = new_sched_present_out();
        assert_eq!(
            kr_sched_present(id.wrapping_add(1), &pin, &mut pout),
            SESSION_ERR_STALE
        );
        assert_eq!(
            kr_sched_get_stats(id, std::ptr::null_mut()),
            SESSION_ERR_INVALID
        );
        let mut stats = new_sched_stats();
        let mut bad_stats = KrSchedStats {
            size: 0,
            ..stats
        };
        assert_eq!(
            kr_sched_get_stats(id, &mut bad_stats),
            SESSION_ERR_INVALID
        );

        assert_eq!(kr_sched_enter(id, &enter_in, &mut plan), SESSION_OK);
        assert_eq!(plan.action, EnterAction::Advance as u32);
        assert_eq!(plan.reason, Reason::Advance as u32);
        assert_eq!(plan.advance, 1);
        assert_eq!(plan.wait_ms, 0);
        assert_eq!(plan.request_present, 0);
        assert_eq!(plan.next_deadline_ns, sched_now);
        let bg_enter = KrSchedEnter {
            flags: crate::scheduler::FLAG_IN_BACKGROUND,
            now_ns: sched_now + 1_000_000,
            ..enter_in
        };
        assert_eq!(kr_sched_enter(id, &bg_enter, &mut plan), SESSION_OK);
        assert_eq!(plan.action, EnterAction::Wait as u32);
        assert_eq!(plan.reason, Reason::Background as u32);
        assert_eq!(plan.wait_ms, 8);
        assert_eq!(kr_sched_next_wait_ms(id), 8);
        let size_enter = KrSchedEnter {
            flags: crate::scheduler::FLAG_SIZE_INVALID,
            now_ns: sched_now + 2_000_000,
            ..enter_in
        };
        assert_eq!(kr_sched_enter(id, &size_enter, &mut plan), SESSION_OK);
        assert_eq!(plan.action, EnterAction::Wait as u32);
        assert_eq!(plan.request_present, 1);
        assert_eq!(plan.wait_ms, 16);
        assert_eq!(plan.next_deadline_ns, sched_now + 18_000_000);
        assert_eq!(kr_sched_next_wait_ms(id), 16);
        assert_eq!(kr_sched_note_wait(id, 3), SESSION_OK);
        assert_eq!(kr_sched_next_wait_ms(id), 3);
        assert_eq!(kr_sched_note_wait(id, 100), SESSION_OK);
        assert_eq!(kr_sched_next_wait_ms(id), 16);
        assert_eq!(kr_sched_note_wait(id.wrapping_add(1), 1), SESSION_ERR_STALE);

        assert_eq!(kr_sched_present(id, &pin, &mut pout), SESSION_OK);
        assert_eq!(pout.present, 1);
        assert_eq!(pout.reason, Reason::FirstPresent as u32);
        assert_eq!(pout.wait_ms, 0);
        assert_eq!(pout.next_deadline_ns, sched_now);
        let skip_in = new_sched_present_in(0, 1, sched_now + 499_000_000);
        assert_eq!(kr_sched_present(id, &skip_in, &mut pout), SESSION_OK);
        assert_eq!(pout.present, 1);
        assert_eq!(kr_sched_report_presented(id, sched_now, 4), 0);
        assert_eq!(kr_sched_present(id, &skip_in, &mut pout), SESSION_OK);
        assert_eq!(pout.present, 0);
        assert_eq!(pout.wait_ms, 1);
        assert_eq!(pout.reason, Reason::KeepAliveSkip as u32);
        assert_eq!(pout.next_deadline_ns, sched_now + 500_000_000);
        let keep_in = new_sched_present_in(0, 1, sched_now + 500_000_000);
        assert_eq!(kr_sched_present(id, &keep_in, &mut pout), SESSION_OK);
        assert_eq!(pout.present, 1);
        assert_eq!(pout.reason, Reason::KeepAlivePresent as u32);
        let req_in = new_sched_present_in(1, 1, sched_now + 510_000_000);
        assert_eq!(kr_sched_present(id, &req_in, &mut pout), SESSION_OK);
        assert_eq!(pout.present, 1);
        assert_eq!(pout.reason, Reason::RequestedPresent as u32);
        let surface_in = new_sched_present_in(0, 0, sched_now + 520_000_000);
        assert_eq!(kr_sched_present(id, &surface_in, &mut pout), SESSION_OK);
        assert_eq!(pout.present, 1);
        assert_eq!(
            kr_sched_report_occluded(id, sched_now + 530_000_000, 4),
            SESSION_OK
        );
        let occluded_in = new_sched_present_in(0, 1, sched_now + 540_000_000);
        assert_eq!(kr_sched_present(id, &occluded_in, &mut pout), SESSION_OK);
        assert_eq!(pout.present, 0);
        assert_eq!(pout.reason, Reason::Occluded as u32);
        assert_eq!(pout.wait_ms, 16);
        assert_eq!(kr_sched_report_occluded(id.wrapping_add(1), 1, 4), SESSION_ERR_STALE);
        let bad_pin = KrSchedPresentIn { size: 0, ..pin };
        assert_eq!(
            kr_sched_present(id, &bad_pin, &mut pout),
            SESSION_ERR_INVALID
        );
        let mut bad_pout = KrSchedPresentOut {
            size: 0,
            ..new_sched_present_out()
        };
        assert_eq!(
            kr_sched_present(id, &pin, &mut bad_pout),
            SESSION_ERR_INVALID
        );
        let bad_bool = KrSchedPresentIn {
            requested: 2,
            ..pin
        };
        assert_eq!(
            kr_sched_present(id, &bad_bool, &mut pout),
            SESSION_ERR_INVALID
        );
        let bad_reserved = KrSchedPresentIn {
            reserved: 1,
            ..pin
        };
        assert_eq!(
            kr_sched_present(id, &bad_reserved, &mut pout),
            SESSION_ERR_INVALID
        );

        let retry_now = 20_000_000_000u64;
        let mut retry = new_sched_retry_out();
        assert_eq!(kr_sched_report_retry(id, retry_now, &mut retry), SESSION_OK);
        assert_eq!(retry.attempts, 1);
        assert_eq!(retry.first_warning, 1);
        assert_eq!(retry.fail, 0);
        assert_eq!(retry.delay_ms, 16);
        assert_eq!(retry.next_deadline_ns, retry_now + 16_000_000);
        let mut bad_retry = KrSchedRetryOut { size: 0, ..retry };
        assert_eq!(
            kr_sched_report_retry(id, retry_now, &mut bad_retry),
            SESSION_ERR_INVALID
        );
        assert_eq!(
            kr_sched_report_retry(id, retry_now, std::ptr::null_mut()),
            SESSION_ERR_INVALID
        );
        let retry_enter = KrSchedEnter {
            flags: 0,
            now_ns: retry_now + 8_000_000,
            ..enter_in
        };
        assert_eq!(kr_sched_enter(id, &retry_enter, &mut plan), SESSION_OK);
        assert_eq!(plan.action, EnterAction::Wait as u32);
        assert_eq!(plan.reason, Reason::RetryWait as u32);
        assert_eq!(plan.wait_ms, 8);
        assert_eq!(plan.advance, 0);
        assert_eq!(
            kr_sched_report_no_window(id, retry_now + 5_000_000),
            SESSION_OK
        );
        assert_eq!(
            kr_sched_note_generation(id, 7, retry_now + 6_000_000),
            SESSION_OK
        );
        let reset_enter = KrSchedEnter {
            flags: 0,
            now_ns: retry_now + 10_000_000,
            ..enter_in
        };
        assert_eq!(kr_sched_enter(id, &reset_enter, &mut plan), SESSION_OK);
        assert_eq!(plan.action, EnterAction::Advance as u32);
        assert_eq!(plan.advance, 1);
        assert_eq!(
            kr_sched_report_retry(id, retry_now + 20_000_000, &mut retry),
            SESSION_OK
        );
        assert_eq!(
            kr_sched_report_retry(id, retry_now + 40_000_000, &mut retry),
            SESSION_OK
        );
        assert_eq!(retry.attempts, 2);
        assert_eq!(retry.delay_ms, 16);
        for attempt in 3..=9 {
            assert_eq!(
                kr_sched_report_retry(id, retry_now + 100_000_000, &mut retry),
                SESSION_OK
            );
            assert_eq!(retry.attempts, attempt);
            assert_eq!(retry.first_warning, 0);
            assert_eq!(retry.delay_ms, 500);
            assert_eq!(retry.fail, u32::from(attempt == 9));
        }
        assert_eq!(kr_sched_report_presented(id, retry_now + 200_000_000, 7), 9);
        assert_eq!(kr_sched_note_advance(id, 500), SESSION_OK);
        assert_eq!(kr_sched_note_advance(id, 1200), SESSION_OK);
        assert_eq!(
            kr_sched_report_fatal(id, retry_now + 300_000_000),
            SESSION_OK
        );
        assert_eq!(kr_sched_get_stats(id, &mut stats), SESSION_OK);
        assert_eq!(stats.last_reason, Reason::Fatal as u32);
        assert_eq!(stats.pending_wait_ms, 0);
        assert_eq!(stats.background, 0);
        assert_eq!(stats.advance_last_ns, 1200);
        assert_eq!(stats.advance_total_ns, 1700);
        assert_eq!(stats.advance_max_ns, 1200);
        assert_eq!(stats.queue_delay_max_ns, 0);
        assert_eq!(stats.failed_presents, 0);
        assert_eq!(stats.retry_attempts, 10);
        assert_eq!(stats.presents, 2);
        assert_eq!(stats.rounds, 5);
        assert_eq!(stats.last_present_ns, retry_now + 200_000_000);
        assert_eq!(stats.next_deadline_ns, retry_now + 300_000_000);
        assert_eq!(stats.last_wait_ms, 0);
        assert_eq!(kr_sched_next_wait_ms(id), 0);
        let fatal_enter = KrSchedEnter {
            flags: 0,
            now_ns: retry_now + 310_000_000,
            ..enter_in
        };
        assert_eq!(kr_sched_enter(id, &fatal_enter, &mut plan), SESSION_OK);
        assert_eq!(plan.action, EnterAction::Fail as u32);
        assert_eq!(plan.reason, Reason::Fatal as u32);
        assert_eq!(kr_sched_get_stats(id, &mut stats), SESSION_OK);
        assert_eq!(stats.rounds, 6);

        // Stop and duplicate stop; posts are rejected once stopping. The first
        // stop runs on a worker so its waker call crosses threads.
        let wake_before_stop = ctx.wake_calls.load(Ordering::SeqCst);
        let stop_worker = thread::spawn(move || kr_session_request_stop(id));
        assert_eq!(stop_worker.join().unwrap(), SESSION_OK);
        assert_eq!(kr_sched_next_wait_ms(id), 0);
        assert_eq!(kr_session_request_stop(id), SESSION_OK);
        assert_eq!(ctx.wake_calls.load(Ordering::SeqCst), wake_before_stop + 1);
        assert_eq!(kr_session_stopping(id), 1);
        assert_eq!(kr_session_post(id, &bad_event), SESSION_ERR_INVALID);
        let valid = direct.to_raw();
        assert_eq!(kr_session_post(id, &valid), SESSION_ERR_STOPPING);
        assert_eq!(kr_session_owner_event(id, &valid), SUCCESS);
        assert_eq!(kr_session_tick(id), SUCCESS);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);

        // A worker may quit repeatedly, but it only requests stop; destroy stays
        // on the owner thread and the session remains registered.
        let owner = thread::current().id();
        let wake_before_worker_quit = ctx.wake_calls.load(Ordering::SeqCst);
        let (worker_id, worker_post, worker_request_stop, worker_owner_event) =
            thread::spawn(move || {
                kr_session_quit(id);
                kr_session_quit(id);
                let probe = EngineEvent::new(EventType::PointerMove).to_raw();
                let post = kr_session_post(id, &probe);
                let request_stop = kr_session_request_stop(id);
                let owner_event = kr_session_owner_event(id, &probe);
                (thread::current().id(), post, request_stop, owner_event)
            })
            .join()
            .unwrap();
        assert_ne!(worker_id, owner);
        assert_eq!(worker_post, SESSION_ERR_STOPPING);
        assert_eq!(worker_request_stop, SESSION_OK);
        assert_eq!(worker_owner_event, FAILURE);
        assert!(ctx.wake_calls.load(Ordering::SeqCst) > wake_before_worker_quit);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);
        assert_eq!(ctx.destroy_thread(), None);
        assert_eq!(kr_session_stopping(id), 1);
        assert_eq!(kr_session_pending_quit(id), 0);
        assert_eq!(kr_session_post(id, &valid), SESSION_ERR_STOPPING);
        assert_eq!(kr_session_is_owner(id), 1);

        // Owner-thread quit completes the single destroy; the destroy callback
        // may re-enter safely.
        assert_eq!(ctx.create_thread(), Some(owner));
        kr_session_quit(id);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.destroy_thread(), Some(owner));
        assert_eq!(ctx.destroy_thread(), ctx.create_thread());
        assert_ne!(ctx.destroy_thread(), Some(worker_id));
        assert_eq!(ctx.post_in_destroy.lock().unwrap().unwrap(), ERR_STALE);
        assert_eq!(ctx.tick_in_destroy.lock().unwrap().unwrap(), FAILURE);
        assert_eq!(ctx.stopping_in_destroy.lock().unwrap().unwrap(), 1);
        assert_eq!(ctx.pending_in_destroy.lock().unwrap().unwrap(), 0);
        let wake_after_destroy = ctx.wake_calls.load(Ordering::SeqCst);
        kr_session_quit(id);
        kr_session_quit(id.wrapping_add(1));
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.wake_calls.load(Ordering::SeqCst), wake_after_destroy);
        assert_eq!(
            kr_session_set_waker(id, Some(test_wake), ctx_ptr),
            SESSION_ERR_STALE
        );
        assert_eq!(
            kr_session_set_waker(id.wrapping_add(1), None, std::ptr::null_mut()),
            SESSION_ERR_STALE
        );
        assert_eq!(ctx.wake_calls.load(Ordering::SeqCst), wake_after_destroy);
        assert_eq!(kr_session_post(id, &valid), SESSION_ERR_STALE);
        assert_eq!(kr_session_post(id, std::ptr::null()), SESSION_ERR_INVALID);
        assert_eq!(kr_session_owner_event(id, &valid), FAILURE);
        assert_eq!(kr_session_tick(id), FAILURE);
        assert_eq!(kr_session_stopping(id), 1);
        assert_eq!(kr_session_pending_quit(id), 0);
        assert_eq!(kr_session_request_stop(id), SESSION_ERR_STALE);
        assert_eq!(kr_session_is_owner(id), 0);
        assert_eq!(kr_session_start(id, 0, std::ptr::null()), FAILURE);

        // Scheduler FFI rejects the destroyed session as stale.
        let stale_enter = KrSchedEnter {
            size: size_of::<KrSchedEnter>() as u32,
            flags: 0,
            now_ns: 1,
        };
        let mut stale_plan = new_sched_plan();
        assert_eq!(
            kr_sched_enter(id, &stale_enter, &mut stale_plan),
            SESSION_ERR_STALE
        );
        let stale_pin = new_sched_present_in(0, 1, 1);
        let mut stale_pout = new_sched_present_out();
        assert_eq!(
            kr_sched_present(id, &stale_pin, &mut stale_pout),
            SESSION_ERR_STALE
        );
        assert_eq!(kr_sched_note_generation(id, 1, 1), SESSION_ERR_STALE);
        assert_eq!(kr_sched_report_presented(id, 1, 1), SESSION_ERR_STALE);
        let mut stale_retry = new_sched_retry_out();
        assert_eq!(
            kr_sched_report_retry(id, 1, &mut stale_retry),
            SESSION_ERR_STALE
        );
        assert_eq!(kr_sched_report_no_window(id, 1), SESSION_ERR_STALE);
        assert_eq!(kr_sched_report_fatal(id, 1), SESSION_ERR_STALE);
        assert_eq!(kr_sched_note_advance(id, 1), SESSION_ERR_STALE);
        assert_eq!(kr_sched_note_wait(id, 1), SESSION_ERR_STALE);
        let mut stale_stats = new_sched_stats();
        assert_eq!(
            kr_sched_get_stats(id, &mut stale_stats),
            SESSION_ERR_STALE
        );
        assert_eq!(kr_sched_next_wait_ms(id), SESSION_ERR_STALE);
        assert_eq!(kr_session_create(SESSION_ABI_VERSION, &raw), 0);
    }
}
