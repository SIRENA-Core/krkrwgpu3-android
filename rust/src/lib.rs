//! Scheduler and session runtime for krkrwgpu3.
#[cfg(feature = "cxdec")]
pub mod cxdec;
#[cfg(feature = "scheduler")]
mod clock;
#[cfg(feature = "scheduler")]
mod event;
#[cfg(feature = "scheduler")]
mod ffi;
#[cfg(feature = "scheduler")]
mod scheduler;
#[cfg(feature = "scheduler")]
mod session;

// Older R3 probe and dispatch exports remain for A/B contract comparison.
// The new frame scheduler lives in `scheduler.rs`.
#[cfg(feature = "scheduler")]
mod r3_dispatch {
    const ABI_VERSION: u32 = 1;

    #[unsafe(no_mangle)]
    pub extern "C" fn kr_rust_version() -> u32 {
        ABI_VERSION
    }

    #[unsafe(no_mangle)]
    pub extern "C" fn kr_rust_probe(
        version: u32,
        value: u32,
        callback: Option<extern "C" fn(u32) -> u32>,
    ) -> i32 {
        if version != ABI_VERSION {
            return -1;
        }
        let Some(call) = callback else {
            return -2;
        };
        if call(value) != value.wrapping_add(1) {
            return -3;
        }
        0
    }

    type Step = extern "C" fn(*mut core::ffi::c_void) -> i32;

    // SDLThread owns the session. No borrowed state survives re-entrant callbacks.
    #[unsafe(no_mangle)]
    pub extern "C" fn kr_rust_dispatch(
        version: u32,
        phase: u32,
        context: *mut core::ffi::c_void,
        drain: Option<Step>,
        run: Option<Step>,
    ) -> i32 {
        const START: u32 = 1;
        const EVENT: u32 = 2;
        const TICK: u32 = 3;
        const DESTROY: u32 = 4;
        const FAILURE: i32 = 2;
        let Some(step) = run else { return FAILURE };
        if version != ABI_VERSION || context.is_null() {
            return FAILURE;
        }
        let invoke = |callback: Step| match callback(context) {
            code @ 0..=2 => code,
            _ => FAILURE,
        };
        match (phase, drain) {
            (START | DESTROY, None) => invoke(step),
            (EVENT | TICK, Some(pump)) => match invoke(pump) {
                0 => invoke(step),
                stop => stop,
            },
            _ => FAILURE,
        }
    }
}
