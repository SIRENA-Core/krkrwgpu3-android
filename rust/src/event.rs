//! Platform-neutral session event and its C ABI bridge representation.
//!
//! Numeric discriminants match `cpp/environ/common/EngineEvent.h` and
//! `KrEngineEvent` in `cpp/environ/RustBridge.h`. Event text is an owned byte
//! copy; callers must not assume UTF-8 or NUL termination.

use std::ffi::c_char;

pub const MAX_TEXT_LEN: usize = 1024 * 1024;

#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EventType {
    PointerDown = 0,
    PointerMove = 1,
    PointerUp = 2,
    PointerCancel = 3,
    KeyDown = 4,
    KeyUp = 5,
    TextInput = 6,
    Close = 7,
    Resize = 8,
    EnterBackground = 9,
    EnterForeground = 10,
    DeviceLost = 11,
    DeviceReset = 12,
    Other = 13,
}

impl EventType {
    pub fn from_raw(value: u32) -> Result<Self, RawEventError> {
        match value {
            0 => Ok(Self::PointerDown),
            1 => Ok(Self::PointerMove),
            2 => Ok(Self::PointerUp),
            3 => Ok(Self::PointerCancel),
            4 => Ok(Self::KeyDown),
            5 => Ok(Self::KeyUp),
            6 => Ok(Self::TextInput),
            7 => Ok(Self::Close),
            8 => Ok(Self::Resize),
            9 => Ok(Self::EnterBackground),
            10 => Ok(Self::EnterForeground),
            11 => Ok(Self::DeviceLost),
            12 => Ok(Self::DeviceReset),
            13 => Ok(Self::Other),
            _ => Err(RawEventError::Type),
        }
    }
}

#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum InputPhase {
    None = 0,
    Down = 1,
    Move = 2,
    Up = 3,
    Cancel = 4,
}

impl InputPhase {
    pub fn from_raw(value: u32) -> Result<Self, RawEventError> {
        match value {
            0 => Ok(Self::None),
            1 => Ok(Self::Down),
            2 => Ok(Self::Move),
            3 => Ok(Self::Up),
            4 => Ok(Self::Cancel),
            _ => Err(RawEventError::Phase),
        }
    }
}

#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CoordinateSpace {
    Normalized = 0,
}

