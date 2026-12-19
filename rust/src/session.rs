//! Session ownership, event queue, stop state and deferred destruction.
//!
//! All callbacks are invoked without holding the session state lock so C++
//! code may synchronously re-enter the FFI (post, request_stop, quit, queries).
//! `destroy` only runs on the owner thread; `quit` may be called from any
//! thread and merely requests termination.

use std::collections::VecDeque;
use std::ffi::{c_char, c_void};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex, MutexGuard};
use std::thread::{self, ThreadId};
use std::time::{Duration, Instant};

use crate::clock::Clock;
use crate::event::{EngineEvent, EventType, KrEngineEvent};
use crate::scheduler::{Scheduler, queue_delay_ns};

pub const CONTINUE: i32 = 0;
pub const SUCCESS: i32 = 1;
pub const FAILURE: i32 = 2;

pub const POST_OK: i32 = 0;
pub const ERR_INVALID: i32 = -2;
pub const ERR_STALE: i32 = -3;
pub const ERR_STOPPING: i32 = -4;
#[cfg_attr(not(test), allow(dead_code))]
pub const ERR_OWNER: i32 = -5;

pub type StartEngineFn = unsafe extern "C" fn(*mut c_void, i32, *const *mut c_char) -> i32;
pub type HandleEventFn = unsafe extern "C" fn(*mut c_void, *const KrEngineEvent) -> i32;
pub type TickFn = unsafe extern "C" fn(*mut c_void) -> i32;
pub type DestroyFn = unsafe extern "C" fn(*mut c_void);
pub type WakeFn = extern "C" fn(*mut c_void);

#[derive(Clone, Copy)]
struct Waker {
    func: WakeFn,
    context: *mut c_void,
}

// The waker context pointer whose validity is part of the session lifetime
// contract; the session and its waker may be used from multiple threads.
unsafe impl Send for Waker {}
unsafe impl Sync for Waker {}

#[derive(Clone, Copy)]
pub struct EngineCallbacks {
    pub context: *mut c_void,
    pub start_engine: StartEngineFn,
    pub handle_event: HandleEventFn,
    pub tick: TickFn,
    pub destroy: DestroyFn,
}

// The callbacks carry a raw context pointer whose validity is part of the
// session lifetime contract; the session itself is shared across threads.
unsafe impl Send for EngineCallbacks {}
unsafe impl Sync for EngineCallbacks {}

struct State {
    stopping: bool,
    failed: bool,
    depth: u32,
    destroy_requested: bool,
    destroyed: bool,
    callbacks: Option<EngineCallbacks>,
    waker: Option<Waker>,
    queue: VecDeque<EngineEvent>,
    queued_quits: u32,
    wake_seq: u64,
    stopped_at_ns: u64,
}

pub struct Session {
    id: u64,
    owner: ThreadId,
    clock: Arc<dyn Clock>,
    state: Mutex<State>,
    scheduler: Mutex<Scheduler>,
    changed: Condvar,
    destroyed: AtomicBool,
}

impl Session {
    pub fn new(
        id: u64,
        owner: ThreadId,
        clock: Arc<dyn Clock>,
        callbacks: EngineCallbacks,
    ) -> Self {
        Self {
            id,
            owner,
            clock,
            state: Mutex::new(State {
                stopping: false,
                failed: false,
                depth: 0,
                destroy_requested: false,
                destroyed: false,
                callbacks: Some(callbacks),
                waker: None,
                queue: VecDeque::new(),
                queued_quits: 0,
                wake_seq: 0,
                stopped_at_ns: 0,
            }),
            scheduler: Mutex::new(Scheduler::new()),
            changed: Condvar::new(),
            destroyed: AtomicBool::new(false),
        }
    }

    pub fn id(&self) -> u64 {
        self.id
    }

    pub fn is_owner(&self) -> bool {
        thread::current().id() == self.owner
    }

    pub fn is_destroyed(&self) -> bool {
        self.destroyed.load(Ordering::Acquire)
    }

    /// Install or clear the wake callback. Returns SUCCESS or FAILURE when the
    /// session has already been destroyed. The callback is always invoked
    /// without holding the state lock.
    pub fn set_waker(&self, waker: Option<WakeFn>, context: *mut c_void) -> i32 {
        if self.is_destroyed() {
            return FAILURE;
        }
        let mut state = self.lock_state();
        if state.destroyed {
            return FAILURE;
        }
        state.waker = waker.map(|func| Waker { func, context });
        SUCCESS
    }

    /// Run a short scheduler operation under its own lock. The lock is never
    /// held while invoking C++ callbacks or while holding the state lock.
    pub fn with_scheduler<R>(&self, f: impl FnOnce(&mut Scheduler) -> R) -> R {
        let mut scheduler = self
            .scheduler
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        f(&mut scheduler)
    }

    /// Bounded wait for the active loop. A stopping session reports zero so
    /// the loop observes the terminal state immediately.
    pub fn next_wait_ms(&self) -> i32 {
        if self.stopping() {
            return 0;
        }
        self.with_scheduler(|scheduler| scheduler.next_wait_ms() as i32)
    }

    pub fn stopping(&self) -> bool {
        if self.is_destroyed() {
            return true;
        }
        let state = self.lock_state();
        state.stopping || state.destroyed
    }

    pub fn pending_quit(&self) -> u32 {
        if self.is_destroyed() {
            return 0;
        }
        let state = self.lock_state();
        if state.destroyed {
            0
        } else {
            state.queued_quits
        }
    }

    #[cfg_attr(not(test), allow(dead_code))]
    pub fn wake_seq(&self) -> u64 {
        self.lock_state().wake_seq
    }

    #[cfg_attr(not(test), allow(dead_code))]
    pub fn stopped_at_ns(&self) -> u64 {
        self.lock_state().stopped_at_ns
    }

    /// Wait until `wake_seq` differs from `seen`, or the timeout expires.
    /// Returns the latest wake sequence. A change that happened before the
    /// wait is observed immediately (no lost wakeups).
    #[cfg_attr(not(test), allow(dead_code))]
    pub fn wait_change(&self, seen: u64, timeout_ms: u64) -> u64 {
        let mut state = self.lock_state();
        if state.wake_seq != seen || timeout_ms == 0 {
            return state.wake_seq;
        }
        let deadline = Instant::now() + Duration::from_millis(timeout_ms);
        while state.wake_seq == seen {
            let now = Instant::now();
            if now >= deadline {
                break;
            }
            let (guard, _) = self
                .changed
                .wait_timeout(state, deadline - now)
                .unwrap_or_else(|poison| poison.into_inner());
            state = guard;
        }
        state.wake_seq
    }

    pub fn start(&self, argc: i32, argv: *const *mut c_char) -> i32 {
        if self.is_destroyed() {
            return FAILURE;
        }
        let callbacks = {
            let mut state = self.lock_state();
            if state.destroyed {
                return FAILURE;
            }
            if state.stopping {
                let result = if state.failed { FAILURE } else { SUCCESS };
                drop(state);
                self.finish();
                return result;
            }
            state.depth += 1;
            state.callbacks
        };
        let result = match callbacks {
            Some(cb) => normalize_result(unsafe { (cb.start_engine)(cb.context, argc, argv) }),
            None => FAILURE,
        };
        self.complete_invoke(result)
    }

    pub fn owner_event(&self, raw: &KrEngineEvent) -> i32 {
        let event = match unsafe { EngineEvent::from_raw(raw) } {
            Ok(event) => event,
            Err(_) => return FAILURE,
        };
        if self.is_destroyed() {
            return FAILURE;
        }
        {
            let mut state = self.lock_state();
            if state.destroyed {
                return FAILURE;
            }
            if state.stopping {
                let result = if state.failed { FAILURE } else { SUCCESS };
                drop(state);
                self.finish();
                return result;
            }
            state.depth += 1;
        }
        let mut result = self.drain();
        if result == CONTINUE {
            result = match self.callbacks() {
                Some(cb) => normalize_result(
                    event.with_raw(|raw| unsafe { (cb.handle_event)(cb.context, raw) }),
                ),
                None => FAILURE,
            };
        }
        self.complete_invoke(result)
    }

    pub fn tick(&self) -> i32 {
        if self.is_destroyed() {
            return FAILURE;
        }
        {
            let mut state = self.lock_state();
            if state.destroyed {
                return FAILURE;
            }
            if state.stopping {
                let result = if state.failed { FAILURE } else { SUCCESS };
                drop(state);
                self.finish();
                return result;
            }
            state.depth += 1;
        }
        let mut result = self.drain();
        if result == CONTINUE {
            result = match self.callbacks() {
                Some(cb) => normalize_result(unsafe { (cb.tick)(cb.context) }),
                None => FAILURE,
            };
        }
        self.complete_invoke(result)
    }

