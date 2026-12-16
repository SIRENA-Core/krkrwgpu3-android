use pollster::block_on;
use raw_window_handle::{AndroidDisplayHandle, AndroidNdkWindowHandle};
use std::ffi::{CString, c_void};
use std::ptr::NonNull;
use std::sync::{
    Arc,
    atomic::{AtomicBool, Ordering},
};
use std::time::Duration;
use wgpu::{
    util::{DeviceExt, TextureBlitter},
    *,
};

unsafe extern "C" {
    fn probe_started();
    fn probe_case() -> i32;
    fn probe_current(id: u64) -> bool;
    fn probe_checkpoint(id: u64, point: i32) -> bool;
    fn probe_log(message: *const std::ffi::c_char);
}

fn log(message: String) {
    if let Ok(text) = CString::new(message) {
        // SAFETY: the probe copies the message before returning.
        unsafe {
            probe_log(text.as_ptr());
        }
    }
}

fn scenario() -> i32 {
    // SAFETY: only SDLThread reads its own test selector.
    unsafe { probe_case() }
}

fn reject_shader(device: &Device) -> bool {
    let invalid = device.push_error_scope(ErrorFilter::Validation);
    let _ = device.create_shader_module(ShaderModuleDescriptor {
        label: Some("intentional invalid shader"),
        source: ShaderSource::Wgsl("invalid shader".into()),
    });
    block_on(invalid.pop()).is_some()
}

fn check(instance: Instance, adapter: Adapter) -> Result<Probe, String> {
    let mut desc = DeviceDescriptor::default();
    if scenario() == 8 {
        desc.required_limits.max_texture_dimension_2d = u32::MAX;
    }
    let (device, queue) = block_on(adapter.request_device(&desc)).map_err(|_| "device rejected")?;
    let failed = Arc::new(AtomicBool::new(false));
    let errors = failed.clone();
    device.on_uncaptured_error(Arc::new(move |err: Error| {
        errors.store(true, Ordering::Release);
        log(format!("uncaptured {err}"));
    }));
    let lost = failed.clone();
    device.set_device_lost_callback(move |reason, _| {
        if reason != DeviceLostReason::Destroyed {
            lost.store(true, Ordering::Release);
            log(format!("device lost {reason:?}"));
        }
    });
    if !reject_shader(&device) {
        return Err("invalid shader accepted".into());
    }
    let scope = device.push_error_scope(ErrorFilter::Validation);
    let pixels = [255, 0, 0, 255, 0, 128, 0, 128, 0, 0, 0, 0, 0, 0, 255, 255];
    let size = Extent3d {
        width: 2,
        height: 2,
        depth_or_array_layers: 1,
    };
    let format = TextureFormat::Rgba8Unorm;
    let desc = TextureDescriptor {
        texture_binding_view_dimension: None,
        label: None,
        size,
        mip_level_count: 1,
        sample_count: 1,
        dimension: TextureDimension::D2,
        format,
        usage: TextureUsages::TEXTURE_BINDING,
        view_formats: &[],
    };
    let src = device.create_texture_with_data(&queue, &desc, Default::default(), &pixels);
    let dst = device.create_texture(&TextureDescriptor {
        usage: TextureUsages::RENDER_ATTACHMENT | TextureUsages::COPY_SRC,
        ..desc
    });
    let mut encoder = device.create_command_encoder(&Default::default());
    TextureBlitter::new(&device, format).copy(
        &device,
        &mut encoder,
        &src.create_view(&Default::default()),
        &dst.create_view(&Default::default()),
    );
    let read = device.create_buffer(&BufferDescriptor {
        label: None,
        size: 512,
        usage: BufferUsages::COPY_DST | BufferUsages::MAP_READ,
        mapped_at_creation: false,
    });
    encoder.copy_texture_to_buffer(
        dst.as_image_copy(),
        TexelCopyBufferInfo {
            buffer: &read,
            layout: TexelCopyBufferLayout {
                offset: 0,
                bytes_per_row: Some(256),
                rows_per_image: None,
            },
        },
        size,
    );
    let index = queue.submit([encoder.finish()]).ok_or("submit rejected")?;
    let (tx, rx) = std::sync::mpsc::channel();
    read.slice(..).map_async(MapMode::Read, move |r| {
        let _ = tx.send(r);
    });
    device
        .poll(PollType::Wait {
            submission_index: Some(index),
            timeout: Some(Duration::from_secs(5)),
        })
        .map_err(|e| format!("{e:?}"))?;
    if let Some(e) = block_on(scope.pop()) {
        return Err(e.to_string());
    }
    rx.try_recv()
        .map_err(|e| e.to_string())?
        .map_err(|e| e.to_string())?;
    let data = read
        .slice(..)
        .get_mapped_range()
        .map_err(|e| format!("{e:?}"))?;
    if data[..8] != pixels[..8] || data[256..264] != pixels[8..] || failed.load(Ordering::Acquire) {
        return Err("offscreen readback mismatch or asynchronous failure".into());
    }
    drop(data);
    read.unmap();
    Ok(Probe {
        instance,
        adapter,
        device,
        queue,
        source: src,
        failed,
    })
}

