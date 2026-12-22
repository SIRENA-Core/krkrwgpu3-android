//! Frame scheduling decisions, retry state and statistics.
//!
//! The scheduler is a pure state machine driven by explicit monotonic
//! `now_ns` values. Production code passes `platform::NowNs()` through the C
//! ABI; tests drive it from [`ManualClock`] timestamps. No C++ callback is
//! ever invoked while a scheduler lock is held.

use crate::clock::Clock;

pub const PRESENT_INTERVAL_NS: u64 = 500_000_000;
pub const RETRY_SHORT_DELAY_MS: u32 = 16;
pub const RETRY_BACKOFF_DELAY_MS: u32 = 500;
pub const RETRY_WAIT_DELAY_MS: u32 = 8;
pub const BACKGROUND_WAIT_MS: u32 = 8;
pub const SIZE_INVALID_WAIT_MS: u32 = 16;
pub const PRESENT_SKIP_WAIT_MS: u32 = 1;
pub const OCCLUDED_WAIT_MS: u32 = 16;
pub const OCCLUDED_RETRY_MS: u32 = 200;
pub const MAX_PRESENT_FAILURES: u32 = 9;
pub const MAX_WAIT_MS: u32 = 16;
pub const MAX_QUEUE_DELAY_NS: u64 = 60_000_000_000;

pub const FLAG_TERMINATE_REQUESTED: u32 = 1 << 0;
pub const FLAG_OUTPUT_FAILED: u32 = 1 << 1;
pub const FLAG_PRESENTING: u32 = 1 << 2;
pub const FLAG_IN_BACKGROUND: u32 = 1 << 3;
pub const FLAG_GL_CONTEXT_LOST: u32 = 1 << 4;
pub const FLAG_SIZE_INVALID: u32 = 1 << 5;
pub const FLAG_MASK: u32 = FLAG_TERMINATE_REQUESTED
    | FLAG_OUTPUT_FAILED
    | FLAG_PRESENTING
    | FLAG_IN_BACKGROUND
    | FLAG_GL_CONTEXT_LOST
    | FLAG_SIZE_INVALID;

pub const MS_NS: u64 = 1_000_000;

/// Enter decision. Discriminants match `KR_SCHED_ACTION_*` in RustBridge.h.
#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EnterAction {
    Advance = 0,
    Wait = 1,
    TerminateSuccess = 2,
    Fail = 3,
}