    pub fn post(&self, raw: &KrEngineEvent) -> i32 {
        let event = match unsafe { EngineEvent::from_raw(raw) } {
            Ok(event) => event,
            Err(_) => return ERR_INVALID,
        };
        let waker = {
            let mut state = self.lock_state();
            if state.destroyed || self.is_destroyed() {
                return ERR_STALE;
            }
            if state.stopping {
                return ERR_STOPPING;
            }
            if event.r#type == EventType::Close {
                state.queued_quits = state.queued_quits.saturating_add(1);
            }
            state.queue.push_back(event);
            state.wake_seq = state.wake_seq.wrapping_add(1);
            self.changed.notify_all();
            state.waker
        };
        if let Some(w) = waker {
            (w.func)(w.context);
        }
        POST_OK
    }

    pub fn request_stop(&self) {
        let (stopped_at_ns, waker) = {
            let mut state = self.lock_state();
            if state.destroyed || state.stopping {
                return;
            }
            state.stopping = true;
            state.stopped_at_ns = self.clock.now_ns();
            state.wake_seq = state.wake_seq.wrapping_add(1);
            self.changed.notify_all();
            (state.stopped_at_ns, state.waker)
        };
        self.with_scheduler(|scheduler| scheduler.note_stop(stopped_at_ns));
        if let Some(w) = waker {
            (w.func)(w.context);
        }
    }

    /// Request termination from any thread. Clears queued events, records the
    /// destroy request and wakes the owner; destruction itself only happens on
    /// the owner thread through `finish`.
    pub fn quit(&self) {
        self.request_stop();
        let waker = {
            let mut state = self.lock_state();
            if state.destroyed {
                return;
            }
            state.queue.clear();
            state.queued_quits = 0;
            state.destroy_requested = true;
            state.wake_seq = state.wake_seq.wrapping_add(1);
            self.changed.notify_all();
            state.waker
        };
        if let Some(w) = waker {
            (w.func)(w.context);
        }
        self.finish();
    }

    /// Complete deferred destruction once the outermost callback unwinds.
    /// Non-owner calls are no-ops so `destroy` always runs on the owner thread.
    pub fn finish(&self) {
        if !self.is_owner() {
            return;
        }
        let callbacks = {
            let mut state = self.lock_state();
            if !(state.destroy_requested && state.depth == 0 && !state.destroyed) {
                return;
            }
            state.destroyed = true;
            self.destroyed.store(true, Ordering::SeqCst);
            let callbacks = state.callbacks.take();
            state.waker = None;
            state.queue.clear();
            state.queued_quits = 0;
            state.stopping = true;
            state.wake_seq = state.wake_seq.wrapping_add(1);
            self.changed.notify_all();
            callbacks
        };
        if let Some(cb) = callbacks {
            unsafe { (cb.destroy)(cb.context) };
        }
    }

    fn lock_state(&self) -> MutexGuard<'_, State> {
        self.state
            .lock()
            .unwrap_or_else(|poison| poison.into_inner())
    }

    fn callbacks(&self) -> Option<EngineCallbacks> {
        let state = self.lock_state();
        if state.destroyed {
            None
        } else {
            state.callbacks
        }
    }

    fn drain(&self) -> i32 {
        loop {
            let (event, callbacks) = {
                let mut state = self.lock_state();
                let Some(event) = state.queue.pop_front() else {
                    return CONTINUE;
                };
                if event.r#type == EventType::Close {
                    state.queued_quits = state.queued_quits.saturating_sub(1);
                }
                (event, state.callbacks)
            };
            let delay_ns = queue_delay_ns(self.clock.now_ns(), event.timestamp_ns);
            self.with_scheduler(|scheduler| scheduler.note_queue_delay(delay_ns));
            let Some(cb) = callbacks else {
                return FAILURE;
            };
            let result = normalize_result(
                event.with_raw(|raw| unsafe { (cb.handle_event)(cb.context, raw) }),
            );
            let stopping = {
                let state = self.lock_state();
                state.stopping || state.destroyed
            };
            if result != CONTINUE || stopping {
                return if result == FAILURE { FAILURE } else { SUCCESS };
            }
        }
    }

    fn complete_invoke(&self, result: i32) -> i32 {
        {
            let mut state = self.lock_state();
            state.depth = state.depth.saturating_sub(1);
            if result == FAILURE {
                state.failed = true;
            }
        }
        if result != CONTINUE {
            self.request_stop();
        }
        self.finish();
        let state = self.lock_state();
        if state.failed {
            FAILURE
        } else if state.stopping || state.destroyed {
            SUCCESS
        } else {
            result
        }
    }
}

