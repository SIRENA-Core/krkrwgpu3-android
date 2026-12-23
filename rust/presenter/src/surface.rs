//! v2 C ABI: a persistent presenter (device, queue, resources) plus independent surfaces.
use super::gpu::{LayerOp, LayerRef, MAX_INDICES, MAX_VERTICES, MeshDraw, Renderer};
use super::Blend;
use pollster::block_on;
#[cfg(target_os = "android")]
use raw_window_handle::{AndroidDisplayHandle, AndroidNdkWindowHandle};
#[cfg(target_os = "macos")]
use raw_window_handle::{AppKitDisplayHandle, AppKitWindowHandle};
use std::ffi::{c_char, c_void};
use std::ptr::NonNull;
use std::sync::{
    Arc, Mutex,
    atomic::{AtomicBool, Ordering},
};
use wgpu::*;

static LAST_ERROR: Mutex<Option<String>> = Mutex::new(None);

fn set_last_error(message: impl Into<String>) {
    if let Ok(mut slot) = LAST_ERROR.lock() {
        *slot = Some(message.into());
    }
}

fn clear_last_error() {
    if let Ok(mut slot) = LAST_ERROR.lock() {
        *slot = None;
    }
}

fn error_detail() -> Option<String> {
    LAST_ERROR.lock().ok().and_then(|slot| slot.clone())
}