struct Probe {
    instance: Instance,
    adapter: Adapter,
    device: Device,
    queue: Queue,
    source: Texture,
    failed: Arc<AtomicBool>,
}

#[unsafe(no_mangle)]
extern "C" fn probe_create() -> *mut Probe {
    let instance = Instance::new(InstanceDescriptor {
        backends: if scenario() == 7 {
            Backends::empty()
        } else {
            Backends::VULKAN
        },
        ..InstanceDescriptor::new_without_display_handle()
    });
    let result = block_on(instance.request_adapter(&Default::default()))
        .map_err(|_| "adapter unavailable".to_string())
        .and_then(|adapter| {
            log(format!(
                "adapter {:?}, max2d {}",
                adapter.get_info(),
                adapter.limits().max_texture_dimension_2d
            ));
            check(instance, adapter)
        });
    match result {
        Ok(probe) => Box::into_raw(Box::new(probe)),
        Err(e) => {
            log(format!("startup error: {e}"));
            std::ptr::null_mut()
        }
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn probe_surface(probe: *const Probe, ptr: *mut c_void) -> i32 {
    // SAFETY: SDLThread owns the probe and holds a live ANativeWindow
    // reference to the child until the unconfigured surface is dropped.
    let Some(p) = (unsafe { probe.as_ref() }) else {
        return -1;
    };
    let Some(window) = NonNull::new(ptr) else {
        return -1;
    };
    let target = SurfaceTargetUnsafe::RawHandle {
        raw_window_handle: AndroidNdkWindowHandle::new(window).into(),
        raw_display_handle: Some(AndroidDisplayHandle::new().into()),
    };
    let surface = match unsafe { p.instance.create_surface_unsafe(target) } {
        Ok(s) => s,
        Err(e) => {
            log(format!("create surface {e}"));
            return -2;
        }
    };
    if !p.adapter.is_surface_supported(&surface) {
        return -3;
    }
    let caps = surface.get_capabilities(&p.adapter);
    log(format!("capabilities {caps:?}"));
    if caps.formats.is_empty() || caps.alpha_modes.is_empty() || caps.present_modes.is_empty() {
        return -4;
    }
    0
}

#[unsafe(no_mangle)]
unsafe extern "C" fn probe_destroy(probe: *mut Probe) {
    // SAFETY: called once on the owning thread after all leases end.
    if !probe.is_null() {
        drop(unsafe { Box::from_raw(probe) });
    }
}

// Only the private reader and owned child layer reach here. The holder's
// Surface is never passed to Vulkan. Zero identifies the private reader.
fn revoked(id: u64, point: i32) -> bool {
    // SAFETY: the callbacks exchange only atomic test state.
    unsafe { !probe_current(id) || probe_checkpoint(id, point) || !probe_current(id) }
}
fn present(
    p: &Probe,
    window: NonNull<c_void>,
    width: u32,
    height: u32,
    id: u64,
) -> Result<(), String> {
    let width = if id != 0 && scenario() == 9 {
        u32::MAX
    } else {
        width
    };
    if width == 0 || height == 0 || width.max(height) > p.device.limits().max_texture_dimension_2d {
        return Err(if id == 0 {
            "invalid size"
        } else {
            "configuration rejected"
        }
        .into());
    }
    // SAFETY: the owned native window is released after this function returns. No UI
    // callback can revoke it while configure, present or drop is in flight.
    let surface = unsafe {
        p.instance
            .create_surface_unsafe(SurfaceTargetUnsafe::RawHandle {
                raw_window_handle: AndroidNdkWindowHandle::new(window).into(),
                raw_display_handle: Some(AndroidDisplayHandle::new().into()),
            })
    }
    .map_err(|e| e.to_string())?;
    if !p.adapter.is_surface_supported(&surface) {
        return Err("unsupported reader".into());
    }
    let caps = surface.get_capabilities(&p.adapter);
    let format = TextureFormat::Rgba8Unorm;
    if !caps.formats.contains(&format)
        || !caps.present_modes.contains(&PresentMode::Fifo)
        || !caps.alpha_modes.contains(&CompositeAlphaMode::Inherit)
        || !caps.usages.contains(TextureUsages::RENDER_ATTACHMENT)
    {
        return Err("unsupported reader configuration".into());
    }
    let mut config = surface
        .get_default_config(&p.adapter, width, height)
        .ok_or("missing config")?;
    config.format = format;
    config.present_mode = PresentMode::Fifo;
    config.alpha_mode = CompositeAlphaMode::Inherit;
    let device = &p.device;
    let queue = &p.queue;
    let scope = device.push_error_scope(ErrorFilter::Validation);
    surface.configure(device, &config);
    if let Some(error) = block_on(scope.pop()) {
        return Err(error.to_string());
    }
    if id != 0 && matches!(scenario(), 5 | 6) {
        if reject_shader(device) {
            return Err("startup shader rejected".into());
        }
        return Err("invalid shader accepted".into());
    }
    let blitter = TextureBlitter::new(device, format);
    // Exercise both discarding an acquired frame and reconfiguring with no
    // outstanding image before the consumer sees the final pattern.
    for pass in 0..3 {
        if revoked(id, 0) {
            return Ok(());
        }
        let mut attempts = 0;
        let frame = loop {
            use CurrentSurfaceTexture::*;
            if revoked(id, 0) {
                return Ok(());
            }
            attempts += 1;
            match surface.get_current_texture() {
                Success(f) | Suboptimal(f) => break f,
                Timeout if attempts < 3 => std::thread::sleep(Duration::from_millis(10)),
                Outdated if attempts < 3 && !revoked(id, 0) => surface.configure(device, &config),
                other => return Err(format!("output acquire {other:?}")),
            }
        };
        if pass == 2 && revoked(id, 1) {
            return Ok(());
        }
        if pass == 0 {
            drop(frame);
            if revoked(id, 0) {
                return Ok(());
            }
            surface.configure(device, &config);
            continue;
        }
        let mut encoder = device.create_command_encoder(&Default::default());
        blitter.copy(
            device,
            &mut encoder,
            &p.source.create_view(&Default::default()),
            &frame.texture.create_view(&Default::default()),
        );
        if revoked(id, 0) {
            return Ok(());
        }
        let index = queue
            .submit([encoder.finish()])
            .ok_or("output submit rejected")?;
        if revoked(id, if pass == 2 { 3 } else { 0 }) {
            return Ok(());
        }
        if id != 0 {
            // SAFETY: SDLThread owns the one-way startup flag.
            unsafe {
                probe_started();
            }
        }
        queue.present(frame);
        if pass == 2 && revoked(id, 4) {
            return Ok(());
        }
        device
            .poll(PollType::Wait {
                submission_index: Some(index),
                timeout: Some(Duration::from_secs(5)),
            })
            .map_err(|e| format!("{e:?}"))?;
        if id == 0 {
            break;
        }
        if pass == 1 {
            log(format!("visible candidate {id}"));
            std::thread::sleep(Duration::from_millis(if id == 1 { 3000 } else { 550 }));
            if revoked(id, 0) {
                return Ok(());
            }
            if id == 2 {
                surface.configure(device, &config);
                if revoked(id, 2) {
                    return Ok(());
                }
            }
        }
    }
    drop(surface);
    if p.failed.load(Ordering::Acquire) {
        return Err("device error".into());
    }
    Ok(())
}

#[unsafe(no_mangle)]
unsafe extern "C" fn probe_present(
    probe: *const Probe,
    ptr: *mut c_void,
    w: u32,
    h: u32,
    id: u64,
) -> i32 {
    // SAFETY: borrowed synchronously from the sole SDLThread owner.
    let Some(p) = (unsafe { probe.as_ref() }) else {
        return -1;
    };
    let Some(window) = NonNull::new(ptr) else {
        return -1;
    };
    match present(p, window, w, h, id) {
        Ok(()) if !p.failed.load(Ordering::Acquire) => 0,
        Ok(()) => -3,
        Err(e) => {
            log(format!("output result: {e}"));
            -2
        }
    }
}