/// Decision/report reason. Discriminants match `KR_SCHED_REASON_*` in RustBridge.h.
#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Reason {
    None = 0,
    OutputFailed = 1,
    Terminate = 2,
    Presenting = 3,
    Background = 4,
    RetryWait = 5,
    GlContextLost = 6,
    SizeInvalid = 7,
    Advance = 8,
    KeepAliveSkip = 9,
    RequestedPresent = 10,
    KeepAlivePresent = 11,
    FirstPresent = 12,
    NoWindow = 13,
    Fatal = 14,
    Occluded = 15,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RetryReason {
    None,
    Present,
    Fatal,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct EnterPlan {
    pub action: EnterAction,
    pub wait_ms: u32,
    pub request_present: bool,
    pub reason: Reason,
    pub advance: bool,
    pub next_deadline_ns: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PresentPlan {
    pub present: bool,
    pub wait_ms: u32,
    pub reason: Reason,
    pub next_deadline_ns: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct RetryOut {
    pub first_warning: bool,
    pub fail: bool,
    pub delay_ms: u32,
    pub attempts: u32,
    pub next_deadline_ns: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct SchedStats {
    pub rounds: u64,
    pub presents: u64,
    pub retry_attempts: u64,
    pub failed_presents: u64,
    pub advance_last_ns: u64,
    pub advance_total_ns: u64,
    pub advance_max_ns: u64,
    pub queue_delay_last_ns: u64,
    pub queue_delay_max_ns: u64,
    pub last_reason: u32,
    pub pending_wait_ms: u32,
    pub background: bool,
    pub next_deadline_ns: u64,
    pub last_present_ns: u64,
    pub last_wait_ms: u32,
}

pub struct Scheduler {
    round_count: u64,
    present_count: u64,
    retry_attempts: u64,
    failed_presents: u32,
    retry_at_ns: Option<u64>,
    retry_reason: RetryReason,
    last_present_ns: Option<u64>,
    last_generation: u64,
    advance_last_ns: u64,
    advance_total_ns: u64,
    advance_max_ns: u64,
    queue_delay_last_ns: u64,
    queue_delay_max_ns: u64,
    last_reason: Reason,
    next_deadline_ns: u64,
    last_wait_ms: u32,
    occluded_until_ns: Option<u64>,
    background: bool,
    fatal: bool,
    stopped: bool,
}

impl Scheduler {
    pub fn new() -> Self {
        Self {
            round_count: 0,
            present_count: 0,
            retry_attempts: 0,
            failed_presents: 0,
            retry_at_ns: None,
            retry_reason: RetryReason::None,
            last_present_ns: None,
            last_generation: 0,
            advance_last_ns: 0,
            advance_total_ns: 0,
            advance_max_ns: 0,
            queue_delay_last_ns: 0,
            queue_delay_max_ns: 0,
            last_reason: Reason::None,
            next_deadline_ns: 0,
            last_wait_ms: 0,
            occluded_until_ns: None,
            background: false,
            fatal: false,
            stopped: false,
        }
    }

    /// Decide what the next entry into the engine should do.
    ///
    /// Priority mirrors the original `TickEngine` order:
    /// output failure, termination, presentation re-entry, background,
    /// pending present retry, GL context loss, invalid drawable size, else
    /// advance. `advance` is false while failed presents are still pending so
    /// a retry does not re-run script logic.
    pub fn plan_enter(&mut self, now_ns: u64, flags: u32) -> EnterPlan {
        self.round_count = self.round_count.saturating_add(1);
        self.background = flags & FLAG_IN_BACKGROUND != 0;
        if flags & FLAG_OUTPUT_FAILED != 0 {
            return self.enter_plan(
                EnterAction::Fail,
                Reason::OutputFailed,
                0,
                false,
                false,
                now_ns,
            );
        }
        if self.fatal {
            return self.enter_plan(EnterAction::Fail, Reason::Fatal, 0, false, false, now_ns);
        }
        if self.stopped {
            return self.enter_plan(
                EnterAction::TerminateSuccess,
                Reason::Terminate,
                0,
                false,
                false,
                now_ns,
            );
        }
        if flags & FLAG_TERMINATE_REQUESTED != 0 {
            return self.enter_plan(
                EnterAction::TerminateSuccess,
                Reason::Terminate,
                0,
                false,
                false,
                now_ns,
            );
        }
        if flags & FLAG_PRESENTING != 0 {
            return self.enter_plan(EnterAction::Wait, Reason::Presenting, 0, false, false, now_ns);
        }
        if flags & FLAG_IN_BACKGROUND != 0 {
            return self.enter_plan(
                EnterAction::Wait,
                Reason::Background,
                BACKGROUND_WAIT_MS,
                false,
                false,
                now_ns.saturating_add(u64::from(BACKGROUND_WAIT_MS) * MS_NS),
            );
        }
        if let Some(retry_at) = self.retry_at_ns
            && now_ns < retry_at
        {
            return self.enter_plan(
                EnterAction::Wait,
                Reason::RetryWait,
                RETRY_WAIT_DELAY_MS,
                false,
                false,
                retry_at,
            );
        }
        if flags & FLAG_GL_CONTEXT_LOST != 0 {
            return self.enter_plan(
                EnterAction::Fail,
                Reason::GlContextLost,
                0,
                false,
                false,
                now_ns,
            );
        }
        if flags & FLAG_SIZE_INVALID != 0 {
            return self.enter_plan(
                EnterAction::Wait,
                Reason::SizeInvalid,
                SIZE_INVALID_WAIT_MS,
                true,
                false,
                now_ns.saturating_add(u64::from(SIZE_INVALID_WAIT_MS) * MS_NS),
            );
        }
        let advance = self.failed_presents == 0;
        self.enter_plan(EnterAction::Advance, Reason::Advance, 0, false, advance, now_ns)
    }

    fn enter_plan(
        &mut self,
        action: EnterAction,
        reason: Reason,
        wait_ms: u32,
        request_present: bool,
        advance: bool,
        next_deadline_ns: u64,
    ) -> EnterPlan {
        self.last_reason = reason;
        self.last_wait_ms = wait_ms;
        self.next_deadline_ns = next_deadline_ns;
        EnterPlan {
            action,
            wait_ms,
            request_present,
            reason,
            advance,
            next_deadline_ns,
        }
    }

    /// Decide whether to render and present the current frame.
    pub fn plan_present(
        &mut self,
        now_ns: u64,
        requested: bool,
        surface_ready: bool,
    ) -> PresentPlan {
        // While the surface is occluded, skip rendering with a short bounded
        // wait instead of re-presenting every tick at 0 ms. An explicit present
        // request must not bypass this: an animating scene requests presents
        // every tick, which would otherwise spin at full speed while covered.
        // After the bounded window a single visibility probe resumes.
        if let Some(until) = self.occluded_until_ns {
            if now_ns < until {
                self.last_reason = Reason::Occluded;
                self.last_wait_ms = OCCLUDED_WAIT_MS;
                self.next_deadline_ns = until;
                return PresentPlan {
                    present: false,
                    wait_ms: OCCLUDED_WAIT_MS,
                    reason: Reason::Occluded,
                    next_deadline_ns: until,
                };
            }
            self.occluded_until_ns = None;
            let reason = if requested {
                Reason::RequestedPresent
            } else {
                Reason::KeepAlivePresent
            };
            self.last_reason = reason;
            self.last_wait_ms = 0;
            self.next_deadline_ns = now_ns;
            return PresentPlan {
                present: true,
                wait_ms: 0,
                reason,
                next_deadline_ns: now_ns,
            };
        }
        let first = self.last_present_ns.is_none();
        let keep_alive_due = match self.last_present_ns {
            None => true,
            Some(last) => now_ns.saturating_sub(last) >= PRESENT_INTERVAL_NS,
        };
        let present = requested || !surface_ready || keep_alive_due;
        let reason = if requested {
            Reason::RequestedPresent
        } else if first {
            Reason::FirstPresent
        } else if !surface_ready {
            Reason::RequestedPresent
        } else if keep_alive_due {
            Reason::KeepAlivePresent
        } else {
            Reason::KeepAliveSkip
        };
        let (wait_ms, next_deadline_ns) = if present {
            (0, now_ns)
        } else {
            let deadline = self
                .last_present_ns
                .unwrap_or(now_ns)
                .saturating_add(PRESENT_INTERVAL_NS);
            (PRESENT_SKIP_WAIT_MS, deadline)
        };
        self.last_reason = reason;
        self.last_wait_ms = wait_ms;
        self.next_deadline_ns = next_deadline_ns;
        PresentPlan {
            present,
            wait_ms,
            reason,
            next_deadline_ns,
        }
    }

    /// Record that the surface could not be presented because it is occluded.
    /// This is neither a successful present nor a failed present; rendering is
    /// skipped for a bounded window and then probed again.
    pub fn report_occluded(&mut self, now_ns: u64, generation: u64) {
        let until = now_ns.saturating_add(u64::from(OCCLUDED_RETRY_MS) * MS_NS);
        self.occluded_until_ns = Some(until);
        self.last_generation = generation;
        self.last_reason = Reason::Occluded;
        self.last_wait_ms = OCCLUDED_WAIT_MS;
        self.next_deadline_ns = until;
    }

    /// Reset retry accounting when the output generation changes. Returns
    /// whether the generation differed from the last recorded one.
    pub fn note_generation(&mut self, generation: u64, _now_ns: u64) -> bool {
        if generation == self.last_generation {
            return false;
        }
        self.last_generation = generation;
        self.failed_presents = 0;
        self.retry_at_ns = None;
        self.retry_reason = RetryReason::None;
        self.occluded_until_ns = None;
        true
    }

    /// Record a successful present. Returns the number of failed attempts
    /// recovered by this present and clears retry state.
    pub fn report_presented(&mut self, now_ns: u64, generation: u64) -> u32 {
        let recovered = self.failed_presents;
        self.failed_presents = 0;
        self.retry_at_ns = None;
        self.retry_reason = RetryReason::None;
        self.last_present_ns = Some(now_ns);
        self.last_generation = generation;
        self.present_count = self.present_count.saturating_add(1);
        self.occluded_until_ns = None;
        self.next_deadline_ns = now_ns.saturating_add(PRESENT_INTERVAL_NS);
        self.last_wait_ms = 0;
        recovered
    }

    /// Record a failed present attempt and compute the next retry window.
    /// The first two attempts wait 16 ms, later ones 500 ms; the ninth fails.
    pub fn report_retry(&mut self, now_ns: u64) -> RetryOut {
        self.failed_presents = self.failed_presents.saturating_add(1);
        self.retry_attempts = self.retry_attempts.saturating_add(1);
        let attempts = self.failed_presents;
        let first_warning = attempts == 1;
        let fail = attempts >= MAX_PRESENT_FAILURES;
        let delay_ms = if attempts < 3 {
            RETRY_SHORT_DELAY_MS
        } else {
            RETRY_BACKOFF_DELAY_MS
        };
        let retry_at = now_ns.saturating_add(u64::from(delay_ms) * MS_NS);
        self.retry_at_ns = Some(retry_at);
        self.retry_reason = RetryReason::Present;
        self.next_deadline_ns = retry_at;
        self.last_wait_ms = 0;
        RetryOut {
            first_warning,
            fail,
            delay_ms,
            attempts,
            next_deadline_ns: retry_at,
        }
    }

    /// Record a present that had no drawable window yet. This is distinct
    /// from a submission failure and does not advance retry accounting.
    pub fn report_no_window(&mut self, now_ns: u64) {
        self.occluded_until_ns = None;
        self.last_reason = Reason::NoWindow;
        self.last_wait_ms = 0;
        self.next_deadline_ns = now_ns;
    }

    /// Record a fatal output error.
    pub fn report_fatal(&mut self, now_ns: u64) {
        self.fatal = true;
        self.retry_at_ns = None;
        self.retry_reason = RetryReason::Fatal;
        self.last_reason = Reason::Fatal;
        self.last_wait_ms = 0;
        self.next_deadline_ns = now_ns;
    }

    pub fn note_advance(&mut self, duration_ns: u64) {
        self.advance_last_ns = duration_ns;
        self.advance_total_ns = self.advance_total_ns.saturating_add(duration_ns);
        if duration_ns > self.advance_max_ns {
            self.advance_max_ns = duration_ns;
        }
    }

    pub fn note_queue_delay(&mut self, delay_ns: u64) {
        self.queue_delay_last_ns = delay_ns;
        if delay_ns > self.queue_delay_max_ns {
            self.queue_delay_max_ns = delay_ns;
        }
    }

    pub fn note_external_wait(&mut self, wait_ms: u32) {
        self.last_wait_ms = wait_ms;
    }

    /// Mark the session stopped so pending decisions converge immediately.
    pub fn note_stop(&mut self, now_ns: u64) {
        self.stopped = true;
        self.last_wait_ms = 0;
        self.next_deadline_ns = now_ns;
    }

    /// Bounded wait requested by the active loop; never blocks indefinitely.
    pub fn next_wait_ms(&self) -> u32 {
        if self.stopped || self.fatal {
            0
        } else {
            self.last_wait_ms.min(MAX_WAIT_MS)
        }
    }

    #[cfg_attr(not(test), allow(dead_code))]
    pub fn retry_reason(&self) -> RetryReason {
        self.retry_reason
    }

    pub fn stats(&self) -> SchedStats {
        SchedStats {
            rounds: self.round_count,
            presents: self.present_count,
            retry_attempts: self.retry_attempts,
            failed_presents: u64::from(self.failed_presents),
            advance_last_ns: self.advance_last_ns,
            advance_total_ns: self.advance_total_ns,
            advance_max_ns: self.advance_max_ns,
            queue_delay_last_ns: self.queue_delay_last_ns,
            queue_delay_max_ns: self.queue_delay_max_ns,
            last_reason: self.last_reason as u32,
            pending_wait_ms: self.next_wait_ms(),
            background: self.background,
            next_deadline_ns: self.next_deadline_ns,
            last_present_ns: self.last_present_ns.unwrap_or(0),
            last_wait_ms: self.last_wait_ms,
        }
    }
}

impl Default for Scheduler {
    fn default() -> Self {
        Self::new()
    }
}

/// Clamp an event queue delay to a plausible monotonic interval.
pub fn queue_delay_ns(now_ns: u64, timestamp_ns: u64) -> u64 {
    if timestamp_ns == 0 || timestamp_ns >= now_ns {
        return 0;
    }
    let delay = now_ns - timestamp_ns;
    if delay > MAX_QUEUE_DELAY_NS { 0 } else { delay }
}

/// No-op helper keeping the `Clock` import meaningful for callers that build
/// timestamps from a shared clock; scheduler methods take explicit `now_ns`.
#[cfg_attr(not(test), allow(dead_code))]
pub fn clock_now_ns(clock: &dyn Clock) -> u64 {
    clock.now_ns()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::clock::{Clock, ManualClock};
    use crate::event::{EngineEvent, EventType, KrEngineEvent};
    use crate::session::{CONTINUE, EngineCallbacks, Session};
    use std::ffi::{c_char, c_void};
    use std::sync::atomic::{AtomicI32, AtomicU32, Ordering};
    use std::sync::{Arc, Mutex, Weak};
    use std::thread;
    use std::time::Duration;

    fn advance_to(clock: &ManualClock, target_ns: u64) -> u64 {
        let now = clock.now_ns();
        assert!(target_ns >= now, "clock must move forward");
        clock.advance(target_ns - now);
        target_ns
    }

    #[test]
    fn initial_stats_are_zero() {
        let data = Scheduler::new().stats();
        assert_eq!(data.rounds, 0);
        assert_eq!(data.presents, 0);
        assert_eq!(data.retry_attempts, 0);
        assert_eq!(data.failed_presents, 0);
        assert_eq!(data.advance_last_ns, 0);
        assert_eq!(data.queue_delay_max_ns, 0);
        assert_eq!(data.last_reason, Reason::None as u32);
        assert_eq!(data.pending_wait_ms, 0);
        assert!(!data.background);
        assert_eq!(data.next_deadline_ns, 0);
        assert_eq!(data.last_present_ns, 0);
        assert_eq!(data.last_wait_ms, 0);
        assert_eq!(Scheduler::default().stats(), data);
    }

    #[test]
    fn enter_flags_follow_tick_engine_priority() {
        let clock = ManualClock::new(1_000_000_000);
        let now = advance_to(&clock, 1_000_000_000);
        let mut s = Scheduler::new();
        let all = FLAG_OUTPUT_FAILED
            | FLAG_TERMINATE_REQUESTED
            | FLAG_PRESENTING
            | FLAG_IN_BACKGROUND
            | FLAG_GL_CONTEXT_LOST
            | FLAG_SIZE_INVALID;

        let p = s.plan_enter(now, all);
        assert_eq!(p.action, EnterAction::Fail);
        assert_eq!(p.reason, Reason::OutputFailed);
        assert_eq!(p.wait_ms, 0);
        assert!(!p.request_present);
        assert!(!p.advance);
        assert_eq!(p.next_deadline_ns, now);
        assert!(s.stats().background);
        assert_eq!(s.stats().rounds, 1);

        let p = s.plan_enter(
            advance_to(&clock, now + 1),
            FLAG_TERMINATE_REQUESTED | FLAG_PRESENTING | FLAG_GL_CONTEXT_LOST | FLAG_SIZE_INVALID,
        );
        assert_eq!(p.action, EnterAction::TerminateSuccess);
        assert_eq!(p.reason, Reason::Terminate);
        assert_eq!(p.wait_ms, 0);
        assert!(!p.advance);
        assert_eq!(p.next_deadline_ns, now + 1);
        assert!(!s.stats().background);

        let p = s.plan_enter(now + 2, FLAG_PRESENTING | FLAG_GL_CONTEXT_LOST | FLAG_SIZE_INVALID);
        assert_eq!(p.action, EnterAction::Wait);
        assert_eq!(p.reason, Reason::Presenting);
        assert_eq!(p.wait_ms, 0);
        assert!(!p.request_present);
        assert_eq!(p.next_deadline_ns, now + 2);

        let p = s.plan_enter(now + 3, FLAG_IN_BACKGROUND | FLAG_GL_CONTEXT_LOST);
        assert_eq!(p.action, EnterAction::Wait);
        assert_eq!(p.reason, Reason::Background);
        assert_eq!(p.wait_ms, BACKGROUND_WAIT_MS);
        assert!(!p.advance);
        assert_eq!(p.next_deadline_ns, now + 3 + u64::from(BACKGROUND_WAIT_MS) * MS_NS);
        assert!(s.stats().background);

        let p = s.plan_enter(now + 10, 0);
        assert_eq!(p.action, EnterAction::Advance);
        assert_eq!(p.reason, Reason::Advance);
        assert_eq!(p.wait_ms, 0);
        assert!(p.advance);
        assert_eq!(p.next_deadline_ns, now + 10);
        assert!(!s.stats().background);

        let p = s.plan_enter(now + 20, FLAG_GL_CONTEXT_LOST | FLAG_SIZE_INVALID);
        assert_eq!(p.action, EnterAction::Fail);
        assert_eq!(p.reason, Reason::GlContextLost);
        assert_eq!(p.next_deadline_ns, now + 20);

        let p = s.plan_enter(now + 30, FLAG_SIZE_INVALID);
        assert_eq!(p.action, EnterAction::Wait);
        assert_eq!(p.reason, Reason::SizeInvalid);
        assert_eq!(p.wait_ms, SIZE_INVALID_WAIT_MS);
        assert!(p.request_present);
        assert!(!p.advance);
        assert_eq!(p.next_deadline_ns, now + 30 + u64::from(SIZE_INVALID_WAIT_MS) * MS_NS);
        assert_eq!(s.next_wait_ms(), SIZE_INVALID_WAIT_MS);

        let p = s.plan_enter(now + 40, 0);
        assert_eq!(p.action, EnterAction::Advance);
        assert!(p.advance);
        assert_eq!(s.stats().rounds, 8);
    }

    #[test]
    fn background_does_not_advance_or_fail_and_recovers() {
        let mut s = Scheduler::new();
        let clock = ManualClock::new(0);
        let now = advance_to(&clock, 100 * MS_NS);
        let p = s.plan_enter(now, FLAG_IN_BACKGROUND);
        assert_eq!(p.action, EnterAction::Wait);
        assert_eq!(p.reason, Reason::Background);
        assert_eq!(p.wait_ms, BACKGROUND_WAIT_MS);
        assert!(!p.advance);
        let data = s.stats();
        assert_eq!(data.presents, 0);
        assert_eq!(data.failed_presents, 0);
        assert_eq!(data.retry_attempts, 0);
        assert!(data.background);
        assert_eq!(s.next_wait_ms(), BACKGROUND_WAIT_MS);

        let recovered = s.plan_enter(now + 20 * MS_NS, 0);
        assert_eq!(recovered.action, EnterAction::Advance);
        assert!(recovered.advance);
        assert!(!s.stats().background);
        assert_eq!(s.stats().failed_presents, 0);
    }

    #[test]
    fn present_plan_handles_first_request_and_keepalive_boundaries() {
        let mut s = Scheduler::new();
        let t = 2_000_000_000u64;
        let p = s.plan_present(t, false, true);
        assert!(p.present);
        assert_eq!(p.wait_ms, 0);
        assert_eq!(p.reason, Reason::FirstPresent);
        assert_eq!(p.next_deadline_ns, t);

        assert_eq!(s.report_presented(t, 4), 0);
        let data = s.stats();
        assert_eq!(data.presents, 1);
        assert_eq!(data.last_present_ns, t);
        assert_eq!(data.next_deadline_ns, t + PRESENT_INTERVAL_NS);
        assert_eq!(s.next_wait_ms(), 0);

        let p = s.plan_present(t + 499_000_000, false, true);
        assert!(!p.present);
        assert_eq!(p.wait_ms, PRESENT_SKIP_WAIT_MS);
        assert_eq!(p.reason, Reason::KeepAliveSkip);
        assert_eq!(p.next_deadline_ns, t + PRESENT_INTERVAL_NS);
        assert_eq!(s.next_wait_ms(), PRESENT_SKIP_WAIT_MS);

        let p = s.plan_present(t + PRESENT_INTERVAL_NS, false, true);
        assert!(p.present);
        assert_eq!(p.wait_ms, 0);
        assert_eq!(p.reason, Reason::KeepAlivePresent);
        assert_eq!(p.next_deadline_ns, t + PRESENT_INTERVAL_NS);

        let p = s.plan_present(t + 10_000_000, true, true);
        assert!(p.present);
        assert_eq!(p.reason, Reason::RequestedPresent);

        let p = s.plan_present(t + 20_000_000, false, false);
        assert!(p.present);
        assert_eq!(p.reason, Reason::RequestedPresent);

        assert_eq!(s.report_presented(t + 30_000_000, 4), 0);
        assert_eq!(s.stats().presents, 2);
        assert_eq!(s.stats().next_deadline_ns, t + 30_000_000 + PRESENT_INTERVAL_NS);
    }

    #[test]
    fn occluded_present_skips_with_bounded_wait_and_probes_again() {
        let mut s = Scheduler::new();
        let t = 1_000_000_000u64;
        let p = s.plan_present(t, false, true);
        assert!(p.present);
        assert_eq!(s.report_presented(t, 7), 0);
        let presents_before = s.stats().presents;

        // Occluded is neither presented nor failed.
        let occluded_at = t + 10 * MS_NS;
        s.report_occluded(occluded_at, 7);
        let data = s.stats();
        assert_eq!(data.presents, presents_before);
        assert_eq!(data.failed_presents, 0);
        assert_eq!(data.last_reason, Reason::Occluded as u32);
        assert_eq!(data.pending_wait_ms, OCCLUDED_WAIT_MS);
        assert_eq!(data.last_present_ns, t);

        // While occluded, rendering is skipped with a bounded wait instead of
        // re-presenting every tick at 0 ms.
        let p = s.plan_present(occluded_at + 20 * MS_NS, false, true);
        assert!(!p.present);
        assert_eq!(p.reason, Reason::Occluded);
        assert_eq!(p.wait_ms, OCCLUDED_WAIT_MS);
        assert_eq!(
            p.next_deadline_ns,
            occluded_at + u64::from(OCCLUDED_RETRY_MS) * MS_NS
        );
        assert_eq!(s.next_wait_ms(), OCCLUDED_WAIT_MS);

        // After the bounded skip window, probe presentation resumes once.
        let probe_at = occluded_at + u64::from(OCCLUDED_RETRY_MS) * MS_NS;
        let p = s.plan_present(probe_at, false, true);
        assert!(p.present);
        assert_eq!(p.wait_ms, 0);
        assert_eq!(p.reason, Reason::KeepAlivePresent);

        // An explicit present request (e.g. animating scene) must also stay
        // throttled while occluded; it must not spin rendering every tick.
        s.report_occluded(probe_at, 7);
        let p = s.plan_present(probe_at + MS_NS, true, true);
        assert!(!p.present);
        assert_eq!(p.reason, Reason::Occluded);
        assert_eq!(p.wait_ms, OCCLUDED_WAIT_MS);
        let after_probe = probe_at + u64::from(OCCLUDED_RETRY_MS) * MS_NS + MS_NS;
        let p = s.plan_present(after_probe, true, true);
        assert!(p.present);
        assert_eq!(p.reason, Reason::RequestedPresent);

        // A successful present or generation change clears occlusion state.
        s.report_occluded(after_probe + 2 * MS_NS, 7);
        assert_eq!(s.report_presented(after_probe + 3 * MS_NS, 7), 0);
        let p = s.plan_present(after_probe + 4 * MS_NS, false, true);
        assert_eq!(p.reason, Reason::KeepAliveSkip);

        s.report_occluded(after_probe + 5 * MS_NS, 7);
        assert!(s.note_generation(8, after_probe + 6 * MS_NS));
        let p = s.plan_present(after_probe + 7 * MS_NS, false, false);
        assert!(p.present);
        assert_eq!(p.reason, Reason::RequestedPresent);
    }

    #[test]
    fn retry_sequence_generation_reset_and_recovery() {
        let clock = ManualClock::new(5_000_000_000);
        let base = advance_to(&clock, 5_000_000_000);
        let mut s = Scheduler::new();

        let out = s.report_retry(base);
        assert!(out.first_warning);
        assert!(!out.fail);
        assert_eq!(out.delay_ms, RETRY_SHORT_DELAY_MS);
        assert_eq!(out.attempts, 1);
        assert_eq!(out.next_deadline_ns, base + 16 * MS_NS);
        assert_eq!(s.retry_reason(), RetryReason::Present);

        let wait = s.plan_enter(advance_to(&clock, base + 8 * MS_NS), 0);
        assert_eq!(wait.action, EnterAction::Wait);
        assert_eq!(wait.reason, Reason::RetryWait);
        assert_eq!(wait.wait_ms, RETRY_WAIT_DELAY_MS);
        assert!(!wait.advance);
        assert_eq!(wait.next_deadline_ns, base + 16 * MS_NS);
        assert_eq!(s.next_wait_ms(), RETRY_WAIT_DELAY_MS);

        let due = s.plan_enter(advance_to(&clock, base + 16 * MS_NS), 0);
        assert_eq!(due.action, EnterAction::Advance);
        assert_eq!(due.reason, Reason::Advance);
        assert!(!due.advance);

        let out = s.report_retry(advance_to(&clock, base + 20 * MS_NS));
        assert_eq!(out.attempts, 2);
        assert!(!out.first_warning);
        assert!(!out.fail);
        assert_eq!(out.delay_ms, RETRY_SHORT_DELAY_MS);
        assert_eq!(out.next_deadline_ns, base + 20 * MS_NS + 16 * MS_NS);

        for attempt in 3..=8 {
            let now = advance_to(&clock, base + u64::from(attempt) * 100 * MS_NS);
            let out = s.report_retry(now);
            assert_eq!(out.attempts, attempt);
            assert!(!out.first_warning);
            assert!(!out.fail);
            assert_eq!(out.delay_ms, RETRY_BACKOFF_DELAY_MS);
            assert_eq!(
                out.next_deadline_ns,
                now + u64::from(RETRY_BACKOFF_DELAY_MS) * MS_NS
            );
        }
        let fail_now = advance_to(&clock, base + 900 * MS_NS);
        let out = s.report_retry(fail_now);
        assert_eq!(out.attempts, MAX_PRESENT_FAILURES);
        assert!(!out.first_warning);
        assert!(out.fail);
        assert_eq!(out.delay_ms, RETRY_BACKOFF_DELAY_MS);
        assert_eq!(s.stats().failed_presents, 9);
        assert_eq!(s.stats().retry_attempts, 9);

        // A new output generation clears failures and any pending retry wait.
        let gen_now = advance_to(&clock, fail_now + 10 * MS_NS);
        assert!(s.note_generation(9, gen_now));
        assert_eq!(s.stats().failed_presents, 0);
        assert_eq!(s.retry_reason(), RetryReason::None);
        let p = s.plan_enter(gen_now + MS_NS, 0);
        assert_eq!(p.action, EnterAction::Advance);
        assert!(p.advance);

        // Same generation keeps the failure state.
        let out = s.report_retry(gen_now + 20 * MS_NS);
        assert!(out.first_warning);
        assert!(!s.note_generation(9, gen_now + 21 * MS_NS));
        assert_eq!(s.stats().failed_presents, 1);

        let recovered = s.report_presented(gen_now + 50 * MS_NS, 9);
        assert_eq!(recovered, 1);
        assert_eq!(s.stats().failed_presents, 0);
        assert_eq!(s.retry_reason(), RetryReason::None);
        assert_eq!(s.stats().presents, 1);
        assert_eq!(s.stats().next_deadline_ns, gen_now + 50 * MS_NS + PRESENT_INTERVAL_NS);
        assert_eq!(s.report_presented(gen_now + 60 * MS_NS, 9), 0);
        assert_eq!(s.stats().presents, 2);
    }

    #[test]
    fn no_window_does_not_count_failure_and_fatal_fails_closed() {
        let mut s = Scheduler::new();
        let base = 1_000_000_000u64;
        let out = s.report_retry(base);
        assert!(out.first_warning);
        let before = s.stats();
        s.report_no_window(base + 5 * MS_NS);
        let after = s.stats();
        assert_eq!(after.last_reason, Reason::NoWindow as u32);
        assert_eq!(after.failed_presents, before.failed_presents);
        assert_eq!(after.retry_attempts, before.retry_attempts);
        assert_eq!(after.presents, 0);
        assert_eq!(after.next_deadline_ns, base + 5 * MS_NS);
        let pending = s.plan_enter(base + 10 * MS_NS, 0);
        assert_eq!(pending.action, EnterAction::Wait);
        assert_eq!(pending.reason, Reason::RetryWait);

        let mut clean = Scheduler::new();
        clean.report_no_window(base);
        let stats = clean.stats();
        assert_eq!(stats.failed_presents, 0);
        assert_eq!(stats.retry_attempts, 0);
        assert_eq!(stats.last_reason, Reason::NoWindow as u32);

        let mut fatal = Scheduler::new();
        fatal.report_fatal(base);
        assert_eq!(fatal.stats().last_reason, Reason::Fatal as u32);
        assert_eq!(fatal.next_wait_ms(), 0);
        let p = fatal.plan_enter(base, 0);
        assert_eq!(p.action, EnterAction::Fail);
        assert_eq!(p.reason, Reason::Fatal);
        assert!(!p.advance);
        let p = fatal.plan_enter(base, FLAG_TERMINATE_REQUESTED);
        assert_eq!(p.action, EnterAction::Fail);
        assert_eq!(p.reason, Reason::Fatal);
    }

    #[test]
    fn stop_converges_pending_plans() {
        let clock = ManualClock::new(1_000_000_000);
        let base = advance_to(&clock, 1_000_000_000);
        let mut s = Scheduler::new();
        let p = s.plan_enter(base, FLAG_IN_BACKGROUND);
        assert_eq!(p.wait_ms, BACKGROUND_WAIT_MS);
        assert_eq!(s.next_wait_ms(), BACKGROUND_WAIT_MS);
        s.note_stop(advance_to(&clock, base + MS_NS));
        assert_eq!(s.next_wait_ms(), 0);
        let p = s.plan_enter(advance_to(&clock, base + 2 * MS_NS), FLAG_PRESENTING);
        assert_eq!(p.action, EnterAction::TerminateSuccess);
        assert_eq!(p.reason, Reason::Terminate);
        assert_eq!(p.wait_ms, 0);
        assert!(!p.advance);
        assert_eq!(p.next_deadline_ns, base + 2 * MS_NS);
        assert_eq!(s.stats().pending_wait_ms, 0);
    }

    #[test]
    fn advance_queue_and_external_wait_stats() {
        let clock = ManualClock::new(100);
        let mut s = Scheduler::new();
        s.note_advance(500);
        s.note_advance(1500);
        s.note_advance(700);
        let data = s.stats();
        assert_eq!(data.advance_last_ns, 700);
        assert_eq!(data.advance_total_ns, 2700);
        assert_eq!(data.advance_max_ns, 1500);

        s.note_queue_delay(120);
        s.note_queue_delay(40);
        s.note_queue_delay(300);
        let data = s.stats();
        assert_eq!(data.queue_delay_last_ns, 300);
        assert_eq!(data.queue_delay_max_ns, 300);
        s.note_queue_delay(10);
        let data = s.stats();
        assert_eq!(data.queue_delay_last_ns, 10);
        assert_eq!(data.queue_delay_max_ns, 300);

        s.note_external_wait(5);
        assert_eq!(s.next_wait_ms(), 5);
        assert_eq!(s.stats().pending_wait_ms, 5);
        assert_eq!(s.stats().last_wait_ms, 5);
        s.note_external_wait(100);
        assert_eq!(s.next_wait_ms(), MAX_WAIT_MS);
        assert_eq!(s.stats().last_wait_ms, 100);
        assert_eq!(s.stats().pending_wait_ms, MAX_WAIT_MS);

        let now = advance_to(&clock, 1_000_000_000);
        let p = s.plan_enter(now, FLAG_SIZE_INVALID);
        assert_eq!(p.wait_ms, SIZE_INVALID_WAIT_MS);
        assert_eq!(s.next_wait_ms(), SIZE_INVALID_WAIT_MS);
        assert_eq!(s.stats().rounds, 1);
    }

    #[test]
    fn queue_delay_clamps_invalid_timestamps() {
        assert_eq!(queue_delay_ns(1000, 0), 0);
        assert_eq!(queue_delay_ns(1000, 1000), 0);
        assert_eq!(queue_delay_ns(1000, 2000), 0);
        assert_eq!(queue_delay_ns(1000, 400), 600);
        assert_eq!(queue_delay_ns(MAX_QUEUE_DELAY_NS + 10, 5), 0);
        let clock = ManualClock::new(0);
        assert_eq!(clock_now_ns(&clock), 0);
        clock.advance(77);
        assert_eq!(clock_now_ns(&clock), 77);
    }

    struct Ctx {
        session: Mutex<Option<Weak<Session>>>,
        ticks: AtomicU32,
        events: AtomicU32,
        nested_ticks: AtomicU32,
        sched_calls: AtomicU32,
        reenter_event: AtomicU32,
        tick_action: AtomicI32,
    }

    impl Ctx {
        fn new() -> Self {
            Self {
                session: Mutex::new(None),
                ticks: AtomicU32::new(0),
                events: AtomicU32::new(0),
                nested_ticks: AtomicU32::new(0),
                sched_calls: AtomicU32::new(0),
                reenter_event: AtomicU32::new(0),
                tick_action: AtomicI32::new(0),
            }
        }

        fn session(&self) -> Arc<Session> {
            self.session
                .lock()
                .unwrap()
                .as_ref()
                .and_then(Weak::upgrade)
                .unwrap()
        }
    }

    extern "C" fn mock_start(_: *mut c_void, _: i32, _: *const *mut c_char) -> i32 {
        CONTINUE
    }

    extern "C" fn mock_handle(context: *mut c_void, raw: *const KrEngineEvent) -> i32 {
        let ctx = unsafe { &*(context as *const Ctx) };
        ctx.events.fetch_add(1, Ordering::SeqCst);
        if ctx.reenter_event.fetch_add(1, Ordering::SeqCst) == 0 {
            let session = ctx.session();
            session.with_scheduler(|sched| {
                let _ = sched.plan_enter(0, 0);
                sched.note_advance(42);
            });
            ctx.sched_calls.fetch_add(1, Ordering::SeqCst);
            let next = EngineEvent::new(EventType::PointerDown);
            let _ = next.with_raw(|raw| session.owner_event(raw));
        }
        if !raw.is_null() {
            // Touch the raw event so the callback boundary stays exercised.
            let _ = unsafe { (*raw).timestamp_ns };
        }
        CONTINUE
    }

    extern "C" fn mock_tick(context: *mut c_void) -> i32 {
        let ctx = unsafe { &*(context as *const Ctx) };
        ctx.ticks.fetch_add(1, Ordering::SeqCst);
        match ctx.tick_action.load(Ordering::SeqCst) {
            1 | 2 => {
                let session = ctx.session();
                session.with_scheduler(|sched| {
                    let _ = sched.plan_enter(0, 0);
                });
                ctx.sched_calls.fetch_add(1, Ordering::SeqCst);
                if ctx.tick_action.load(Ordering::SeqCst) == 2
                    && ctx.nested_ticks.fetch_add(1, Ordering::SeqCst) == 0
                {
                    let _ = session.tick();
                }
            }
            _ => {}
        }
        CONTINUE
    }

    extern "C" fn mock_destroy(_: *mut c_void) {}

    fn make_session(
        clock: Arc<ManualClock>,
    ) -> (Arc<Session>, Arc<Ctx>) {
        let ctx = Arc::new(Ctx::new());
        let callbacks = EngineCallbacks {
            context: Arc::as_ptr(&ctx) as *mut c_void,
            start_engine: mock_start,
            handle_event: mock_handle,
            tick: mock_tick,
            destroy: mock_destroy,
        };
        let session = Arc::new(Session::new(
            0x0000_0002_0000_0001,
            thread::current().id(),
            clock,
            callbacks,
        ));
        *ctx.session.lock().unwrap() = Some(Arc::downgrade(&session));
        (session, ctx)
    }

    #[test]
    fn session_nested_tick_and_event_keep_scheduler_state_consistent() {
        let clock = Arc::new(ManualClock::new(0));
        let (session, ctx) = make_session(clock);
        ctx.tick_action.store(2, Ordering::SeqCst);
        assert_eq!(session.tick(), CONTINUE);
        assert_eq!(ctx.ticks.load(Ordering::SeqCst), 2);
        assert_eq!(ctx.sched_calls.load(Ordering::SeqCst), 2);
        assert_eq!(session.with_scheduler(|s| s.stats().rounds), 2);
        assert_eq!(session.next_wait_ms(), 0);

        ctx.tick_action.store(0, Ordering::SeqCst);
        let down = EngineEvent::new(EventType::PointerDown);
        assert_eq!(down.with_raw(|raw| session.owner_event(raw)), CONTINUE);
        assert_eq!(ctx.events.load(Ordering::SeqCst), 2);
        assert_eq!(ctx.sched_calls.load(Ordering::SeqCst), 3);
        let stats = session.with_scheduler(|s| s.stats());
        assert_eq!(stats.rounds, 3);
        assert_eq!(stats.advance_last_ns, 42);
        assert_eq!(stats.last_reason, Reason::Advance as u32);
    }

    #[test]
    fn session_drain_records_queue_delay_with_manual_clock() {
        let clock = Arc::new(ManualClock::new(1_000_000));
        let (session, ctx) = make_session(clock.clone());
        ctx.reenter_event.store(1, Ordering::SeqCst); // do not reenter on first event
        let mut event = EngineEvent::new(EventType::PointerDown);
        event.timestamp_ns = 400_000;
        assert_eq!(event.with_raw(|raw| session.post(raw)), 0);
        clock.advance(1_100_000);
        assert_eq!(session.tick(), CONTINUE);
        let stats = session.with_scheduler(|s| s.stats());
        assert_eq!(stats.queue_delay_last_ns, 1_700_000);
        assert_eq!(stats.queue_delay_max_ns, 1_700_000);

        let zero = EngineEvent::new(EventType::PointerMove);
        assert_eq!(zero.with_raw(|raw| session.post(raw)), 0);
        assert_eq!(session.tick(), CONTINUE);
        let stats = session.with_scheduler(|s| s.stats());
        assert_eq!(stats.queue_delay_last_ns, 0);
        assert_eq!(stats.queue_delay_max_ns, 1_700_000);

        let mut future = EngineEvent::new(EventType::PointerUp);
        future.timestamp_ns = clock.now_ns() + 5_000_000;
        assert_eq!(future.with_raw(|raw| session.post(raw)), 0);
        assert_eq!(session.tick(), CONTINUE);
        assert_eq!(session.with_scheduler(|s| s.stats().queue_delay_last_ns), 0);

        let mut stale = EngineEvent::new(EventType::KeyDown);
        stale.timestamp_ns = 1;
        clock.set(MAX_QUEUE_DELAY_NS + 1_000_000_000);
        assert_eq!(stale.with_raw(|raw| session.post(raw)), 0);
        assert_eq!(session.tick(), CONTINUE);
        let stats = session.with_scheduler(|s| s.stats());
        assert_eq!(stats.queue_delay_last_ns, 0);
        assert_eq!(stats.queue_delay_max_ns, 1_700_000);
    }

    #[test]
    fn session_stop_marks_scheduler_stopped_and_bounds_wait() {
        let clock = Arc::new(ManualClock::new(1_000));
        let (session, _ctx) = make_session(clock);
        session.with_scheduler(|s| {
            let p = s.plan_enter(0, FLAG_IN_BACKGROUND);
            assert_eq!(p.wait_ms, BACKGROUND_WAIT_MS);
        });
        assert_eq!(session.next_wait_ms(), BACKGROUND_WAIT_MS as i32);
        session.request_stop();
        assert_eq!(session.next_wait_ms(), 0);
        let action = session.with_scheduler(|s| s.plan_enter(2_000, FLAG_PRESENTING).action);
        assert_eq!(action, EnterAction::TerminateSuccess);
        session.request_stop();
        assert_eq!(session.next_wait_ms(), 0);
        session.quit();
    }

    #[test]
    fn concurrent_post_stop_and_scheduler_access_stay_safe() {
        let clock = Arc::new(ManualClock::new(1_000_000));
        let (session, ctx) = make_session(clock);
        ctx.reenter_event.store(1, Ordering::SeqCst);
        let mut workers = Vec::new();
        for _ in 0..4 {
            let session = session.clone();
            workers.push(thread::spawn(move || {
                for i in 0..200u32 {
                    let mut event = EngineEvent::new(EventType::PointerMove);
                    event.x = i as f32;
                    let _ = event.with_raw(|raw| session.post(raw));
                    session.with_scheduler(|sched| sched.note_queue_delay(0));
                }
            }));
        }
        let stopper = {
            let session = session.clone();
            thread::spawn(move || {
                thread::sleep(Duration::from_millis(1));
                session.request_stop();
                session.next_wait_ms()
            })
        };
        for _ in 0..200 {
            if session.tick() != CONTINUE {
                break;
            }
        }
        for worker in workers {
            worker.join().unwrap();
        }
        let stopped_wait = stopper.join().unwrap();
        while session.tick() == CONTINUE {}
        assert!(session.stopping());
        assert_eq!(session.next_wait_ms(), 0);
        assert!(stopped_wait >= 0);
        let stats = session.with_scheduler(|s| s.stats());
        assert_eq!(stats.queue_delay_max_ns, 0);
        assert_eq!(stats.rounds, 0);
        session.quit();
    }
}