fn normalize_result(code: i32) -> i32 {
    if (CONTINUE..=FAILURE).contains(&code) {
        code
    } else {
        FAILURE
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::clock::ManualClock;
    use crate::event::{EventType, InputPhase};
    use std::sync::atomic::{AtomicI32, AtomicU32, AtomicU64};
    use std::thread;
    use std::time::{Duration, Instant};

    type HandleBehavior = Arc<dyn Fn(&TestCtx, &Session, &EngineEvent) -> i32 + Send + Sync>;
    type TickBehavior = Arc<dyn Fn(&TestCtx, &Session) -> i32 + Send + Sync>;
    type DestroyBehavior = Arc<dyn Fn(&TestCtx, &Session) + Send + Sync>;
    type StartBehavior =
        Arc<dyn Fn(&TestCtx, &Session, i32, *const *mut c_char) -> i32 + Send + Sync>;

    struct RecordedEvent {
        r#type: EventType,
        x: f32,
        text: Vec<u8>,
    }

    struct TestCtx {
        session: Mutex<Option<std::sync::Weak<Session>>>,
        create_thread: Mutex<Option<thread::ThreadId>>,
        destroy_thread: Mutex<Option<thread::ThreadId>>,
        start_calls: AtomicU32,
        tick_calls: AtomicU32,
        handle_calls: AtomicU32,
        destroy_calls: AtomicU32,
        start_code: AtomicI32,
        tick_code: AtomicI32,
        handle_code: AtomicI32,
        events: Mutex<Vec<RecordedEvent>>,
        log: Mutex<Vec<String>>,
        on_start: Mutex<Option<StartBehavior>>,
        on_handle: Mutex<Option<HandleBehavior>>,
        on_tick: Mutex<Option<TickBehavior>>,
        on_destroy: Mutex<Option<DestroyBehavior>>,
    }

    impl TestCtx {
        fn new() -> Self {
            Self {
                session: Mutex::new(None),
                create_thread: Mutex::new(None),
                destroy_thread: Mutex::new(None),
                start_calls: AtomicU32::new(0),
                tick_calls: AtomicU32::new(0),
                handle_calls: AtomicU32::new(0),
                destroy_calls: AtomicU32::new(0),
                start_code: AtomicI32::new(CONTINUE),
                tick_code: AtomicI32::new(CONTINUE),
                handle_code: AtomicI32::new(CONTINUE),
                events: Mutex::new(Vec::new()),
                log: Mutex::new(Vec::new()),
                on_start: Mutex::new(None),
                on_handle: Mutex::new(None),
                on_tick: Mutex::new(None),
                on_destroy: Mutex::new(None),
            }
        }

        fn push_log(&self, entry: &str) {
            self.log.lock().unwrap().push(entry.to_string());
        }

        fn log_entries(&self) -> Vec<String> {
            self.log.lock().unwrap().clone()
        }

        fn recorded(&self) -> Vec<(EventType, f32, Vec<u8>)> {
            self.events
                .lock()
                .unwrap()
                .iter()
                .map(|event| (event.r#type, event.x, event.text.clone()))
                .collect()
        }

        fn create_thread(&self) -> Option<thread::ThreadId> {
            *self.create_thread.lock().unwrap()
        }

        fn destroy_thread(&self) -> Option<thread::ThreadId> {
            *self.destroy_thread.lock().unwrap()
        }
    }

    unsafe extern "C" fn mock_start(
        context: *mut c_void,
        argc: i32,
        argv: *const *mut c_char,
    ) -> i32 {
        let ctx = unsafe { &*(context as *const TestCtx) };
        ctx.start_calls.fetch_add(1, Ordering::SeqCst);
        let session = ctx
            .session
            .lock()
            .unwrap()
            .as_ref()
            .and_then(std::sync::Weak::upgrade)
            .unwrap();
        let behavior = ctx.on_start.lock().unwrap().clone();
        match behavior.as_ref() {
            Some(callback) => callback(ctx, &session, argc, argv),
            None => ctx.start_code.load(Ordering::SeqCst),
        }
    }

    unsafe extern "C" fn mock_handle(
        context: *mut c_void,
        raw: *const KrEngineEvent,
    ) -> i32 {
        let ctx = unsafe { &*(context as *const TestCtx) };
        ctx.handle_calls.fetch_add(1, Ordering::SeqCst);
        let event = unsafe { EngineEvent::from_raw(&*raw) }.expect("valid raw event");
        ctx.events.lock().unwrap().push(RecordedEvent {
            r#type: event.r#type,
            x: event.x,
            text: event.text.clone(),
        });
        let session = ctx
            .session
            .lock()
            .unwrap()
            .as_ref()
            .and_then(std::sync::Weak::upgrade)
            .unwrap();
        let behavior = ctx.on_handle.lock().unwrap().clone();
        match behavior.as_ref() {
            Some(callback) => callback(ctx, &session, &event),
            None => ctx.handle_code.load(Ordering::SeqCst),
        }
    }

    unsafe extern "C" fn mock_tick(context: *mut c_void) -> i32 {
        let ctx = unsafe { &*(context as *const TestCtx) };
        ctx.tick_calls.fetch_add(1, Ordering::SeqCst);
        let session = ctx
            .session
            .lock()
            .unwrap()
            .as_ref()
            .and_then(std::sync::Weak::upgrade)
            .unwrap();
        let behavior = ctx.on_tick.lock().unwrap().clone();
        match behavior.as_ref() {
            Some(callback) => callback(ctx, &session),
            None => ctx.tick_code.load(Ordering::SeqCst),
        }
    }

    unsafe extern "C" fn mock_destroy(context: *mut c_void) {
        let ctx = unsafe { &*(context as *const TestCtx) };
        ctx.destroy_calls.fetch_add(1, Ordering::SeqCst);
        *ctx.destroy_thread.lock().unwrap() = Some(thread::current().id());
        let Some(session) = ctx
            .session
            .lock()
            .unwrap()
            .as_ref()
            .and_then(std::sync::Weak::upgrade)
        else {
            return;
        };
        let behavior = ctx.on_destroy.lock().unwrap().clone();
        if let Some(callback) = behavior.as_ref() {
            callback(ctx, &session);
        }
    }

    // EngineCallbacks borrows TestCtx through a raw pointer. Keep the returned
    // Arc bound (even as _ctx) until all callback invocations have completed.
    fn make_session_with_manual(
        manual: Arc<ManualClock>,
    ) -> (Arc<Session>, Arc<TestCtx>, Arc<ManualClock>) {
        let ctx = Arc::new(TestCtx::new());
        *ctx.create_thread.lock().unwrap() = Some(thread::current().id());
        let callbacks = EngineCallbacks {
            context: Arc::as_ptr(&ctx) as *mut c_void,
            start_engine: mock_start,
            handle_event: mock_handle,
            tick: mock_tick,
            destroy: mock_destroy,
        };
        let session = Arc::new(Session::new(
            0x0000_0001_0000_0001,
            thread::current().id(),
            manual.clone(),
            callbacks,
        ));
        *ctx.session.lock().unwrap() = Some(Arc::downgrade(&session));
        (session, ctx, manual)
    }

    fn make_session() -> (Arc<Session>, Arc<TestCtx>, Arc<ManualClock>) {
        make_session_with_manual(Arc::new(ManualClock::new(0)))
    }

    fn event(kind: EventType, x: f32) -> EngineEvent {
        let mut event = EngineEvent::new(kind);
        event.x = x;
        event
    }

    fn text_event(kind: EventType, text: &[u8]) -> EngineEvent {
        let mut event = EngineEvent::new(kind);
        event.text = text.to_vec();
        event
    }

    fn post(session: &Session, event: &EngineEvent) -> i32 {
        event.with_raw(|raw| session.post(raw))
    }

    fn owner_event(session: &Session, event: &EngineEvent) -> i32 {
        event.with_raw(|raw| session.owner_event(raw))
    }

    #[test]
    fn queue_is_fifo_text_is_owned_close_is_counted_and_tick_drains_first() {
        let (session, ctx, _) = make_session();
        assert_eq!(post(&session, &event(EventType::PointerDown, 1.0)), POST_OK);
        let text = text_event(EventType::TextInput, &[0xff, 0, b'h', b'i']);
        assert_eq!(post(&session, &text), POST_OK);
        assert_eq!(post(&session, &event(EventType::Close, 0.0)), POST_OK);
        assert_eq!(session.pending_quit(), 1);
        assert!(!session.stopping());

        let close_observed = Arc::new(AtomicU32::new(99));
        let close_observed_cb = close_observed.clone();
        *ctx.on_handle.lock().unwrap() = Some(Arc::new(move |_ctx, session, event| {
            if event.r#type == EventType::Close {
                close_observed_cb.store(session.pending_quit(), Ordering::SeqCst);
            }
            CONTINUE
        }));

        assert_eq!(session.tick(), CONTINUE);
        assert_eq!(session.pending_quit(), 0);
        assert_eq!(close_observed.load(Ordering::SeqCst), 0);
        assert_eq!(ctx.tick_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 3);
        let recorded = ctx.recorded();
        assert_eq!(recorded.len(), 3);
        assert_eq!(recorded[0].0, EventType::PointerDown);
        assert_eq!(recorded[0].1, 1.0);
        assert_eq!(recorded[1].0, EventType::TextInput);
        assert_eq!(recorded[1].2, vec![0xff, 0, b'h', b'i']);
        assert_eq!(recorded[2].0, EventType::Close);
    }

    #[test]
    fn owner_event_drains_queue_before_current_event() {
        let (session, ctx, _) = make_session();
        assert_eq!(post(&session, &event(EventType::PointerDown, 1.0)), POST_OK);
        assert_eq!(post(&session, &event(EventType::PointerMove, 2.0)), POST_OK);
        assert_eq!(owner_event(&session, &event(EventType::PointerUp, 3.0)), CONTINUE);
        let recorded = ctx.recorded();
        assert_eq!(recorded.len(), 3);
        assert_eq!(recorded[0].1, 1.0);
        assert_eq!(recorded[1].1, 2.0);
        assert_eq!(recorded[2].1, 3.0);
        assert_eq!(recorded[2].0, EventType::PointerUp);
    }

    #[test]
    fn handle_callback_can_post_next_event_synchronously() {
        let (session, ctx, _) = make_session();
        let post_result = Arc::new(AtomicI32::new(-99));
        let owner_ok = Arc::new(AtomicU32::new(0));
        let post_result_cb = post_result.clone();
        let owner_ok_cb = owner_ok.clone();
        *ctx.on_handle.lock().unwrap() = Some(Arc::new(move |_ctx, session, incoming| {
            if incoming.r#type == EventType::KeyDown {
                if session.is_owner() {
                    owner_ok_cb.store(1, Ordering::SeqCst);
                }
                let extra = event(EventType::KeyUp, 42.0);
                post_result_cb.store(post(session, &extra), Ordering::SeqCst);
            }
            CONTINUE
        }));
        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        assert_eq!(session.tick(), CONTINUE);
        assert_eq!(post_result.load(Ordering::SeqCst), POST_OK);
        assert_eq!(owner_ok.load(Ordering::SeqCst), 1);
        let recorded = ctx.recorded();
        assert_eq!(recorded.len(), 2);
        assert_eq!(recorded[0].0, EventType::KeyDown);
        assert_eq!(recorded[1].0, EventType::KeyUp);
        assert_eq!(recorded[1].1, 42.0);
    }

    #[test]
    fn request_stop_from_callback_is_idempotent_and_rejects_post() {
        let manual = Arc::new(ManualClock::new(1000));
        let (session, ctx, manual) = make_session_with_manual(manual);
        let post_after_stop = Arc::new(AtomicI32::new(-99));
        let stop_seq = Arc::new(AtomicU32::new(0));
        let stop_after = Arc::new(AtomicU32::new(0));
        let wake_before_second = Arc::new(AtomicU32::new(0));
        let wake_after_second = Arc::new(AtomicU32::new(0));
        {
            let post_after_stop = post_after_stop.clone();
            let stop_seq = stop_seq.clone();
            let stop_after = stop_after.clone();
            let wake_before_second = wake_before_second.clone();
            let wake_after_second = wake_after_second.clone();
            let clock = manual.clone();
            *ctx.on_handle.lock().unwrap() = Some(Arc::new(move |_ctx, session, _incoming| {
                session.request_stop();
                let first = session.stopped_at_ns();
                let before = session.wake_seq();
                clock.advance(500);
                session.request_stop();
                let second = session.stopped_at_ns();
                let after = session.wake_seq();
                stop_seq.store(first as u32, Ordering::SeqCst);
                stop_after.store(second as u32, Ordering::SeqCst);
                wake_before_second.store(before as u32, Ordering::SeqCst);
                wake_after_second.store(after as u32, Ordering::SeqCst);
                let rejected = post(session, &event(EventType::PointerMove, 5.0));
                post_after_stop.store(rejected, Ordering::SeqCst);
                CONTINUE
            }));
        }

        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        assert_eq!(session.tick(), SUCCESS);
        assert!(session.stopping());
        assert_eq!(stop_seq.load(Ordering::SeqCst), 1000);
        assert_eq!(stop_after.load(Ordering::SeqCst), 1000);
        assert_eq!(
            wake_before_second.load(Ordering::SeqCst),
            wake_after_second.load(Ordering::SeqCst)
        );
        assert_eq!(post_after_stop.load(Ordering::SeqCst), ERR_STOPPING);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 1);
        assert_eq!(post(&session, &event(EventType::PointerMove, 2.0)), ERR_STOPPING);
        assert_eq!(
            owner_event(&session, &event(EventType::PointerMove, 3.0)),
            SUCCESS
        );
        assert_eq!(session.tick(), SUCCESS);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn callback_failure_sets_failed_and_stops_persistently() {
        let (session, ctx, _) = make_session();
        ctx.handle_code.store(FAILURE, Ordering::SeqCst);
        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        assert_eq!(session.tick(), FAILURE);
        assert!(session.stopping());
        assert_eq!(post(&session, &event(EventType::KeyDown, 2.0)), ERR_STOPPING);
        assert_eq!(session.tick(), FAILURE);
        assert_eq!(owner_event(&session, &event(EventType::KeyUp, 3.0)), FAILURE);
    }

    #[test]
    fn invalid_callback_code_is_treated_as_failure() {
        let (session, ctx, _) = make_session();
        ctx.handle_code.store(7, Ordering::SeqCst);
        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        assert_eq!(session.tick(), FAILURE);
        assert!(session.stopping());
        assert_eq!(session.tick(), FAILURE);
    }

    #[test]
    fn start_callback_code_and_no_drain() {
        let (session, ctx, _) = make_session();
        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        ctx.start_code.store(CONTINUE, Ordering::SeqCst);
        assert_eq!(session.start(0, std::ptr::null()), CONTINUE);
        assert_eq!(ctx.start_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 0);
        assert!(!session.stopping());

        let (session, ctx, _) = make_session();
        ctx.start_code.store(9, Ordering::SeqCst);
        assert_eq!(session.start(0, std::ptr::null()), FAILURE);
        assert_eq!(ctx.start_calls.load(Ordering::SeqCst), 1);
        assert!(session.stopping());
        assert_eq!(session.start(0, std::ptr::null()), FAILURE);
        assert_eq!(ctx.start_calls.load(Ordering::SeqCst), 1);

        let (session, ctx, _) = make_session();
        ctx.start_code.store(SUCCESS, Ordering::SeqCst);
        assert_eq!(session.start(0, std::ptr::null()), SUCCESS);
        assert!(session.stopping());
        assert_eq!(session.start(0, std::ptr::null()), SUCCESS);
    }

    #[test]
    fn external_stop_returns_success_when_not_failed() {
        let (session, _ctx, _) = make_session();
        session.request_stop();
        assert!(session.stopping());
        assert_eq!(session.tick(), SUCCESS);
        assert_eq!(owner_event(&session, &event(EventType::KeyDown, 1.0)), SUCCESS);
        assert_eq!(session.start(0, std::ptr::null()), SUCCESS);
        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), ERR_STOPPING);
    }

    #[test]
    fn quit_is_deferred_while_callback_depth_is_positive() {
        let (session, ctx, _) = make_session();
        let destroy_seen_during_callback = Arc::new(AtomicU32::new(99));
        let destroyed_during_callback = Arc::new(AtomicU32::new(99));
        let pending_during_destroy = Arc::new(AtomicU32::new(99));
        let post_during_destroy = Arc::new(AtomicI32::new(99));
        let tick_during_destroy = Arc::new(AtomicI32::new(99));
        let stopping_during_destroy = Arc::new(AtomicU32::new(0));
        let destroyed_flag_during_destroy = Arc::new(AtomicU32::new(0));

        {
            let destroy_seen = destroy_seen_during_callback.clone();
            let destroyed_flag = destroyed_during_callback.clone();
            *ctx.on_handle.lock().unwrap() = Some(Arc::new(move |ctx, session, _event| {
                ctx.push_log("handle-start");
                let queued_close = event(EventType::Close, 0.0);
                assert_eq!(post(session, &queued_close), POST_OK);
                session.quit();
                destroy_seen.store(ctx.destroy_calls.load(Ordering::SeqCst), Ordering::SeqCst);
                destroyed_flag.store(u32::from(session.is_destroyed()), Ordering::SeqCst);
                ctx.push_log("handle-end");
                CONTINUE
            }));
        }
        {
            let pending = pending_during_destroy.clone();
            let post_result = post_during_destroy.clone();
            let tick_result = tick_during_destroy.clone();
            let stopping = stopping_during_destroy.clone();
            let destroyed_flag = destroyed_flag_during_destroy.clone();
            *ctx.on_destroy.lock().unwrap() = Some(Arc::new(move |ctx, session| {
                ctx.push_log("destroy");
                pending.store(session.pending_quit(), Ordering::SeqCst);
                let extra = event(EventType::PointerMove, 7.0);
                post_result.store(post(session, &extra), Ordering::SeqCst);
                tick_result.store(session.tick(), Ordering::SeqCst);
                stopping.store(u32::from(session.stopping()), Ordering::SeqCst);
                destroyed_flag.store(u32::from(session.is_destroyed()), Ordering::SeqCst);
            }));
        }

        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        assert_eq!(session.tick(), SUCCESS);
        assert_eq!(destroy_seen_during_callback.load(Ordering::SeqCst), 0);
        assert_eq!(destroyed_during_callback.load(Ordering::SeqCst), 0);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(pending_during_destroy.load(Ordering::SeqCst), 0);
        assert_eq!(post_during_destroy.load(Ordering::SeqCst), ERR_STALE);
        assert_eq!(tick_during_destroy.load(Ordering::SeqCst), FAILURE);
        assert_eq!(stopping_during_destroy.load(Ordering::SeqCst), 1);
        assert_eq!(destroyed_flag_during_destroy.load(Ordering::SeqCst), 1);
        assert!(session.is_destroyed());
        assert_eq!(
            ctx.log_entries(),
            vec!["handle-start", "handle-end", "destroy"]
        );
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 1);
        assert_eq!(session.pending_quit(), 0);
        assert_eq!(post(&session, &event(EventType::PointerDown, 0.0)), ERR_STALE);
        assert_eq!(owner_event(&session, &event(EventType::KeyDown, 0.0)), FAILURE);
        assert_eq!(session.tick(), FAILURE);
        session.quit();
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn nested_quit_waits_for_outermost_depth() {
        let (session, ctx, _) = make_session();
        {
            let session_for_a = session.clone();
            *ctx.on_handle.lock().unwrap() = Some(Arc::new(move |ctx, session, incoming| {
                if incoming.r#type == EventType::KeyDown {
                    ctx.push_log("outer-start");
                    let inner = event(EventType::KeyUp, 2.0);
                    let inner_result = owner_event(&session_for_a, &inner);
                    ctx.push_log(&format!("outer-after-inner:{inner_result}"));
                    ctx.push_log(if session.is_destroyed() {
                        "outer-destroyed"
                    } else {
                        "outer-alive"
                    });
                } else if incoming.r#type == EventType::KeyUp {
                    ctx.push_log("inner-start");
                    session.quit();
                    ctx.push_log(if ctx.destroy_calls.load(Ordering::SeqCst) == 0 {
                        "inner-not-destroyed"
                    } else {
                        "inner-destroyed"
                    });
                }
                CONTINUE
            }));
        }
        *ctx.on_destroy.lock().unwrap() = Some(Arc::new(move |ctx, _session| {
            ctx.push_log("destroy");
        }));

        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        assert_eq!(session.tick(), SUCCESS);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_seen_order(
            &ctx.log_entries(),
            &[
                "outer-start",
                "inner-start",
                "inner-not-destroyed",
                "outer-after-inner:1",
                "outer-alive",
                "destroy",
            ],
        );
    }

    fn assert_seen_order(actual: &[String], expected: &[&str]) {
        assert_eq!(
            actual,
            expected
                .iter()
                .map(|entry| entry.to_string())
                .collect::<Vec<_>>()
        );
    }

    #[test]
    fn external_quit_clears_queue_and_invokes_destroy_once() {
        let (session, ctx, _) = make_session();
        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        assert_eq!(post(&session, &event(EventType::Close, 0.0)), POST_OK);
        assert_eq!(session.pending_quit(), 1);
        session.quit();
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 0);
        assert_eq!(session.pending_quit(), 0);
        session.quit();
        session.finish();
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn producers_and_stop_are_safe_under_concurrency() {
        let (session, ctx, _) = make_session();
        let threads = 4;
        let iterations = 300;
        let mut workers = Vec::new();
        for _ in 0..threads {
            let session = session.clone();
            workers.push(thread::spawn(move || {
                let mut ok = 0u32;
                let mut stopping = 0u32;
                let mut other = 0u32;
                for i in 0..iterations {
                    let mut raw = EngineEvent::new(EventType::PointerMove);
                    raw.x = i as f32;
                    let result = raw.with_raw(|raw| session.post(raw));
                    match result {
                        POST_OK => ok += 1,
                        ERR_STOPPING => stopping += 1,
                        _ => other += 1,
                    }
                }
                (ok, stopping, other)
            }));
        }
        thread::sleep(Duration::from_millis(1));
        session.request_stop();
        for worker in workers {
            let (ok, stopping, other) = worker.join().unwrap();
            assert_eq!(other, 0);
            assert_eq!(ok + stopping, iterations);
        }
        assert!(session.stopping());
        assert_eq!(post(&session, &event(EventType::PointerMove, 0.0)), ERR_STOPPING);
        session.quit();
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(post(&session, &event(EventType::PointerMove, 0.0)), ERR_STALE);
    }

    #[test]
    fn wait_change_notifications_are_not_lost() {
        let (session, ctx, _) = make_session();
        let seen = session.wake_seq();
        let waiter_session = session.clone();
        let waiter = thread::spawn(move || waiter_session.wait_change(seen, 2000));
        assert_eq!(post(&session, &event(EventType::PointerDown, 1.0)), POST_OK);
        let after_post = session.wake_seq();
        assert_eq!(after_post, seen + 1);
        let observed = waiter.join().unwrap();
        assert!(observed >= after_post);

        // Notification that happened before the wait is still observed.
        assert_eq!(session.wait_change(seen, 0), after_post);
        assert_eq!(session.wait_change(after_post, 1), after_post);

        // Two waiters both observe the next change.
        let seen = session.wake_seq();
        let w1 = {
            let session = session.clone();
            thread::spawn(move || session.wait_change(seen, 2000))
        };
        let w2 = {
            let session = session.clone();
            thread::spawn(move || session.wait_change(seen, 2000))
        };
        thread::sleep(Duration::from_millis(5));
        session.request_stop();
        let after_stop = session.wake_seq();
        assert_eq!(after_stop, seen + 1);
        assert!(w1.join().unwrap() >= after_stop);
        assert!(w2.join().unwrap() >= after_stop);

        // Idempotent stop does not bump the sequence; quit does.
        session.request_stop();
        assert_eq!(session.wake_seq(), after_stop);
        session.quit();
        let after_quit = session.wake_seq();
        assert_eq!(after_quit, after_stop + 2);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn stopped_at_uses_injected_clock() {
        let manual = Arc::new(ManualClock::new(123));
        let (session, _ctx, _) = make_session_with_manual(manual.clone());
        manual.advance(77);
        session.request_stop();
        assert_eq!(session.stopped_at_ns(), 200);
        manual.set(999);
        session.request_stop();
        assert_eq!(session.stopped_at_ns(), 200);
    }

    #[test]
    fn owner_check_matches_creating_thread() {
        let (session, _ctx, _) = make_session();
        assert!(session.is_owner());
        let worker_session = session.clone();
        let owner = thread::spawn(move || worker_session.is_owner()).join().unwrap();
        assert!(!owner);
    }

    #[test]
    fn queue_preserves_pointer_fields() {
        let (session, ctx, _) = make_session();
        let mut event = event(EventType::PointerDown, 4.0);
        event.phase = InputPhase::Down;
        assert_eq!(post(&session, &event), POST_OK);
        assert_eq!(session.tick(), CONTINUE);
        let recorded = ctx.recorded();
        assert_eq!(recorded[0].0, EventType::PointerDown);
        assert_eq!(recorded[0].1, 4.0);
    }

    #[test]
    fn worker_quit_is_deferred_until_owner_tick() {
        let (session, ctx, _) = make_session();
        let owner = thread::current().id();
        assert_eq!(ctx.create_thread(), Some(owner));
        assert_eq!(post(&session, &event(EventType::Close, 0.0)), POST_OK);
        assert_eq!(session.pending_quit(), 1);

        let worker_session = session.clone();
        let worker_id = thread::spawn(move || {
            worker_session.quit();
            worker_session.quit();
            thread::current().id()
        })
        .join()
        .unwrap();
        assert_ne!(worker_id, owner);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);
        assert_eq!(ctx.destroy_thread(), None);
        assert!(!session.is_destroyed());
        assert!(session.stopping());
        assert_eq!(session.pending_quit(), 0);
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 1.0)),
            ERR_STOPPING
        );

        assert_eq!(session.tick(), SUCCESS);
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.destroy_thread(), Some(owner));
        assert_eq!(ctx.create_thread(), Some(owner));
        assert_ne!(ctx.destroy_thread(), Some(worker_id));
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 2.0)),
            ERR_STALE
        );
        assert_eq!(
            owner_event(&session, &event(EventType::KeyDown, 0.0)),
            FAILURE
        );
        assert_eq!(session.tick(), FAILURE);
        assert!(session.stopping());
        assert_eq!(session.pending_quit(), 0);
        session.quit();
        session.finish();
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(session.start(0, std::ptr::null()), FAILURE);
    }

    #[test]
    fn worker_quit_then_owner_quit_destroys_on_owner() {
        let (session, ctx, _) = make_session();
        let owner = thread::current().id();
        let worker_session = session.clone();
        let worker_id = thread::spawn(move || {
            worker_session.quit();
            thread::current().id()
        })
        .join()
        .unwrap();
        assert_ne!(worker_id, owner);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);
        assert_eq!(ctx.destroy_thread(), None);
        assert!(!session.is_destroyed());
        assert!(session.stopping());
        assert_eq!(session.pending_quit(), 0);
        assert_eq!(
            post(&session, &event(EventType::PointerDown, 0.0)),
            ERR_STOPPING
        );

        session.quit();
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.destroy_thread(), Some(owner));
        assert_eq!(ctx.create_thread(), Some(owner));
        assert_ne!(ctx.destroy_thread(), Some(worker_id));
        assert_eq!(
            post(&session, &event(EventType::PointerDown, 1.0)),
            ERR_STALE
        );
        assert_eq!(
            owner_event(&session, &event(EventType::KeyDown, 0.0)),
            FAILURE
        );
        assert_eq!(session.tick(), FAILURE);
        assert!(session.stopping());
        assert_eq!(session.pending_quit(), 0);
        session.quit();
        session.finish();
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn owner_start_and_owner_event_complete_deferred_destroy() {
        let owner = thread::current().id();

        let (session, ctx, _) = make_session();
        let worker_session = session.clone();
        thread::spawn(move || worker_session.quit()).join().unwrap();
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);
        assert_eq!(session.start(0, std::ptr::null()), SUCCESS);
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.destroy_thread(), Some(owner));

        let (session, ctx, _) = make_session();
        let worker_session = session.clone();
        thread::spawn(move || worker_session.quit()).join().unwrap();
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);
        assert_eq!(
            owner_event(&session, &event(EventType::KeyDown, 0.0)),
            SUCCESS
        );
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.destroy_thread(), Some(owner));
    }

    #[test]
    fn worker_quit_in_nested_callback_waits_for_outermost_exit() {
        let (session, ctx, _) = make_session();
        let owner = thread::current().id();
        let worker_id_slot = Arc::new(Mutex::new(None));
        let worker_session = session.clone();
        {
            let worker_session = worker_session.clone();
            let worker_id_slot = worker_id_slot.clone();
            *ctx.on_handle.lock().unwrap() = Some(Arc::new(move |ctx, session, incoming| {
                if incoming.r#type == EventType::KeyDown {
                    ctx.push_log("outer-start");
                    let inner = event(EventType::KeyUp, 2.0);
                    let inner_result = owner_event(session, &inner);
                    ctx.push_log(&format!("outer-after-inner:{inner_result}"));
                    ctx.push_log(if session.is_destroyed() {
                        "outer-destroyed"
                    } else {
                        "outer-alive"
                    });
                } else if incoming.r#type == EventType::KeyUp {
                    ctx.push_log("inner-start");
                    let worker_session = worker_session.clone();
                    let worker_id_slot = worker_id_slot.clone();
                    let worker = thread::spawn(move || {
                        worker_session.quit();
                        worker_session.quit();
                        thread::current().id()
                    });
                    let worker_id = worker.join().unwrap();
                    *worker_id_slot.lock().unwrap() = Some(worker_id);
                    ctx.push_log(if ctx.destroy_calls.load(Ordering::SeqCst) == 0 {
                        "inner-not-destroyed"
                    } else {
                        "inner-destroyed"
                    });
                }
                CONTINUE
            }));
        }
        *ctx.on_destroy.lock().unwrap() = Some(Arc::new(|ctx, _session| {
            ctx.push_log("destroy");
        }));

        assert_eq!(post(&session, &event(EventType::KeyDown, 1.0)), POST_OK);
        assert_eq!(session.tick(), SUCCESS);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        let worker_id = (*worker_id_slot.lock().unwrap())
            .expect("worker thread id should be recorded");
        assert_ne!(worker_id, owner);
        assert_eq!(ctx.create_thread(), Some(owner));
        assert_eq!(ctx.destroy_thread(), Some(owner));
        assert_seen_order(
            &ctx.log_entries(),
            &[
                "outer-start",
                "inner-start",
                "inner-not-destroyed",
                "outer-after-inner:1",
                "outer-alive",
                "destroy",
            ],
        );
    }

    #[test]
    fn concurrent_workers_quit_stop_and_post_never_destroy() {
        let (session, ctx, _) = make_session();
        let owner = thread::current().id();
        let mut workers = Vec::new();
        for _ in 0..4 {
            let session = session.clone();
            workers.push(thread::spawn(move || {
                let mut unexpected = 0u32;
                for i in 0..100 {
                    session.request_stop();
                    session.quit();
                    let mut raw = EngineEvent::new(EventType::PointerMove);
                    raw.x = i as f32;
                    let result = raw.with_raw(|raw| session.post(raw));
                    if result != POST_OK && result != ERR_STOPPING {
                        unexpected += 1;
                    }
                }
                (thread::current().id(), unexpected)
            }));
        }
        for worker in workers {
            let (worker_id, unexpected) = worker.join().unwrap();
            assert_ne!(worker_id, owner);
            assert_eq!(unexpected, 0);
        }
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);
        assert_eq!(ctx.destroy_thread(), None);
        assert!(!session.is_destroyed());
        assert!(session.stopping());
        assert_eq!(session.pending_quit(), 0);
        assert_eq!(
            post(&session, &event(EventType::PointerDown, 1.0)),
            ERR_STOPPING
        );

        session.quit();
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.destroy_thread(), Some(owner));
        assert_eq!(ctx.create_thread(), Some(owner));
        assert_eq!(
            post(&session, &event(EventType::PointerDown, 2.0)),
            ERR_STALE
        );

        let stale = session.clone();
        let (stale_id, post_after_destroy, destroyed, stopping, pending) =
            thread::spawn(move || {
                stale.quit();
                let mut raw = EngineEvent::new(EventType::PointerMove);
                let post = raw.with_raw(|raw| stale.post(raw));
                (
                    thread::current().id(),
                    post,
                    stale.is_destroyed(),
                    stale.stopping(),
                    stale.pending_quit(),
                )
            })
            .join()
            .unwrap();
        assert_ne!(stale_id, owner);
        assert_eq!(post_after_destroy, ERR_STALE);
        assert!(destroyed);
        assert!(stopping);
        assert_eq!(pending, 0);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn worker_quit_wakes_waiting_owner() {
        let (session, ctx, _) = make_session();
        let owner = thread::current().id();
        let seen = session.wake_seq();
        let waiter_session = session.clone();
        let waiter = thread::spawn(move || waiter_session.wait_change(seen, 2000));
        thread::sleep(Duration::from_millis(10));

        let worker_session = session.clone();
        let started = Instant::now();
        let worker_id = thread::spawn(move || {
            worker_session.quit();
            thread::current().id()
        })
        .join()
        .unwrap();
        let observed = waiter.join().unwrap();
        let elapsed = started.elapsed();
        assert_ne!(worker_id, owner);
        assert!(observed > seen);
        assert!(session.wake_seq() >= observed);
        assert!(elapsed < Duration::from_millis(1000));
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);
        assert!(!session.is_destroyed());
        assert!(session.stopping());

        assert_eq!(session.tick(), SUCCESS);
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.destroy_thread(), Some(owner));
    }

    struct WakeProbe {
        session: Mutex<Option<std::sync::Weak<Session>>>,
        calls: AtomicU32,
        reentry_ok: AtomicU32,
        post_ok: AtomicU32,
        last_stopping: AtomicU32,
        last_wake_seq: AtomicU64,
        reenter_posts: AtomicU32,
    }

    impl WakeProbe {
        fn new(session: &Arc<Session>, reenter_posts: u32) -> Arc<Self> {
            Arc::new(Self {
                session: Mutex::new(Some(Arc::downgrade(session))),
                calls: AtomicU32::new(0),
                reentry_ok: AtomicU32::new(0),
                post_ok: AtomicU32::new(0),
                last_stopping: AtomicU32::new(0),
                last_wake_seq: AtomicU64::new(0),
                reenter_posts: AtomicU32::new(reenter_posts),
            })
        }
    }

    extern "C" fn probe_wake(context: *mut c_void) {
        let probe = unsafe { &*(context as *const WakeProbe) };
        probe.calls.fetch_add(1, Ordering::SeqCst);
        let session = probe
            .session
            .lock()
            .unwrap()
            .as_ref()
            .and_then(std::sync::Weak::upgrade);
        let Some(session) = session else {
            return;
        };
        let stopping = session.stopping();
        let wake_seq = session.wake_seq();
        probe
            .last_stopping
            .store(u32::from(stopping), Ordering::SeqCst);
        probe.last_wake_seq.store(wake_seq, Ordering::SeqCst);
        probe.reentry_ok.fetch_add(1, Ordering::SeqCst);
        if probe
            .reenter_posts
            .fetch_update(Ordering::SeqCst, Ordering::SeqCst, |remaining| {
                remaining.checked_sub(1)
            })
            .is_ok()
        {
            let extra = event(EventType::PointerMove, 9.0);
            if post(&session, &extra) == POST_OK {
                probe.post_ok.fetch_add(1, Ordering::SeqCst);
            }
        }
    }

    #[test]
    fn waker_notified_outside_lock_and_cleared_on_destroy() {
        let (session, ctx, _) = make_session();
        let probe = WakeProbe::new(&session, 0);
        let probe_ptr = Arc::as_ptr(&probe) as *mut c_void;
        assert_eq!(session.set_waker(Some(probe_wake), probe_ptr), SUCCESS);

        let worker_session = session.clone();
        let posted = thread::spawn(move || {
            post(&worker_session, &event(EventType::PointerDown, 1.0))
        })
        .join()
        .unwrap();
        assert_eq!(posted, POST_OK);
        assert_eq!(probe.calls.load(Ordering::SeqCst), 1);
        assert_eq!(probe.reentry_ok.load(Ordering::SeqCst), 1);
        assert_eq!(probe.last_stopping.load(Ordering::SeqCst), 0);
        assert_eq!(probe.last_wake_seq.load(Ordering::SeqCst), 1);

        assert_eq!(session.set_waker(None, std::ptr::null_mut()), SUCCESS);
        assert_eq!(post(&session, &event(EventType::PointerMove, 2.0)), POST_OK);
        assert_eq!(probe.calls.load(Ordering::SeqCst), 1);

        assert_eq!(session.set_waker(Some(probe_wake), probe_ptr), SUCCESS);
        let worker_session = session.clone();
        let wake_seq = thread::spawn(move || {
            worker_session.request_stop();
            worker_session.wake_seq()
        })
        .join()
        .unwrap();
        assert_eq!(probe.calls.load(Ordering::SeqCst), 2);
        assert_eq!(probe.reentry_ok.load(Ordering::SeqCst), 2);
        assert_eq!(probe.last_stopping.load(Ordering::SeqCst), 1);
        assert_eq!(probe.last_wake_seq.load(Ordering::SeqCst), wake_seq);
        assert!(session.stopping());

        let worker_session = session.clone();
        thread::spawn(move || worker_session.quit())
            .join()
            .unwrap();
        assert_eq!(probe.calls.load(Ordering::SeqCst), 3);
        assert!(!session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);

        assert_eq!(session.tick(), SUCCESS);
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        let calls_after_destroy = probe.calls.load(Ordering::SeqCst);
        assert_eq!(calls_after_destroy, 3);
        session.quit();
        session.finish();
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 3.0)),
            ERR_STALE
        );
        assert_eq!(session.set_waker(Some(probe_wake), probe_ptr), FAILURE);
        assert_eq!(probe.calls.load(Ordering::SeqCst), calls_after_destroy);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn waker_reentrant_post_is_bounded_and_safe() {
        let (session, ctx, _) = make_session();
        let probe = WakeProbe::new(&session, 1);
        let probe_ptr = Arc::as_ptr(&probe) as *mut c_void;
        assert_eq!(session.set_waker(Some(probe_wake), probe_ptr), SUCCESS);

        let worker_session = session.clone();
        let posted = thread::spawn(move || {
            post(&worker_session, &event(EventType::PointerDown, 4.0))
        })
        .join()
        .unwrap();
        assert_eq!(posted, POST_OK);
        assert_eq!(probe.calls.load(Ordering::SeqCst), 2);
        assert_eq!(probe.reentry_ok.load(Ordering::SeqCst), 2);
        assert_eq!(probe.post_ok.load(Ordering::SeqCst), 1);
        assert!(!session.stopping());

        assert_eq!(session.tick(), CONTINUE);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 2);
        assert_eq!(ctx.events.lock().unwrap().len(), 2);

        session.quit();
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        let calls_after_destroy = probe.calls.load(Ordering::SeqCst);
        assert_eq!(calls_after_destroy, 4);
        session.quit();
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 5.0)),
            ERR_STALE
        );
        assert_eq!(probe.calls.load(Ordering::SeqCst), calls_after_destroy);
    }

    #[derive(Clone)]
    struct CapturedQueueEvent {
        event: EngineEvent,
        now_ns: u64,
        pending_quit: Option<u32>,
    }

    struct QueueCaptureLog {
        events: Mutex<Vec<CapturedQueueEvent>>,
        max_delay_ns: AtomicU64,
        last_delay_ns: AtomicU64,
    }

    impl QueueCaptureLog {
        fn new() -> Arc<Self> {
            Arc::new(Self {
                events: Mutex::new(Vec::new()),
                max_delay_ns: AtomicU64::new(0),
                last_delay_ns: AtomicU64::new(0),
            })
        }

        fn events(&self) -> Vec<CapturedQueueEvent> {
            self.events.lock().unwrap().clone()
        }
    }

    fn install_queue_capture(
        ctx: &Arc<TestCtx>,
        clock: Arc<ManualClock>,
        log: Arc<QueueCaptureLog>,
    ) {
        *ctx.on_handle.lock().unwrap() = Some(Arc::new(move |_ctx, session, event| {
            let now_ns = clock.now_ns();
            let delay_ns = crate::scheduler::queue_delay_ns(now_ns, event.timestamp_ns);
            log.last_delay_ns.store(delay_ns, Ordering::SeqCst);
            log.max_delay_ns.fetch_max(delay_ns, Ordering::SeqCst);
            let pending_quit = if event.r#type == EventType::Close {
                Some(session.pending_quit())
            } else {
                None
            };
            log.events.lock().unwrap().push(CapturedQueueEvent {
                event: event.clone(),
                now_ns,
                pending_quit,
            });
            CONTINUE
        }));
    }

    fn queue_len(session: &Session) -> usize {
        session.state.lock().unwrap().queue.len()
    }

    fn sample_queue_peak(session: &Session, peak: &AtomicU64) {
        peak.fetch_max(queue_len(session) as u64, Ordering::SeqCst);
    }

    fn make_pointer_step(
        producer: u32,
        seq: u32,
        pointer_id: u32,
        kind: EventType,
        phase: InputPhase,
    ) -> EngineEvent {
        let mut event = EngineEvent::new(kind);
        event.device_id = producer;
        event.pointer_id = pointer_id;
        event.phase = phase;
        event.x = seq as f32;
        event
    }

    fn build_producer_script(producer: u32, cycles: u32) -> Vec<EngineEvent> {
        const TEXT_PREFIX: &[u8] = b"\xe6\xb5\x8b\xe8\xaf\x95\xe6\x97\xa5\xe6\x9c\xac";
        let mut events = Vec::new();
        let mut seq = 0u32;
        let next_seq = |seq: &mut u32| {
            let value = *seq;
            *seq += 1;
            value
        };
        for cycle in 0..cycles {
            let pointer_id = 1 + (cycle % 4);
            let down_seq = next_seq(&mut seq);
            events.push(make_pointer_step(
                producer,
                down_seq,
                pointer_id,
                EventType::PointerDown,
                InputPhase::Down,
            ));
            for _ in 0..8 {
                let move_seq = next_seq(&mut seq);
                events.push(make_pointer_step(
                    producer,
                    move_seq,
                    pointer_id,
                    EventType::PointerMove,
                    InputPhase::Move,
                ));
            }
            let release_seq = next_seq(&mut seq);
            let (release_kind, release_phase) = if cycle % 2 == 0 {
                (EventType::PointerUp, InputPhase::Up)
            } else {
                (EventType::PointerCancel, InputPhase::Cancel)
            };
            events.push(make_pointer_step(
                producer,
                release_seq,
                pointer_id,
                release_kind,
                release_phase,
            ));

            let keycode = 4 + (cycle % 26) as i32;
            let scancode = 30 + (cycle % 26) as i32;
            let key_down_seq = next_seq(&mut seq);
            let mut key_down = EngineEvent::new(EventType::KeyDown);
            key_down.device_id = producer;
            key_down.keycode = keycode;
            key_down.scancode = scancode;
            key_down.x = key_down_seq as f32;
            events.push(key_down);
            let key_up_seq = next_seq(&mut seq);
            let mut key_up = EngineEvent::new(EventType::KeyUp);
            key_up.device_id = producer;
            key_up.keycode = keycode;
            key_up.scancode = scancode;
            key_up.x = key_up_seq as f32;
            events.push(key_up);

            if cycle % 3 == 0 {
                let text_seq = next_seq(&mut seq);
                let mut text = EngineEvent::new(EventType::TextInput);
                text.device_id = producer;
                text.x = text_seq as f32;
                text.text = TEXT_PREFIX.to_vec();
                text.text
                    .extend_from_slice(format!(":{producer}:{cycle}").as_bytes());
                events.push(text);
            }
            if cycle % 30 == 29 {
                let close_seq = next_seq(&mut seq);
                let mut close = EngineEvent::new(EventType::Close);
                close.device_id = producer;
                close.x = close_seq as f32;
                events.push(close);
            }
        }
        events
    }

    #[test]
    fn event_queue_sustained_injection_metrics_and_order() {
        const WORKERS: usize = 4;
        const CYCLES: u32 = 120;
        const FRAME_NS: u64 = 16_000_000;

        let (session, ctx, manual) =
            make_session_with_manual(Arc::new(ManualClock::new(1_000_000_000)));
        let capture = QueueCaptureLog::new();
        install_queue_capture(&ctx, manual.clone(), capture.clone());

        let scripts: Vec<Vec<EngineEvent>> = (0..WORKERS as u32)
            .map(|producer| build_producer_script(producer, CYCLES))
            .collect();
        let total_events: usize = scripts.iter().map(Vec::len).sum();
        assert!((4000..=8000).contains(&total_events));
        let expected_close_total: usize = scripts
            .iter()
            .map(|script| {
                script
                    .iter()
                    .filter(|event| event.r#type == EventType::Close)
                    .count()
            })
            .sum();
        assert!(expected_close_total > 0);

        let enqueue_lock = Arc::new(Mutex::new(()));
        let posted_order = Arc::new(Mutex::new(Vec::with_capacity(total_events)));
        let peak = Arc::new(AtomicU64::new(0));
        let posted_count = Arc::new(AtomicU32::new(0));
        let finished = Arc::new(AtomicU32::new(0));
        let failures = Arc::new(AtomicU32::new(0));
        let mut workers = Vec::with_capacity(WORKERS);
        for worker in 0..WORKERS {
            let session = session.clone();
            let clock = manual.clone();
            let script = scripts[worker].clone();
            let enqueue_lock = enqueue_lock.clone();
            let posted_order = posted_order.clone();
            let peak = peak.clone();
            let posted_count = posted_count.clone();
            let finished = finished.clone();
            let failures = failures.clone();
            workers.push(thread::spawn(move || {
                for mut queued_event in script {
                    let guard = enqueue_lock.lock().unwrap();
                    queued_event.timestamp_ns = clock.now_ns();
                    let result = post(&session, &queued_event);
                    if result == POST_OK {
                        posted_order
                            .lock()
                            .unwrap()
                            .push((queued_event.device_id, queued_event.x as u32));
                        sample_queue_peak(&session, &peak);
                        posted_count.fetch_add(1, Ordering::SeqCst);
                    } else {
                        failures.fetch_add(1, Ordering::SeqCst);
                    }
                    drop(guard);
                    if result != POST_OK {
                        break;
                    }
                }
                finished.fetch_add(1, Ordering::SeqCst);
            }));
        }

        let mut owner_ticks = 0u64;
        while finished.load(Ordering::SeqCst) < WORKERS as u32 {
            if posted_count.load(Ordering::SeqCst) == 0 {
                thread::yield_now();
                continue;
            }
            sample_queue_peak(&session, &peak);
            manual.advance(FRAME_NS);
            assert_eq!(session.tick(), CONTINUE);
            owner_ticks += 1;
            sample_queue_peak(&session, &peak);
            thread::sleep(Duration::from_micros(100));
        }
        for worker in workers {
            worker.join().unwrap();
        }
        assert_eq!(failures.load(Ordering::SeqCst), 0);

        let mut drain_rounds = 0u64;
        while queue_len(&session) > 0 {
            sample_queue_peak(&session, &peak);
            manual.advance(FRAME_NS);
            assert_eq!(session.tick(), CONTINUE);
            owner_ticks += 1;
            drain_rounds += 1;
            assert!(drain_rounds < 64, "final drain did not converge");
        }
        assert!(drain_rounds <= 1);
        assert!(owner_ticks >= 1);

        assert_eq!(
            ctx.handle_calls.load(Ordering::SeqCst) as usize,
            total_events
        );
        assert_eq!(ctx.tick_calls.load(Ordering::SeqCst) as u64, owner_ticks);
        assert_eq!(queue_len(&session), 0);
        assert_eq!(session.pending_quit(), 0);
        assert!(!session.stopping());
        let captured = capture.events();
        assert_eq!(captured.len(), total_events);

        let expected_order = posted_order.lock().unwrap().clone();
        assert_eq!(expected_order.len(), total_events);
        let captured_ids: Vec<(u32, u32)> = captured
            .iter()
            .map(|captured| (captured.event.device_id, captured.event.x as u32))
            .collect();
        assert_eq!(captured_ids, expected_order);
        for pair in captured.windows(2) {
            assert!(pair[0].event.timestamp_ns <= pair[1].event.timestamp_ns);
        }
        for producer in 0..WORKERS {
            let actual: Vec<&CapturedQueueEvent> = captured
                .iter()
                .filter(|captured| captured.event.device_id == producer as u32)
                .collect();
            let expected_script = &scripts[producer];
            assert_eq!(actual.len(), expected_script.len());
            for (index, (got, want)) in actual.iter().zip(expected_script.iter()).enumerate() {
                let mut got_event = got.event.clone();
                got_event.timestamp_ns = 0;
                assert_eq!(&got_event, want, "producer {producer} index {index}");
            }
        }

        let close_total = captured
            .iter()
            .filter(|captured| captured.event.r#type == EventType::Close)
            .count();
        assert_eq!(close_total, expected_close_total);
        let mut closes_after = close_total;
        for captured_event in &captured {
            assert!(captured_event.event.timestamp_ns > 0);
            assert!(captured_event.now_ns >= captured_event.event.timestamp_ns);
            if captured_event.event.r#type == EventType::Close {
                closes_after -= 1;
                let pending = captured_event
                    .pending_quit
                    .expect("close pending recorded");
                assert!(pending as usize <= closes_after);
            } else {
                assert_eq!(captured_event.pending_quit, None);
            }
        }

        let max_delay = capture.max_delay_ns.load(Ordering::SeqCst);
        let last_delay = capture.last_delay_ns.load(Ordering::SeqCst);
        let recomputed_max = captured
            .iter()
            .map(|captured| {
                crate::scheduler::queue_delay_ns(captured.now_ns, captured.event.timestamp_ns)
            })
            .max()
            .unwrap_or(0);
        let last_captured = captured.last().expect("captured events");
        let recomputed_last = crate::scheduler::queue_delay_ns(
            last_captured.now_ns,
            last_captured.event.timestamp_ns,
        );
        assert_eq!(max_delay, recomputed_max);
        assert_eq!(last_delay, recomputed_last);
        assert!(max_delay >= FRAME_NS);
        assert!(max_delay <= owner_ticks * FRAME_NS);
        let stats = session.with_scheduler(|scheduler| scheduler.stats());
        assert_eq!(stats.queue_delay_max_ns, max_delay);
        assert_eq!(stats.queue_delay_last_ns, last_delay);

        let peak_observed = peak.load(Ordering::SeqCst);
        assert!(peak_observed > 0);
        assert!(peak_observed <= total_events as u64);
        println!(
            "event_queue sustained: events={} peak_sampled={} oldest_delay_ms={:.3} \
             oldest_delay_ns={} frames={} tick_callbacks={} drain_rounds={} closes={}",
            total_events,
            peak_observed,
            max_delay as f64 / 1_000_000.0,
            max_delay,
            owner_ticks,
            ctx.tick_calls.load(Ordering::SeqCst),
            drain_rounds,
            close_total
        );

        let handled_before_quit = ctx.handle_calls.load(Ordering::SeqCst);
        session.quit();
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), handled_before_quit);
        assert_eq!(queue_len(&session), 0);
        assert_eq!(session.pending_quit(), 0);
        assert!(session.stopping());
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 1.0)),
            ERR_STALE
        );
        assert_eq!(session.tick(), FAILURE);
        assert_eq!(
            owner_event(&session, &event(EventType::KeyDown, 1.0)),
            FAILURE
        );
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn event_queue_extreme_burst_drains_without_loss() {
        const MOVE_COUNT: usize = 20_000;
        const BASE_NS: u64 = 1_000_000_000;
        const STEP_NS: u64 = 10_000;
        const EXTRA_DELAY_NS: u64 = 16_000_000;

        let (session, ctx, manual) = make_session_with_manual(Arc::new(ManualClock::new(0)));
        let capture = QueueCaptureLog::new();
        install_queue_capture(&ctx, manual.clone(), capture.clone());

        let mut batch: Vec<EngineEvent> = Vec::new();
        let push_moves = |events: &mut Vec<EngineEvent>, count: usize| {
            for _ in 0..count {
                let index = events.len();
                let mut move_event = EngineEvent::new(EventType::PointerMove);
                move_event.device_id = 9;
                move_event.pointer_id = 2;
                move_event.phase = InputPhase::Move;
                move_event.x = index as f32;
                events.push(move_event);
            }
        };
        let push_event = |events: &mut Vec<EngineEvent>, mut queued_event: EngineEvent| {
            queued_event.x = events.len() as f32;
            events.push(queued_event);
        };

        let mut down = EngineEvent::new(EventType::PointerDown);
        down.device_id = 9;
        down.pointer_id = 2;
        down.phase = InputPhase::Down;
        push_event(&mut batch, down);
        push_moves(&mut batch, 4000);
        let mut key_down = EngineEvent::new(EventType::KeyDown);
        key_down.device_id = 9;
        key_down.keycode = 7;
        key_down.scancode = 33;
        push_event(&mut batch, key_down);
        let mut text = EngineEvent::new(EventType::TextInput);
        text.device_id = 9;
        let mut text_bytes = b"\xe6\xb5\x8b\xe8\xaf\x95\xe6\x97\xa5\xe6\x9c\xac".to_vec();
        text_bytes.extend_from_slice(b"-extreme-0");
        text.text = text_bytes;
        push_event(&mut batch, text);
        push_moves(&mut batch, 8000);
        let mut close_one = EngineEvent::new(EventType::Close);
        close_one.device_id = 9;
        push_event(&mut batch, close_one);
        push_moves(&mut batch, 8000);
        let mut key_up = EngineEvent::new(EventType::KeyUp);
        key_up.device_id = 9;
        key_up.keycode = 7;
        key_up.scancode = 33;
        push_event(&mut batch, key_up);
        let mut up = EngineEvent::new(EventType::PointerUp);
        up.device_id = 9;
        up.pointer_id = 2;
        up.phase = InputPhase::Up;
        push_event(&mut batch, up);
        let mut close_two = EngineEvent::new(EventType::Close);
        close_two.device_id = 9;
        push_event(&mut batch, close_two);

        let move_events = batch
            .iter()
            .filter(|queued_event| queued_event.r#type == EventType::PointerMove)
            .count();
        assert_eq!(move_events, MOVE_COUNT);
        assert_eq!(batch.len(), MOVE_COUNT + 7);

        for (index, queued_event) in batch.iter_mut().enumerate() {
            let timestamp_ns = BASE_NS + index as u64 * STEP_NS;
            manual.set(timestamp_ns);
            queued_event.timestamp_ns = timestamp_ns;
            assert_eq!(post(&session, queued_event), POST_OK);
        }
        let peak_exact = queue_len(&session);
        assert_eq!(peak_exact, batch.len());
        assert_eq!(session.pending_quit(), 2);
        assert!(!session.stopping());

        manual.advance(EXTRA_DELAY_NS);
        let final_clock = manual.now_ns();
        let mut drain_ticks = 0u64;
        while queue_len(&session) > 0 {
            assert_eq!(session.tick(), CONTINUE);
            drain_ticks += 1;
            assert!(drain_ticks < 8, "burst drain did not converge");
        }
        assert_eq!(drain_ticks, 1);
        assert_eq!(queue_len(&session), 0);
        assert_eq!(
            ctx.handle_calls.load(Ordering::SeqCst) as usize,
            batch.len()
        );
        assert_eq!(ctx.tick_calls.load(Ordering::SeqCst), 1);
        assert_eq!(session.pending_quit(), 0);
        assert!(!session.stopping());

        let captured = capture.events();
        assert_eq!(captured.len(), batch.len());
        let mut closes_after = 2usize;
        for (index, captured_event) in captured.iter().enumerate() {
            assert_eq!(captured_event.event, batch[index], "burst index {index}");
            assert_eq!(captured_event.now_ns, final_clock);
            if captured_event.event.r#type == EventType::Close {
                closes_after -= 1;
                assert_eq!(captured_event.pending_quit, Some(closes_after as u32));
            } else {
                assert_eq!(captured_event.pending_quit, None);
            }
        }
        assert_eq!(closes_after, 0);

        let expected_max_delay = crate::scheduler::queue_delay_ns(
            final_clock,
            batch.first().expect("first event").timestamp_ns,
        );
        let expected_last_delay = crate::scheduler::queue_delay_ns(
            final_clock,
            batch.last().expect("last event").timestamp_ns,
        );
        assert_eq!(
            expected_max_delay,
            EXTRA_DELAY_NS + (batch.len() as u64 - 1) * STEP_NS
        );
        assert_eq!(expected_last_delay, EXTRA_DELAY_NS);
        assert_eq!(
            capture.max_delay_ns.load(Ordering::SeqCst),
            expected_max_delay
        );
        assert_eq!(
            capture.last_delay_ns.load(Ordering::SeqCst),
            expected_last_delay
        );
        let stats = session.with_scheduler(|scheduler| scheduler.stats());
        assert_eq!(stats.queue_delay_max_ns, expected_max_delay);
        assert_eq!(stats.queue_delay_last_ns, expected_last_delay);

        println!(
            "event_queue burst: events={} moves={} peak_exact={} oldest_delay_ms={:.3} \
             oldest_delay_ns={} drain_ticks={} closes={}",
            batch.len(),
            move_events,
            peak_exact,
            expected_max_delay as f64 / 1_000_000.0,
            expected_max_delay,
            drain_ticks,
            2
        );

        let handled_before_quit = ctx.handle_calls.load(Ordering::SeqCst);
        session.quit();
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), handled_before_quit);
        assert_eq!(queue_len(&session), 0);
        assert_eq!(session.pending_quit(), 0);
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 1.0)),
            ERR_STALE
        );
        assert_eq!(session.tick(), FAILURE);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
    }

    #[test]
    fn event_queue_quit_clears_large_backlog_without_callbacks() {
        let backlog = build_producer_script(0, 100);
        let close_count = backlog
            .iter()
            .filter(|queued_event| queued_event.r#type == EventType::Close)
            .count();
        assert!(backlog.len() > 1000);
        assert!(close_count > 0);

        let (session, ctx, manual) =
            make_session_with_manual(Arc::new(ManualClock::new(1_000_000_000)));
        let mut timestamp_ns = manual.now_ns();
        for script_event in &backlog {
            let mut queued_event = script_event.clone();
            timestamp_ns += 1_000;
            manual.set(timestamp_ns);
            queued_event.timestamp_ns = timestamp_ns;
            assert_eq!(post(&session, &queued_event), POST_OK);
        }
        assert_eq!(queue_len(&session), backlog.len());
        assert_eq!(session.pending_quit(), close_count as u32);
        assert!(!session.stopping());
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 0);

        session.quit();
        assert!(session.is_destroyed());
        assert!(session.stopping());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 0);
        assert_eq!(session.pending_quit(), 0);
        {
            let state = session.state.lock().unwrap();
            assert!(state.queue.is_empty());
            assert_eq!(state.queued_quits, 0);
        }
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 1.0)),
            ERR_STALE
        );
        assert_eq!(session.tick(), FAILURE);
        assert_eq!(
            owner_event(&session, &event(EventType::KeyDown, 1.0)),
            FAILURE
        );
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        println!(
            "event_queue quit backlog: queued={} closes={} callbacks={} destroy={}",
            backlog.len(),
            close_count,
            ctx.handle_calls.load(Ordering::SeqCst),
            ctx.destroy_calls.load(Ordering::SeqCst)
        );

        let (session, ctx, manual) =
            make_session_with_manual(Arc::new(ManualClock::new(2_000_000_000)));
        let handled = Arc::new(AtomicU32::new(0));
        {
            let handled = handled.clone();
            *ctx.on_handle.lock().unwrap() = Some(Arc::new(move |_ctx, session, _event| {
                if handled.fetch_add(1, Ordering::SeqCst) == 0 {
                    session.request_stop();
                }
                CONTINUE
            }));
        }
        let mut timestamp_ns = manual.now_ns();
        for script_event in &backlog {
            let mut queued_event = script_event.clone();
            timestamp_ns += 1_000;
            manual.set(timestamp_ns);
            queued_event.timestamp_ns = timestamp_ns;
            assert_eq!(post(&session, &queued_event), POST_OK);
        }
        assert_eq!(queue_len(&session), backlog.len());
        assert_eq!(session.pending_quit(), close_count as u32);
        assert_eq!(session.tick(), SUCCESS);
        assert!(session.stopping());
        assert!(!session.is_destroyed());
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 0);
        assert_eq!(queue_len(&session), backlog.len() - 1);
        assert_eq!(session.pending_quit(), close_count as u32);
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 9.0)),
            ERR_STOPPING
        );

        session.quit();
        assert!(session.is_destroyed());
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        assert_eq!(ctx.handle_calls.load(Ordering::SeqCst), 1);
        assert_eq!(session.pending_quit(), 0);
        {
            let state = session.state.lock().unwrap();
            assert!(state.queue.is_empty());
            assert_eq!(state.queued_quits, 0);
        }
        assert_eq!(
            post(&session, &event(EventType::PointerMove, 1.0)),
            ERR_STALE
        );
        assert_eq!(session.tick(), FAILURE);
        assert_eq!(
            owner_event(&session, &event(EventType::KeyDown, 1.0)),
            FAILURE
        );
        assert_eq!(ctx.destroy_calls.load(Ordering::SeqCst), 1);
        println!(
            "event_queue quit backlog partial: queued={} closes={} callbacks={} destroy={}",
            backlog.len() - 1,
            close_count,
            ctx.handle_calls.load(Ordering::SeqCst),
            ctx.destroy_calls.load(Ordering::SeqCst)
        );
    }
}