impl CoordinateSpace {
    pub fn from_raw(value: u32) -> Result<Self, RawEventError> {
        match value {
            0 => Ok(Self::Normalized),
            _ => Err(RawEventError::Space),
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RawEventError {
    Size,
    Type,
    Phase,
    Space,
    TextNullLength,
    TextTooLong,
}

/// C ABI event. Field order and offsets must match `KrEngineEvent` in
/// `RustBridge.h`; both sides statically assert the layout.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrEngineEvent {
    pub size: u32,
    pub r#type: u32,
    pub timestamp_ns: u64,
    pub device_id: u32,
    pub pointer_id: u32,
    pub phase: u32,
    pub space: u32,
    pub x: f32,
    pub y: f32,
    pub logical_w: i32,
    pub logical_h: i32,
    pub pixels_w: i32,
    pub pixels_h: i32,
    pub keycode: i32,
    pub scancode: i32,
    pub r#mod: i32,
    pub text: *const c_char,
    pub text_len: u32,
    pub reserved: u32,
}

#[derive(Debug, Clone, PartialEq)]
pub struct EngineEvent {
    pub r#type: EventType,
    pub timestamp_ns: u64,
    pub device_id: u32,
    pub pointer_id: u32,
    pub phase: InputPhase,
    pub space: CoordinateSpace,
    pub x: f32,
    pub y: f32,
    pub logical_w: i32,
    pub logical_h: i32,
    pub pixels_w: i32,
    pub pixels_h: i32,
    pub keycode: i32,
    pub scancode: i32,
    pub r#mod: i32,
    pub text: Vec<u8>,
}

impl EngineEvent {
    #[cfg_attr(not(test), allow(dead_code))]
    pub fn new(r#type: EventType) -> Self {
        Self {
            r#type,
            timestamp_ns: 0,
            device_id: 0,
            pointer_id: 0,
            phase: InputPhase::None,
            space: CoordinateSpace::Normalized,
            x: 0.0,
            y: 0.0,
            logical_w: 0,
            logical_h: 0,
            pixels_w: 0,
            pixels_h: 0,
            keycode: 0,
            scancode: 0,
            r#mod: 0,
            text: Vec::new(),
        }
    }

    /// Validate and copy a raw ABI event.
    ///
    /// # Safety
    /// `raw.text` must be null or point to `raw.text_len` readable bytes.
    pub unsafe fn from_raw(raw: &KrEngineEvent) -> Result<Self, RawEventError> {
        if raw.size != std::mem::size_of::<KrEngineEvent>() as u32 {
            return Err(RawEventError::Size);
        }
        let event_type = EventType::from_raw(raw.r#type)?;
        let phase = InputPhase::from_raw(raw.phase)?;
        let space = CoordinateSpace::from_raw(raw.space)?;
        let text = if raw.text.is_null() {
            if raw.text_len != 0 {
                return Err(RawEventError::TextNullLength);
            }
            Vec::new()
        } else {
            let len = raw.text_len as usize;
            if len > MAX_TEXT_LEN {
                return Err(RawEventError::TextTooLong);
            }
            if len == 0 {
                Vec::new()
            } else {
                // SAFETY: caller guarantees text points to len readable bytes.
                unsafe { std::slice::from_raw_parts(raw.text.cast::<u8>(), len) }.to_vec()
            }
        };
        Ok(Self {
            r#type: event_type,
            timestamp_ns: raw.timestamp_ns,
            device_id: raw.device_id,
            pointer_id: raw.pointer_id,
            phase,
            space,
            x: raw.x,
            y: raw.y,
            logical_w: raw.logical_w,
            logical_h: raw.logical_h,
            pixels_w: raw.pixels_w,
            pixels_h: raw.pixels_h,
            keycode: raw.keycode,
            scancode: raw.scancode,
            r#mod: raw.r#mod,
            text,
        })
    }

    /// Convert to a raw ABI event. The text pointer borrows `self.text`, so
    /// the raw event must only be used while `self` is alive.
    pub fn to_raw(&self) -> KrEngineEvent {
        KrEngineEvent {
            size: std::mem::size_of::<KrEngineEvent>() as u32,
            r#type: self.r#type as u32,
            timestamp_ns: self.timestamp_ns,
            device_id: self.device_id,
            pointer_id: self.pointer_id,
            phase: self.phase as u32,
            space: self.space as u32,
            x: self.x,
            y: self.y,
            logical_w: self.logical_w,
            logical_h: self.logical_h,
            pixels_w: self.pixels_w,
            pixels_h: self.pixels_h,
            keycode: self.keycode,
            scancode: self.scancode,
            r#mod: self.r#mod,
            text: if self.text.is_empty() {
                std::ptr::null()
            } else {
                self.text.as_ptr().cast::<c_char>()
            },
            text_len: self.text.len().min(u32::MAX as usize) as u32,
            reserved: 0,
        }
    }

    /// Run `f` with a raw event whose text buffer stays alive for the call.
    pub fn with_raw<R>(&self, f: impl FnOnce(&KrEngineEvent) -> R) -> R {
        let raw = self.to_raw();
        f(&raw)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::mem::{offset_of, size_of};
    use std::ptr;

    fn raw_event(event_type: u32) -> KrEngineEvent {
        KrEngineEvent {
            size: size_of::<KrEngineEvent>() as u32,
            r#type: event_type,
            timestamp_ns: 0,
            device_id: 0,
            pointer_id: 0,
            phase: 0,
            space: 0,
            x: 0.0,
            y: 0.0,
            logical_w: 0,
            logical_h: 0,
            pixels_w: 0,
            pixels_h: 0,
            keycode: 0,
            scancode: 0,
            r#mod: 0,
            text: ptr::null(),
            text_len: 0,
            reserved: 0,
        }
    }

    #[test]
    fn discriminants_match_cpp() {
        assert_eq!(EventType::PointerDown as u32, 0);
        assert_eq!(EventType::PointerMove as u32, 1);
        assert_eq!(EventType::PointerUp as u32, 2);
        assert_eq!(EventType::PointerCancel as u32, 3);
        assert_eq!(EventType::KeyDown as u32, 4);
        assert_eq!(EventType::KeyUp as u32, 5);
        assert_eq!(EventType::TextInput as u32, 6);
        assert_eq!(EventType::Close as u32, 7);
        assert_eq!(EventType::Resize as u32, 8);
        assert_eq!(EventType::EnterBackground as u32, 9);
        assert_eq!(EventType::EnterForeground as u32, 10);
        assert_eq!(EventType::DeviceLost as u32, 11);
        assert_eq!(EventType::DeviceReset as u32, 12);
        assert_eq!(EventType::Other as u32, 13);
        assert_eq!(InputPhase::None as u32, 0);
        assert_eq!(InputPhase::Down as u32, 1);
        assert_eq!(InputPhase::Move as u32, 2);
        assert_eq!(InputPhase::Up as u32, 3);
        assert_eq!(InputPhase::Cancel as u32, 4);
        assert_eq!(CoordinateSpace::Normalized as u32, 0);
    }

    #[cfg(target_pointer_width = "64")]
    #[test]
    fn raw_layout_matches_cpp() {
        assert_eq!(size_of::<KrEngineEvent>(), 88);
        assert_eq!(offset_of!(KrEngineEvent, size), 0);
        assert_eq!(offset_of!(KrEngineEvent, r#type), 4);
        assert_eq!(offset_of!(KrEngineEvent, timestamp_ns), 8);
        assert_eq!(offset_of!(KrEngineEvent, device_id), 16);
        assert_eq!(offset_of!(KrEngineEvent, pointer_id), 20);
        assert_eq!(offset_of!(KrEngineEvent, phase), 24);
        assert_eq!(offset_of!(KrEngineEvent, space), 28);
        assert_eq!(offset_of!(KrEngineEvent, x), 32);
        assert_eq!(offset_of!(KrEngineEvent, y), 36);
        assert_eq!(offset_of!(KrEngineEvent, logical_w), 40);
        assert_eq!(offset_of!(KrEngineEvent, logical_h), 44);
        assert_eq!(offset_of!(KrEngineEvent, pixels_w), 48);
        assert_eq!(offset_of!(KrEngineEvent, pixels_h), 52);
        assert_eq!(offset_of!(KrEngineEvent, keycode), 56);
        assert_eq!(offset_of!(KrEngineEvent, scancode), 60);
        assert_eq!(offset_of!(KrEngineEvent, r#mod), 64);
        assert_eq!(offset_of!(KrEngineEvent, text), 72);
        assert_eq!(offset_of!(KrEngineEvent, text_len), 80);
        assert_eq!(offset_of!(KrEngineEvent, reserved), 84);
    }

    #[test]
    fn from_raw_reads_fields_and_empty_text() {
        let mut raw = raw_event(EventType::PointerDown as u32);
        raw.timestamp_ns = 1234;
        raw.device_id = 3;
        raw.pointer_id = 7;
        raw.phase = InputPhase::Move as u32;
        raw.x = 1.5;
        raw.y = 2.5;
        raw.keycode = 10;
        raw.scancode = 20;
        raw.r#mod = 30;
        let event = unsafe { EngineEvent::from_raw(&raw) }.unwrap();
        assert_eq!(event.r#type, EventType::PointerDown);
        assert_eq!(event.timestamp_ns, 1234);
        assert_eq!(event.device_id, 3);
        assert_eq!(event.pointer_id, 7);
        assert_eq!(event.phase, InputPhase::Move);
        assert_eq!(event.space, CoordinateSpace::Normalized);
        assert_eq!(event.x, 1.5);
        assert_eq!(event.y, 2.5);
        assert_eq!(event.keycode, 10);
        assert_eq!(event.scancode, 20);
        assert_eq!(event.r#mod, 30);
        assert!(event.text.is_empty());
    }

    #[test]
    fn from_raw_copies_non_utf8_text_independently() {
        let mut buffer = vec![0xff, 0x00, 0x80, b'a', b'b'];
        let mut raw = raw_event(EventType::TextInput as u32);
        raw.text = buffer.as_ptr().cast::<c_char>();
        raw.text_len = buffer.len() as u32;
        let event = unsafe { EngineEvent::from_raw(&raw) }.unwrap();
        let expected = buffer.clone();
        buffer.fill(b'Z');
        assert_eq!(event.text, expected);
        assert_ne!(event.text, buffer);
    }

    #[test]
    fn from_raw_rejects_invalid_fields() {
        let mut raw = raw_event(EventType::PointerDown as u32);
        raw.size += 1;
        assert_eq!(unsafe { EngineEvent::from_raw(&raw) }, Err(RawEventError::Size));

        let raw = raw_event(14);
        assert_eq!(unsafe { EngineEvent::from_raw(&raw) }, Err(RawEventError::Type));

        let mut raw = raw_event(EventType::Other as u32);
        raw.phase = 5;
        assert_eq!(unsafe { EngineEvent::from_raw(&raw) }, Err(RawEventError::Phase));

        let mut raw = raw_event(EventType::Other as u32);
        raw.space = 1;
        assert_eq!(unsafe { EngineEvent::from_raw(&raw) }, Err(RawEventError::Space));

        let mut raw = raw_event(EventType::TextInput as u32);
        raw.text = ptr::null();
        raw.text_len = 1;
        assert_eq!(
            unsafe { EngineEvent::from_raw(&raw) },
            Err(RawEventError::TextNullLength)
        );

        let byte = b'x';
        let mut raw = raw_event(EventType::TextInput as u32);
        raw.text = (&byte as *const u8).cast::<c_char>();
        raw.text_len = (MAX_TEXT_LEN + 1) as u32;
        assert_eq!(
            unsafe { EngineEvent::from_raw(&raw) },
            Err(RawEventError::TextTooLong)
        );
    }

    #[test]
    fn from_raw_allows_null_pointer_with_zero_length() {
        let raw = raw_event(EventType::Close as u32);
        let event = unsafe { EngineEvent::from_raw(&raw) }.unwrap();
        assert!(event.text.is_empty());
    }

    #[test]
    fn internal_raw_roundtrip_preserves_fields_and_text() {
        let mut event = EngineEvent::new(EventType::KeyDown);
        event.timestamp_ns = 77;
        event.device_id = 1;
        event.pointer_id = 2;
        event.phase = InputPhase::Up;
        event.x = -0.5;
        event.y = 0.25;
        event.logical_w = 640;
        event.logical_h = 360;
        event.pixels_w = 1280;
        event.pixels_h = 720;
        event.keycode = 58;
        event.scancode = 59;
        event.r#mod = 2;
        event.text = vec![0, 0xff, b'k'];

        let roundtrip = event
            .with_raw(|raw| {
                assert_eq!(raw.size as usize, size_of::<KrEngineEvent>());
                assert_eq!(raw.r#type, EventType::KeyDown as u32);
                assert_eq!(raw.phase, InputPhase::Up as u32);
                assert_eq!(raw.space, CoordinateSpace::Normalized as u32);
                assert!(!raw.text.is_null());
                assert_eq!(raw.text_len, event.text.len() as u32);
                unsafe { EngineEvent::from_raw(raw) }
            })
            .unwrap();
        assert_eq!(roundtrip, event);

        let empty = EngineEvent::new(EventType::Other);
        let raw = empty.to_raw();
        assert!(raw.text.is_null());
        assert_eq!(raw.text_len, 0);
        assert_eq!(unsafe { EngineEvent::from_raw(&raw) }.unwrap(), empty);
    }
}
