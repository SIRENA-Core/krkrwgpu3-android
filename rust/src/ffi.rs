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
use crate::session::{
    CONTINUE, ERR_INVALID, ERR_STALE, ERR_STOPPING, FAILURE, Session,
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

#[unsafe(no_mangle)]
pub extern "C" fn kr_session_quit(session: u64) {
    let Some(state) = lookup_session(session) else {
        return;
    };
    state.quit();
    cleanup_if_destroyed(session, &state);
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
        handle_calls: AtomicU32,
        tick_calls: AtomicU32,
        destroy_calls: AtomicU32,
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
                handle_calls: AtomicU32::new(0),
                tick_calls: AtomicU32::new(0),
                destroy_calls: AtomicU32::new(0),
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

    unsafe extern "C" fn test_tick(context: *mut c_void) -> i32 {
        let ctx = unsafe { &*(context as *const FfiCtx) };
        ctx.tick_calls.fetch_add(1, Ordering::SeqCst);
        CONTINUE
    }

    unsafe extern "C" fn test_destroy(context: *mut c_void) {
        let ctx = unsafe { &*(context as *const FfiCtx) };
        ctx.destroy_calls.fetch_add(1, Ordering::SeqCst);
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

        // Non-owner calls are rejected; non-owner posts copy text immediately.
        let worker = thread::spawn(move || {
            let owner = kr_session_is_owner(id);
            let start = kr_session_start(id, 0, std::ptr::null());
            let tick = kr_session_tick(id);
            let close = EngineEvent::new(EventType::Close);
            let owner_event = close.with_raw(|raw| kr_session_owner_event(id, raw));
            let text = EngineEvent {
                text: vec![0xff, 0, b'o', b'k'],
                ..EngineEvent::new(EventType::TextInput)
            };
            let posted = text.with_raw(|raw| kr_session_post(id, raw));
            (owner, start, tick, owner_event, posted)
        });
        let (owner, start, tick, owner_event, posted) = worker.join().unwrap();
        assert_eq!(owner, 0);
        assert_eq!(start, FAILURE);
        assert_eq!(tick, FAILURE);
        assert_eq!(owner_event, FAILURE);
        assert_eq!(posted, SESSION_OK);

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

        // Stop and duplicate stop; posts are rejected once stopping.
        assert_eq!(kr_session_request_stop(id), SESSION_OK);
        assert_eq!(kr_session_request_stop(id), SESSION_OK);
        assert_eq!(kr_session_stopping(id), 1);
        assert_eq!(kr_session_post(id, &bad_event), SESSION_ERR_INVALID);
        let valid = direct.to_raw();
        assert_eq!(kr_session_post(id, &valid), SESSION_ERR_STOPPING);
        assert_eq!(kr_session_owner_event(id, &valid), SUCCESS);
        assert_eq!(kr_session_tick(id), SUCCESS);

        // Quit destroys once; the destroy callback may re-enter safely.
        kr_session_quit(id);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.post_in_destroy.lock().unwrap().unwrap(), ERR_STALE);
        assert_eq!(ctx.tick_in_destroy.lock().unwrap().unwrap(), FAILURE);
        assert_eq!(ctx.stopping_in_destroy.lock().unwrap().unwrap(), 1);
        assert_eq!(ctx.pending_in_destroy.lock().unwrap().unwrap(), 0);
        kr_session_quit(id);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(kr_session_post(id, &valid), SESSION_ERR_STALE);
        assert_eq!(kr_session_post(id, std::ptr::null()), SESSION_ERR_INVALID);
        assert_eq!(kr_session_owner_event(id, &valid), FAILURE);
        assert_eq!(kr_session_tick(id), FAILURE);
        assert_eq!(kr_session_stopping(id), 1);
        assert_eq!(kr_session_pending_quit(id), 0);
        assert_eq!(kr_session_request_stop(id), SESSION_ERR_STALE);
        assert_eq!(kr_session_is_owner(id), 0);
        assert_eq!(kr_session_start(id, 0, std::ptr::null()), FAILURE);
        assert_eq!(kr_session_create(SESSION_ABI_VERSION, &raw), 0);
    }
}
