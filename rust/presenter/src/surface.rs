//! v2 C ABI: a persistent presenter (device, queue, resources) plus independent surfaces.
use super::gpu::{LayerRef, MeshDraw, Renderer};
use super::Blend;
use pollster::block_on;
#[cfg(target_os = "android")]
use raw_window_handle::{AndroidDisplayHandle, AndroidNdkWindowHandle};
#[cfg(target_os = "macos")]
use raw_window_handle::{AppKitDisplayHandle, AppKitWindowHandle};
use std::ffi::c_void;
use std::ptr::NonNull;
use std::sync::{
    Arc,
    atomic::{AtomicBool, Ordering},
};
use wgpu::*;

pub struct Presenter {
    instance: Instance,
    adapter: Adapter,
    device: Device,
    queue: Queue,
    renderer: Renderer,
    failed: Arc<AtomicBool>,
}

pub struct SurfaceHandle {
    surface: Surface<'static>,
    config: SurfaceConfiguration,
    format: TextureFormat,
    last_layers: Vec<KrLayerV2FFI>,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrMeshCmdFFI {
    pub target: u64,
    pub texture: u64,
    pub mask: u64,
    pub flags: u32,
    pub blend: u32,
    pub opacity: f32,
    pub modulation: [f32; 4],
    pub uniform_color: [f32; 4],
    pub pad: [u32; 2],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct KrLayerV2FFI {
    pub resource: u64,
    pub rect: [f32; 4],
    pub blend: u32,
    pub reserved: u32,
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_abi_version() -> u32 {
    2
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_presenter_create() -> *mut Presenter {
    #[cfg(target_os = "android")]
    let backends = Backends::VULKAN;
    #[cfg(target_os = "macos")]
    let backends = Backends::METAL;
    #[cfg(not(any(target_os = "android", target_os = "macos")))]
    let backends = Backends::VULKAN | Backends::METAL;
    let instance = Instance::new(InstanceDescriptor {
        backends,
        ..InstanceDescriptor::new_without_display_handle()
    });
    let Ok(adapter) =
        block_on(instance.request_adapter(&RequestAdapterOptions::default()))
    else {
        return std::ptr::null_mut();
    };
    let Ok((device, queue)) = block_on(adapter.request_device(&DeviceDescriptor::default())) else {
        return std::ptr::null_mut();
    };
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
    let renderer = Renderer::new(&device, &queue);
    Box::into_raw(Box::new(Presenter {
        instance,
        adapter,
        device,
        queue,
        renderer,
        failed,
    }))
}

#[cfg(target_os = "android")]
unsafe fn create_platform_surface(
    instance: &Instance,
    window: NonNull<c_void>,
) -> Option<Surface<'static>> {
    // SAFETY: owner holds ANativeWindow and Java Surface until the surface is dropped.
    (unsafe {
        instance.create_surface_unsafe(SurfaceTargetUnsafe::RawHandle {
            raw_display_handle: Some(AndroidDisplayHandle::new().into()),
            raw_window_handle: AndroidNdkWindowHandle::new(window).into(),
        })
    })
    .ok()
}

#[cfg(target_os = "macos")]
unsafe fn create_platform_surface(
    instance: &Instance,
    window: NonNull<c_void>,
) -> Option<Surface<'static>> {
    // SAFETY: the caller passes a non-null retained NSView that outlives the surface;
    // wgpu attaches a metal layer to it.
    (unsafe {
        instance.create_surface_unsafe(SurfaceTargetUnsafe::RawHandle {
            raw_display_handle: Some(AppKitDisplayHandle::new().into()),
            raw_window_handle: AppKitWindowHandle::new(window).into(),
        })
    })
    .ok()
}

#[cfg(not(any(target_os = "android", target_os = "macos")))]
unsafe fn create_platform_surface(
    _instance: &Instance,
    _window: NonNull<c_void>,
) -> Option<Surface<'static>> {
    None
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_presenter_destroy(ptr: *mut Presenter) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_surface_open(
    ptr: *mut Presenter,
    native_window: *mut c_void,
    width: u32,
    height: u32,
) -> *mut SurfaceHandle {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return std::ptr::null_mut();
    };
    let Some(window) = NonNull::new(native_window) else {
        return std::ptr::null_mut();
    };
    if width == 0 || height == 0 || p.failed.load(Ordering::Acquire) {
        return std::ptr::null_mut();
    }
    let Some(surface) = (unsafe { create_platform_surface(&p.instance, window) }) else {
        return std::ptr::null_mut();
    };
    let caps = surface.get_capabilities(&p.adapter);
    let Some(mut config) = surface.get_default_config(&p.adapter, width, height) else {
        return std::ptr::null_mut();
    };
    let Some(format) = caps
        .formats
        .iter()
        .copied()
        .find(|f| matches!(f, TextureFormat::Rgba8Unorm | TextureFormat::Bgra8Unorm))
    else {
        return std::ptr::null_mut();
    };
    let Some(alpha_mode) = caps
        .alpha_modes
        .iter()
        .copied()
        .find(|m| matches!(m, CompositeAlphaMode::Opaque | CompositeAlphaMode::Inherit))
    else {
        return std::ptr::null_mut();
    };
    config.format = format;
    config.present_mode = PresentMode::Fifo;
    config.alpha_mode = alpha_mode;
    if width.max(height) > p.device.limits().max_texture_dimension_2d {
        return std::ptr::null_mut();
    }
    let validation = p.device.push_error_scope(ErrorFilter::Validation);
    surface.configure(&p.device, &config);
    if block_on(validation.pop()).is_some() || p.failed.load(Ordering::Acquire) {
        return std::ptr::null_mut();
    }
    Box::into_raw(Box::new(SurfaceHandle {
        surface,
        config,
        format,
        last_layers: Vec::new(),
    }))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_surface_close(_presenter: *mut Presenter, surface: *mut SurfaceHandle) {
    if !surface.is_null() {
        drop(unsafe { Box::from_raw(surface) });
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_texture_create(ptr: *mut Presenter, w: u32, h: u32) -> u64 {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return 0;
    };
    if p.failed.load(Ordering::Acquire) {
        return 0;
    }
    p.renderer.create_texture(w, h)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_texture_upload(
    ptr: *mut Presenter,
    texture: u64,
    x: u32,
    y: u32,
    w: u32,
    h: u32,
    pitch: u32,
    data: *const u8,
    len: usize,
) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if data.is_null() || len == 0 || texture == 0 || p.failed.load(Ordering::Acquire) {
        return false;
    }
    let bytes = unsafe { std::slice::from_raw_parts(data, len) };
    p.renderer.upload_texture(texture, x, y, w, h, pitch, bytes)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_texture_destroy(ptr: *mut Presenter, texture: u64) {
    if let Some(p) = unsafe { ptr.as_mut() } {
        if texture != 0 {
            p.renderer.destroy_resource(texture);
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_target_create(ptr: *mut Presenter, w: u32, h: u32) -> u64 {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return 0;
    };
    if p.failed.load(Ordering::Acquire) {
        return 0;
    }
    p.renderer.create_target(w, h)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_target_upload(
    ptr: *mut Presenter,
    target: u64,
    w: u32,
    h: u32,
    pitch: u32,
    data: *const u8,
    len: usize,
) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if data.is_null() || len == 0 || target == 0 || p.failed.load(Ordering::Acquire) {
        return false;
    }
    let bytes = unsafe { std::slice::from_raw_parts(data, len) };
    p.renderer.upload_target(target, w, h, pitch, bytes)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_target_read(
    ptr: *mut Presenter,
    target: u64,
    dst: *mut u8,
    len: usize,
    pitch: u32,
) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if dst.is_null() || len == 0 || target == 0 || p.failed.load(Ordering::Acquire) {
        return false;
    }
    let bytes = unsafe { std::slice::from_raw_parts_mut(dst, len) };
    p.renderer.read_target(target, bytes, pitch)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_target_destroy(ptr: *mut Presenter, target: u64) {
    if let Some(p) = unsafe { ptr.as_mut() } {
        if target != 0 {
            p.renderer.destroy_resource(target);
        }
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_target_clear(ptr: *mut Presenter, target: u64, rgba: u32) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if target == 0 || p.failed.load(Ordering::Acquire) {
        return false;
    }
    p.renderer.clear_target(target, rgba)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_draw_mesh(
    ptr: *mut Presenter,
    cmd: *const KrMeshCmdFFI,
    vertices: *const f32,
    vertex_count: u32,
    indices: *const u16,
    index_count: u32,
) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if cmd.is_null()
        || vertices.is_null()
        || indices.is_null()
        || vertex_count == 0
        || index_count == 0
        || p.failed.load(Ordering::Acquire)
    {
        return false;
    }
    let Ok(vertex_len) = usize::try_from(vertex_count).ok().and_then(|v| v.checked_mul(4)).ok_or(()) else {
        return false;
    };
    let Ok(index_len) = usize::try_from(index_count) else {
        return false;
    };
    let cmd = unsafe { *cmd };
    let vertices = unsafe { std::slice::from_raw_parts(vertices, vertex_len) };
    let indices = unsafe { std::slice::from_raw_parts(indices, index_len) };
    let draw = MeshDraw {
        target: cmd.target,
        texture: cmd.texture,
        mask: cmd.mask,
        flags: cmd.flags,
        blend: cmd.blend,
        opacity: cmd.opacity,
        modulation: cmd.modulation,
        uniform_color: cmd.uniform_color,
        vertices,
        indices,
    };
    p.renderer.draw_mesh(&draw)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_present_layers(
    presenter: *mut Presenter,
    surface: *mut SurfaceHandle,
    layers: *const KrLayerV2FFI,
    count: usize,
) -> i32 {
    let Some(p) = (unsafe { presenter.as_mut() }) else {
        return -1;
    };
    let Some(s) = (unsafe { surface.as_mut() }) else {
        return -1;
    };
    if layers.is_null()
        || count == 0
        || count > super::LIMIT
        || p.failed.load(Ordering::Acquire)
    {
        return -1;
    }
    let mut refs = Vec::with_capacity(count);
    for raw in unsafe { std::slice::from_raw_parts(layers, count) } {
        let blend = match raw.blend {
            0 => Blend::Straight,
            1 => Blend::Premultiplied,
            2 => Blend::OpaqueRgb,
            3 => Blend::KeyedRgb,
            _ => return -1,
        };
        refs.push(LayerRef {
            resource: raw.resource,
            rect: raw.rect,
            blend,
        });
    }
    let frame = match s.surface.get_current_texture() {
        CurrentSurfaceTexture::Success(f) | CurrentSurfaceTexture::Suboptimal(f) => f,
        CurrentSurfaceTexture::Timeout => return 0,
        CurrentSurfaceTexture::Outdated => {
            s.surface.configure(&p.device, &s.config);
            return 0;
        }
        _ => return -1,
    };
    let view = frame.texture.create_view(&Default::default());
    if p.renderer.draw_layers(s.format, &view, &refs).is_err() {
        return -1;
    }
    s.last_layers = unsafe { std::slice::from_raw_parts(layers, count) }.to_vec();
    p.queue.present(frame);
    if p.device.poll(PollType::Poll).is_err() || p.failed.load(Ordering::Acquire) {
        return -1;
    }
    1
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_surface_capture(
    presenter: *mut Presenter,
    surface: *mut SurfaceHandle,
    dst: *mut u8,
    length: usize,
    pitch: u32,
) -> bool {
    let Some(p) = (unsafe { presenter.as_mut() }) else {
        return false;
    };
    let Some(s) = (unsafe { surface.as_mut() }) else {
        return false;
    };
    let width = s.config.width;
    let height = s.config.height;
    if dst.is_null() || pitch / 4 < width || s.last_layers.is_empty() {
        return false;
    }
    let Some(required) = (height as usize)
        .checked_sub(1)
        .and_then(|rows| rows.checked_mul(pitch as usize))
        .and_then(|v| v.checked_add(width as usize * 4))
    else {
        return false;
    };
    if length < required {
        return false;
    }
    let mut refs = Vec::with_capacity(s.last_layers.len());
    for raw in &s.last_layers {
        let blend = match raw.blend {
            0 => Blend::Straight,
            1 => Blend::Premultiplied,
            2 => Blend::OpaqueRgb,
            3 => Blend::KeyedRgb,
            _ => return false,
        };
        refs.push(LayerRef {
            resource: raw.resource,
            rect: raw.rect,
            blend,
        });
    }
    let Some(bytes) = p.renderer.capture_layers(width, height, &refs) else {
        return false;
    };

    let dst = unsafe { std::slice::from_raw_parts_mut(dst, length) };
    for y in 0..height as usize {
        let src = y * width as usize * 4;
        let out = y * pitch as usize;
        dst[out..out + width as usize * 4]
            .copy_from_slice(&bytes[src..src + width as usize * 4]);
    }
    true
}