fn summarize_wgpu_error(error: &Error) -> String {
    let text = format!("{:?}", error);
    let chars: Vec<char> = text.chars().collect();
    if chars.len() <= 640 {
        return text;
    }
    let head: String = chars[..360].iter().collect();
    let tail: String = chars[chars.len() - 260..].iter().collect();
    format!("{} ... {}", head, tail)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_last_error(dst: *mut c_char, capacity: usize) -> bool {
    let Some(message) = error_detail() else {
        if !dst.is_null() && capacity > 0 {
            unsafe { *dst = 0 };
        }
        return false;
    };
    if dst.is_null() || capacity == 0 {
        return true;
    }
    let bytes = message.as_bytes();
    let copy_len = bytes.len().min(capacity - 1);
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr() as *const c_char, dst, copy_len);
        *dst.add(copy_len) = 0;
    }
    true
}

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
pub struct KrLayerOpCmdFFI {
    pub dst: u64,
    pub src: u64,
    pub src2: u64,
    pub dst_rect: [u32; 4],
    pub src_rect: [u32; 4],
    pub mode: u32,
    pub flags: u32,
    pub opacity: f32,
    pub fill_color: [f32; 4],
    pub src3: u64,
    pub src3_rect: [u32; 4],
    pub param0: i32,
    pub param1: i32,
    pub src2_rect: [u32; 4],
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
    clear_last_error();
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
    let adapter = match block_on(
        instance.request_adapter(&RequestAdapterOptions::default()),
    ) {
        Ok(adapter) => adapter,
        Err(error) => {
            set_last_error(format!("request_adapter failed: {:?}", error));
            return std::ptr::null_mut();
        }
    };
    let (device, queue) = match block_on(
        adapter.request_device(&DeviceDescriptor::default()),
    ) {
        Ok(pair) => pair,
        Err(error) => {
            set_last_error(format!("request_device failed: {:?}", error));
            return std::ptr::null_mut();
        }
    };
    let failed = Arc::new(AtomicBool::new(false));
    let errors = failed.clone();
    device.on_uncaptured_error(Arc::new(move |error: Error| {
        set_last_error(format!(
            "uncaptured wgpu error: {}",
            summarize_wgpu_error(&error)
        ));
        errors.store(true, Ordering::Release)
    }));
    let lost = failed.clone();
    device.set_device_lost_callback(move |reason, _| {
        if reason != DeviceLostReason::Destroyed {
            set_last_error(format!("wgpu device lost: {:?}", reason));
            lost.store(true, Ordering::Release)
        }
    });
    let validation = device.push_error_scope(ErrorFilter::Validation);
    let renderer = Renderer::new(&device, &queue);
    if let Some(error) = block_on(validation.pop()) {
        set_last_error(format!(
            "presenter validation failed: {}",
            summarize_wgpu_error(&error)
        ));
        return std::ptr::null_mut();
    }
    clear_last_error();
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

// Release scratch snapshot textures and poll completed GPU work. Hosts call
// this on memory-pressure/compact events so scratch VRAM is not retained when
// the application is backgrounded or the system asks for memory.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_presenter_trim_caches(ptr: *mut Presenter) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    p.renderer.release_snapshots();
    if p.device.poll(PollType::Poll).is_err() {
        set_last_error("presenter trim cache poll failed");
        return false;
    }
    true
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_presenter_discard_frame(ptr: *mut Presenter) {
    if let Some(p) = unsafe { ptr.as_mut() } {
        p.renderer.discard_frame();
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
        set_last_error("invalid presenter handle");
        return std::ptr::null_mut();
    };
    let Some(window) = NonNull::new(native_window) else {
        set_last_error("invalid native window handle");
        return std::ptr::null_mut();
    };
    if width == 0 || height == 0 {
        set_last_error(format!("invalid surface size {}x{}", width, height));
        return std::ptr::null_mut();
    }
    if p.failed.load(Ordering::Acquire) {
        if error_detail().is_none() {
            set_last_error("presenter is in a failed state");
        }
        return std::ptr::null_mut();
    }
    let Some(surface) = (unsafe { create_platform_surface(&p.instance, window) }) else {
        set_last_error("create_surface failed");
        return std::ptr::null_mut();
    };
    let caps = surface.get_capabilities(&p.adapter);
    let Some(mut config) = surface.get_default_config(&p.adapter, width, height) else {
        set_last_error("surface has no default configuration");
        return std::ptr::null_mut();
    };
    let Some(format) = caps
        .formats
        .iter()
        .copied()
        .find(|f| matches!(f, TextureFormat::Rgba8Unorm | TextureFormat::Bgra8Unorm))
    else {
        set_last_error(format!(
            "no supported surface format (available: {:?})",
            caps.formats
        ));
        return std::ptr::null_mut();
    };
    let Some(alpha_mode) = caps
        .alpha_modes
        .iter()
        .copied()
        .find(|m| matches!(m, CompositeAlphaMode::Opaque | CompositeAlphaMode::Inherit))
    else {
        set_last_error(format!(
            "no supported alpha mode (available: {:?})",
            caps.alpha_modes
        ));
        return std::ptr::null_mut();
    };
    config.format = format;
    config.present_mode = PresentMode::Fifo;
    config.alpha_mode = alpha_mode;
    if width.max(height) > p.device.limits().max_texture_dimension_2d {
        set_last_error(format!(
            "surface size {}x{} exceeds max texture dimension {}",
            width,
            height,
            p.device.limits().max_texture_dimension_2d
        ));
        return std::ptr::null_mut();
    }
    let validation = p.device.push_error_scope(ErrorFilter::Validation);
    surface.configure(&p.device, &config);
    if let Some(error) = block_on(validation.pop()) {
        set_last_error(format!(
            "surface configure validation failed: {}",
            summarize_wgpu_error(&error)
        ));
        return std::ptr::null_mut();
    }
    if p.failed.load(Ordering::Acquire) {
        if error_detail().is_none() {
            set_last_error("presenter failed during surface configure");
        }
        return std::ptr::null_mut();
    }
    clear_last_error();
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
pub unsafe extern "C" fn krwg_target_upload_rect(
    ptr: *mut Presenter,
    target: u64,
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
    if data.is_null() || len == 0 || target == 0 || p.failed.load(Ordering::Acquire) {
        return false;
    }
    let bytes = unsafe { std::slice::from_raw_parts(data, len) };
    p.renderer
        .upload_target_rect(target, x, y, w, h, pitch, bytes)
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
pub unsafe extern "C" fn krwg_target_read_top_down(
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
    p.renderer.read_target_top_down(target, bytes, pitch)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_target_read_rect_top_down(
    ptr: *mut Presenter,
    target: u64,
    x: u32,
    y: u32,
    width: u32,
    height: u32,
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
    p.renderer
        .read_target_rect_top_down(target, x, y, width, height, bytes, pitch)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_target_read_pixel(
    ptr: *mut Presenter,
    target: u64,
    x: u32,
    y: u32,
    out: *mut u32,
) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if target == 0 || out.is_null() || p.failed.load(Ordering::Acquire) {
        return false;
    }
    let Some(pixel) = p.renderer.read_target_pixel(target, x, y) else {
        return false;
    };
    unsafe {
        *out = pixel;
    }
    true
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_layer_op(
    ptr: *mut Presenter,
    cmd: *const KrLayerOpCmdFFI,
) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if cmd.is_null() || p.failed.load(Ordering::Acquire) {
        return false;
    }
    let raw = unsafe { *cmd };
    p.renderer.layer_op(&LayerOp {
        dst: raw.dst,
        src: raw.src,
        src2: raw.src2,
        dst_rect: raw.dst_rect,
        src_rect: raw.src_rect,
        mode: raw.mode,
        flags: raw.flags,
        opacity: raw.opacity,
        fill_color: raw.fill_color,
        src3: raw.src3,
        src3_rect: raw.src3_rect,
        param0: raw.param0,
        param1: raw.param1,
        src2_rect: raw.src2_rect,
    })
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn krwg_target_copy_to_texture(
    ptr: *mut Presenter,
    target: u64,
    texture: u64,
) -> bool {
    let Some(p) = (unsafe { ptr.as_mut() }) else {
        return false;
    };
    if target == 0 || texture == 0 || p.failed.load(Ordering::Acquire) {
        return false;
    }
    p.renderer.copy_target_to_texture(target, texture)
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
    if cmd.is_null() || p.failed.load(Ordering::Acquire) {
        return false;
    }
    let cmd = unsafe { *cmd };
    let scissor = {
        let w = cmd.pad[1] & 0xffff;
        let h = cmd.pad[1] >> 16;
        if w == 0 || h == 0 {
            None
        } else {
            Some([cmd.pad[0] & 0xffff, cmd.pad[0] >> 16, w, h])
        }
    };
    let stencil_clear = cmd.flags & (1 << 28) != 0;
    if stencil_clear {
        // ClearStencil needs no mesh vertices/indices; keep the documented
        // contract usable with null pointers and zero counts.
        let draw = MeshDraw {
            target: cmd.target,
            texture: cmd.texture,
            mask: cmd.mask,
            flags: cmd.flags,
            blend: cmd.blend,
            opacity: cmd.opacity,
            modulation: cmd.modulation,
            uniform_color: cmd.uniform_color,
            vertices: &[],
            indices: &[],
            scissor,
        };
        return p.renderer.draw_mesh(&draw);
    }
    if vertices.is_null()
        || indices.is_null()
        || vertex_count == 0
        || index_count == 0
        || vertex_count > MAX_VERTICES
        || index_count > MAX_INDICES
    {
        return false;
    }
    let Ok(vertex_len) = usize::try_from(vertex_count).ok().and_then(|v| v.checked_mul(4)).ok_or(()) else {
        return false;
    };
    let Ok(index_len) = usize::try_from(index_count) else {
        return false;
    };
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
        scissor,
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
        CurrentSurfaceTexture::Timeout => {
            if let Err(error) = p.renderer.flush_and_poll() {
                set_last_error(format!("offscreen flush failed: {error}"));
                p.failed.store(true, Ordering::Release);
                return -1;
            }
            if p.failed.load(Ordering::Acquire) {
                if error_detail().is_none() {
                    set_last_error("presenter failed during offscreen flush");
                }
                return -1;
            }
            return 0;
        }
        // Occluded is a normal transient state (fullscreen/minimize/covered
        // window). Flush any offscreen work and signal it separately so hosts
        // skip the frame without counting a failed present.
        CurrentSurfaceTexture::Occluded => {
            if let Err(error) = p.renderer.flush_and_poll() {
                set_last_error(format!("offscreen flush failed: {error}"));
                p.failed.store(true, Ordering::Release);
                return -1;
            }
            if p.failed.load(Ordering::Acquire) {
                if error_detail().is_none() {
                    set_last_error("presenter failed during offscreen flush");
                }
                return -1;
            }
            return -3;
        }
        CurrentSurfaceTexture::Outdated | CurrentSurfaceTexture::Lost => {
            // Surface must be reconfigured (size/format change or lost swapchain).
            // Capture validation failures so a persistently broken configuration
            // reports an error instead of looping forever on -4.
            let scope = p.device.push_error_scope(ErrorFilter::Validation);
            s.surface.configure(&p.device, &s.config);
            let configure_error = block_on(scope.pop());
            if let Some(error) = configure_error {
                set_last_error(format!(
                    "surface reconfigure failed: {}",
                    summarize_wgpu_error(&error)
                ));
                p.failed.store(true, Ordering::Release);
                return -1;
            }
            if let Err(error) = p.renderer.flush_and_poll() {
                set_last_error(format!("offscreen flush failed: {error}"));
                p.failed.store(true, Ordering::Release);
                return -1;
            }
            if p.failed.load(Ordering::Acquire) {
                if error_detail().is_none() {
                    set_last_error("presenter failed during offscreen flush");
                }
                return -1;
            }
            return -4;
        }
        _ => return -1,
    };
    let view = frame.texture.create_view(&Default::default());
    if let Err(error) = p.renderer.draw_layers(s.format, &view, &refs) {
        set_last_error(format!("present layers failed: {error}"));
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
