//! Internal ABI probe. No session state or event processing in R1.
#[cfg(feature = "scheduler")]
mod scheduler {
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
}
