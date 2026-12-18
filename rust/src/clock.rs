//! Monotonic time sources for the session state machine.
//!
//! `SystemClock` is the production clock. `ManualClock` lets host tests drive
//! stop timestamps and state transitions without sleeping.

use std::sync::OnceLock;
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Instant;

pub trait Clock: Send + Sync {
    fn now_ns(&self) -> u64;
}

pub struct SystemClock {
    anchor: OnceLock<Instant>,
}

impl SystemClock {
    pub fn new() -> Self {
        Self {
            anchor: OnceLock::new(),
        }
    }
}

impl Default for SystemClock {
    fn default() -> Self {
        Self::new()
    }
}

impl Clock for SystemClock {
    fn now_ns(&self) -> u64 {
        let anchor = self.anchor.get_or_init(Instant::now);
        let elapsed = anchor.elapsed().as_nanos();
        elapsed.min(u64::MAX as u128) as u64
    }
}

#[cfg_attr(not(test), allow(dead_code))]
pub struct ManualClock {
    now_ns: AtomicU64,
}

#[cfg_attr(not(test), allow(dead_code))]
impl ManualClock {
    pub fn new(initial_ns: u64) -> Self {
        Self {
            now_ns: AtomicU64::new(initial_ns),
        }
    }

    pub fn advance(&self, delta_ns: u64) -> u64 {
        self.now_ns
            .fetch_add(delta_ns, Ordering::SeqCst)
            .wrapping_add(delta_ns)
    }

    pub fn set(&self, now_ns: u64) -> u64 {
        self.now_ns.store(now_ns, Ordering::SeqCst);
        now_ns
    }
}

#[cfg_attr(not(test), allow(dead_code))]
impl Clock for ManualClock {
    fn now_ns(&self) -> u64 {
        self.now_ns.load(Ordering::SeqCst)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Arc;
    use std::thread;
    use std::time::Duration;

    fn assert_send_sync<T: Send + Sync>() {}

    #[test]
    fn manual_clock_advances_and_sets() {
        let clock = ManualClock::new(100);
        assert_eq!(clock.now_ns(), 100);
        assert_eq!(clock.advance(50), 150);
        assert_eq!(clock.now_ns(), 150);
        assert_eq!(clock.set(900), 900);
        assert_eq!(clock.now_ns(), 900);
        assert_eq!(clock.advance(25), 925);
    }

    #[test]
    fn manual_clock_is_shared_through_trait_object() {
        let manual = Arc::new(ManualClock::new(10));
        let clock: Arc<dyn Clock> = manual.clone();
        assert_eq!(clock.now_ns(), 10);
        assert_eq!(manual.advance(15), 25);
        assert_eq!(clock.now_ns(), 25);
        assert_eq!(manual.set(7), 7);
        assert_eq!(clock.now_ns(), 7);
    }

    #[test]
    fn system_clock_is_monotonic_across_threads() {
        assert_send_sync::<SystemClock>();
        let clock = SystemClock::new();
        let first = clock.now_ns();
        thread::sleep(Duration::from_millis(2));
        let second = clock.now_ns();
        assert!(second > first, "expected monotonic advance: {first} {second}");

        let shared: Arc<dyn Clock> = Arc::new(SystemClock::new());
        let before = shared.now_ns();
        let worker = {
            let shared = shared.clone();
            thread::spawn(move || shared.now_ns())
        };
        let after = worker.join().unwrap();
        assert!(after >= before);
    }

    #[test]
    fn system_clock_default_is_usable() {
        let clock = SystemClock::default();
        let first = clock.now_ns();
        let second = clock.now_ns();
        assert!(second >= first);
    }
}
