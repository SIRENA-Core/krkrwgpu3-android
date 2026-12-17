//! Private C ABI. A single owner thread opens, updates, presents and closes.
//! The caller retains its independent child window until close returns.
use super::{Blend, Compositor, Image, Layer, Rect};
use pollster::block_on;
use raw_window_handle::{AndroidDisplayHandle, AndroidNdkWindowHandle};
use std::{
    collections::HashMap,
    ffi::c_void,
    ptr::NonNull,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
};
use wgpu::*;

struct Output {
    surface: Surface<'static>,
    config: SurfaceConfiguration,
    images: HashMap<u64, Image>,
    renderer: Compositor,
    failed: Arc<AtomicBool>,
}
#[repr(C)]
struct Command {
    id: u64,
    rect: [f32; 4],
    blend: u32,
}

unsafe fn open(ptr: *mut c_void, width: u32, height: u32) -> Option<Output> {
    let window = NonNull::new(ptr)?;
    if width == 0 || height == 0 {
        return None;
    }
    let instance = Instance::new(InstanceDescriptor {
        backends: Backends::VULKAN,
        ..InstanceDescriptor::new_without_display_handle()
    });
    // SAFETY: owner holds ANativeWindow and Java Surface until the output is dropped.
    let surface = unsafe {
        instance.create_surface_unsafe(SurfaceTargetUnsafe::RawHandle {
            raw_display_handle: Some(AndroidDisplayHandle::new().into()),
            raw_window_handle: AndroidNdkWindowHandle::new(window).into(),
        })
    }
    .ok()?;
    let adapter = block_on(instance.request_adapter(&RequestAdapterOptions {
        compatible_surface: Some(&surface),
        ..Default::default()
    }))
    .ok()?;
    let caps = surface.get_capabilities(&adapter);
    let mut config = surface.get_default_config(&adapter, width, height)?;
    config.format = *caps
        .formats
        .iter()
        .find(|f| matches!(f, TextureFormat::Rgba8Unorm | TextureFormat::Bgra8Unorm))?;
    config.present_mode = PresentMode::Fifo;
    config.alpha_mode = *caps
        .alpha_modes
        .iter()
        .find(|m| matches!(m, CompositeAlphaMode::Opaque | CompositeAlphaMode::Inherit))?;
    let (device, queue) = block_on(adapter.request_device(&DeviceDescriptor::default())).ok()?;
    if width.max(height) > device.limits().max_texture_dimension_2d {
        return None;
    }
    let failed = Arc::new(AtomicBool::new(false));
    let errors = failed.clone();
    device.on_uncaptured_error(Arc::new(move |_: Error| {
        errors.store(true, Ordering::Release)
    }));
    let lost = failed.clone();
    device.set_device_lost_callback(move |reason, _| {
        if reason != DeviceLostReason::Destroyed {
            lost.store(true, Ordering::Release)
        }
    });
    let validation = device.push_error_scope(ErrorFilter::Validation);
    surface.configure(&device, &config);
    let renderer = Compositor::new(&device, &queue, config.format);
    if block_on(validation.pop()).is_some() || failed.load(Ordering::Acquire) {
        return None;
    }
    Some(Output {
        surface,
        config,
        renderer,
        images: HashMap::new(),
        failed,
    })
}

#[unsafe(no_mangle)]
unsafe extern "C" fn krwg_open(ptr: *mut c_void, w: u32, h: u32) -> *mut Output {
    unsafe { open(ptr, w, h) }.map_or(std::ptr::null_mut(), |v| Box::into_raw(Box::new(v)))
}

#[unsafe(no_mangle)]
unsafe extern "C" fn krwg_close(ptr: *mut Output) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}
#[unsafe(no_mangle)]
unsafe extern "C" fn krwg_release(ptr: *mut Output, id: u64) {
    if let Some(o) = unsafe { ptr.as_mut() } {
        o.images.remove(&id);
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn krwg_upload(
    ptr: *mut Output,
    id: u64,
    w: u32,
    h: u32,
    x: u32,
    y: u32,
    width: u32,
    height: u32,
    pitch: u32,
    data: *const u8,
    len: usize,
) -> bool {
    let Some(o) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if data.is_null() || id == 0 || o.failed.load(Ordering::Acquire) {
        return false;
    }
    let rect = Rect {
        x,
        y,
        width,
        height,
    };
    let Some(span) = rect.span([w, h], pitch) else {
        return false;
    };
    if len < span || span > isize::MAX as usize {
        return false;
    }
    let bytes = unsafe { std::slice::from_raw_parts(data, span) };
    if let Some(image) = o.images.get(&id) {
        if image.texture.width() == w && image.texture.height() == h {
            return o.renderer.upload(image, rect, pitch, bytes).is_ok();
        }
    }
    // First upload, resize and output recreation require a full CPU snapshot.
    if width != w || height != h {
        return false;
    }
    let Ok(image) = o.renderer.image(w, h) else {
        return false;
    };
    if o.renderer.upload(&image, rect, pitch, bytes).is_err() {
        return false;
    }
    o.images.insert(id, image);
    true
}

#[unsafe(no_mangle)]
unsafe extern "C" fn krwg_present(ptr: *mut Output, commands: *const Command, count: usize) -> i32 {
    let Some(o) = (unsafe { ptr.as_mut() }) else {
        return -1;
    };
    if commands.is_null() || count == 0 || count > super::LIMIT || o.failed.load(Ordering::Acquire)
    {
        return -1;
    }
    let mut layers = Vec::with_capacity(count);
    for cmd in unsafe { std::slice::from_raw_parts(commands, count) } {
        let Some(image) = o.images.get(&cmd.id) else {
            return -1;
        };
        let blend = match cmd.blend {
            0 => Blend::Straight,
            1 => Blend::Premultiplied,
            2 => Blend::OpaqueRgb,
            3 => Blend::KeyedRgb,
            _ => return -1,
        };
        layers.push(Layer {
            image,
            rect: cmd.rect,
            blend,
        });
    }
    let frame = match o.surface.get_current_texture() {
        CurrentSurfaceTexture::Success(f) | CurrentSurfaceTexture::Suboptimal(f) => f,
        CurrentSurfaceTexture::Timeout => return 0,
        CurrentSurfaceTexture::Outdated => {
            o.surface.configure(&o.renderer.device, &o.config);
            return 0;
        }
        _ => return -1,
    };
    if o.renderer
        .draw(&frame.texture.create_view(&Default::default()), &layers)
        .is_err()
    {
        return -1;
    }
    o.renderer.queue.present(frame);
    if o.renderer.device.poll(PollType::Poll).is_err() || o.failed.load(Ordering::Acquire) {
        return -1;
    }
    1
}
