use kr_presenter::{Blend, Compositor, Layer, LayerOp, LayerRef, MeshDraw, Rect, Renderer};
use wgpu::*;
#[test]
fn real_gpu() {
    let instance = Instance::new(InstanceDescriptor {
        backends: Backends::METAL | Backends::VULKAN,
        ..InstanceDescriptor::new_without_display_handle()
    });
    let adapter = pollster::block_on(instance.request_adapter(&Default::default())).unwrap();
    println!("{:?}", adapter.get_info());
    let (device, queue) =
        pollster::block_on(adapter.request_device(&DeviceDescriptor::default())).unwrap();
    let format = TextureFormat::Rgba8Unorm;
    let mut c = Compositor::new(&device, &queue, format);
    let image = c.image(2, 2).unwrap();
    let full = Rect {
        x: 0,
        y: 0,
        width: 2,
        height: 2,
    };
    let mut data = vec![
        255, 0, 0, 255, 0, 255, 0, 128, 123, 45, 67, 89, 0, 0, 255, 0, 0, 0, 0, 0,
    ];
    assert!(c.upload(&image, full, 12, &data[..19]).is_err());
    assert!(c.upload(&image, full, 7, &data).is_err());
    assert!(
        c.upload(
            &image,
            Rect {
                x: u32::MAX,
                ..full
            },
            12,
            &data
        )
        .is_err()
    );
    assert!(
        c.upload(&image, Rect { height: 0, ..full }, 12, &data)
            .is_err()
    );
    c.upload(&image, full, 12, &data).unwrap();
    data.clear();
    c.upload(
        &image,
        Rect {
            x: 1,
            y: 1,
            width: 1,
            height: 1,
        },
        12,
        &[0, 0, 255, 255],
    )
    .unwrap();
    let size = Extent3d {
        width: 6,
        height: 2,
        depth_or_array_layers: 1,
    };
    let dst = device.create_texture(&TextureDescriptor {
        label: None,
        size,
        mip_level_count: 1,
        sample_count: 1,
        dimension: TextureDimension::D2,
        format,
        usage: TextureUsages::RENDER_ATTACHMENT | TextureUsages::COPY_SRC,
        view_formats: &[],
        texture_binding_view_dimension: None,
    });
    let layer = |x: f32, blend| Layer {
        image: &image,
        rect: [x / 6., 0., 2. / 6., 1.],
        blend,
    };
    c.draw(
        &dst.create_view(&Default::default()),
        &[layer(1., Blend::Straight), layer(3., Blend::OpaqueRgb)],
    )
    .unwrap();
    let read = device.create_buffer(&BufferDescriptor {
        label: None,
        size: 512,
        usage: BufferUsages::COPY_DST | BufferUsages::MAP_READ,
        mapped_at_creation: false,
    });
    let mut encoder = device.create_command_encoder(&Default::default());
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
    let index = queue.submit([encoder.finish()]).unwrap();
    let (tx, rx) = std::sync::mpsc::channel();
    read.slice(..).map_async(MapMode::Read, move |r| {
        let _ = tx.send(r);
    });
    device
        .poll(PollType::Wait {
            submission_index: Some(index),
            timeout: Some(std::time::Duration::from_secs(5)),
        })
        .unwrap();
    rx.try_recv().unwrap().unwrap();
    let data = read.slice(..).get_mapped_range().unwrap();
    assert_eq!(
        &data[..24],
        &[
            0, 0, 0, 255, 255, 0, 0, 255, 0, 128, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 0,
            255
        ]
    );
    assert_eq!(
        &data[256..280],
        &[
            0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 0,
            255
        ]
    );
    drop(data);
    read.unmap();
}

const QUAD_VERTS: [f32; 16] = [
    -1.0, 1.0, 0.0, 0.0, 1.0, 1.0, 1.0, 0.0, -1.0, -1.0, 0.0, 1.0, 1.0, -1.0, 1.0, 1.0,
];
const QUAD_INDICES: [u16; 6] = [0, 2, 1, 1, 2, 3];

fn test_device() -> Option<(Device, Queue)> {
    let instance = Instance::new(InstanceDescriptor {
        backends: Backends::METAL | Backends::VULKAN,
        ..InstanceDescriptor::new_without_display_handle()
    });
    let adapter = pollster::block_on(instance.request_adapter(&Default::default())).ok()?;
    println!("{:?}", adapter.get_info());
    Some(pollster::block_on(adapter.request_device(&DeviceDescriptor::default())).ok()?)
}

fn read_texture(
    device: &Device,
    queue: &Queue,
    texture: &Texture,
    width: u32,
    height: u32,
) -> Vec<u8> {
    let aligned = (width * 4).div_ceil(256) * 256;
    let size = u64::from(aligned) * u64::from(height);
    let buffer = device.create_buffer(&BufferDescriptor {
        label: None,
        size,
        usage: BufferUsages::COPY_DST | BufferUsages::MAP_READ,
        mapped_at_creation: false,
    });
    let mut encoder = device.create_command_encoder(&Default::default());
    encoder.copy_texture_to_buffer(
        texture.as_image_copy(),
        TexelCopyBufferInfo {
            buffer: &buffer,
            layout: TexelCopyBufferLayout {
                offset: 0,
                bytes_per_row: Some(aligned),
                rows_per_image: Some(height),
            },
        },
        Extent3d {
            width,
            height,
            depth_or_array_layers: 1,
        },
    );
    let index = queue.submit([encoder.finish()]).unwrap();
    let slice = buffer.slice(..);
    let (tx, rx) = std::sync::mpsc::channel();
    slice.map_async(MapMode::Read, move |r| {
        let _ = tx.send(r);
    });
    device
        .poll(PollType::Wait {
            submission_index: Some(index),
            timeout: Some(std::time::Duration::from_secs(5)),
        })
        .unwrap();
    rx.try_recv().unwrap().unwrap();
    let mapped = slice.get_mapped_range().unwrap();
    let mut out = Vec::with_capacity((width * height * 4) as usize);
    for y in 0..height as usize {
        let off = y * aligned as usize;
        out.extend_from_slice(&mapped[off..off + width as usize * 4]);
    }
    drop(mapped);
    buffer.unmap();
    out
}

fn factor(kind: &str, c: &[f64; 4], d: &[f64; 4], channel: usize) -> f64 {
    match kind {
        "zero" => 0.0,
        "one" => 1.0,
        "src" => c[channel],
        "src_alpha" => c[3],
        "one_minus_src_alpha" => 1.0 - c[3],
        "dst" => d[channel],
        _ => unreachable!(),
    }
}

fn blend_expected(
    mode: u32,
    src: [f64; 4],
    dst: [f64; 4],
    opacity: f64,
    modulation: [f64; 4],
    uniform: [f64; 4],
    uniform_enabled: bool,
    mask: Option<f64>,
    inverted: bool,
) -> [u8; 4] {
    let mut c = src;
    if let Some(m) = mask {
        let m = if inverted { 1.0 - m } else { m };
        for v in c.iter_mut() {
            *v *= m;
        }
    }
    if uniform_enabled {
        c = [uniform[0], uniform[1], uniform[2], uniform[3] * c[3]];
    }
    for i in 0..4 {
        c[i] *= modulation[i];
    }
    c[3] *= opacity;
    if matches!(mode, 30 | 31 | 32) {
        for i in 0..3 {
            c[i] *= c[3];
        }
    }
    let (src_factor, dst_factor) = match mode {
        0 | 3 | 21 => ("src_alpha", "one_minus_src_alpha"),
        1 | 4 => ("dst", "one"),
        30 => ("one", "one_minus_src_alpha"),
        31 => ("one", "one"),
        32 => ("dst", "one_minus_src_alpha"),
        _ => unreachable!(),
    };
    let (alpha_src, alpha_dst, alpha_max) = match mode {
        0 | 3 => ("one", "one", true),
        1 | 4 | 31 | 32 => ("zero", "one", false),
        21 => ("src_alpha", "one_minus_src_alpha", false),
        30 => ("one", "one_minus_src_alpha", false),
        _ => unreachable!(),
    };
    let mut out = [0u8; 4];
    for ch in 0..3 {
        let v = factor(src_factor, &c, &dst, ch) * c[ch]
            + factor(dst_factor, &c, &dst, ch) * dst[ch];
        out[ch] = (v.clamp(0.0, 1.0) * 255.0).round() as u8;
    }
    let s = factor(alpha_src, &c, &dst, 3) * c[3];
    let d = factor(alpha_dst, &c, &dst, 3) * dst[3];
    let a = if alpha_max { s.max(d) } else { s + d };
    out[3] = (a.clamp(0.0, 1.0) * 255.0).round() as u8;
    out
}

#[test]
fn mesh_mask_target_contract() {
    let Some((device, queue)) = test_device() else {
        panic!("no gpu adapter");
    };
    let mut r = Renderer::new(&device, &queue);
    let tex = r.create_texture(2, 2);
    assert_ne!(tex, 0);
    let src_pixels: [u8; 16] = [
        255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 128, 255, 255, 255, 64,
    ];
    assert!(r.upload_texture(tex, 0, 0, 2, 2, 8, &src_pixels));
    assert!(!r.upload_texture(tex, 1, 1, 2, 2, 8, &src_pixels));
    assert!(!r.upload_texture(tex, 0, 0, 2, 2, 4, &src_pixels));
    assert_eq!(r.create_texture(0, 2), 0);
    assert_eq!(r.create_texture(9000, 2), 0);
    let mask = r.create_target(2, 2);
    assert_ne!(mask, 0);
    assert_eq!(r.create_target(0, 2), 0);
    let mask_pixels: [u8; 16] = [
        0, 0, 0, 0, 0, 0, 0, 255, 0, 0, 0, 128, 0, 0, 0, 64,
    ];
    assert!(r.upload_target_rect(mask, 0, 0, 2, 2, 8, &mask_pixels));
    assert!(!r.upload_target_rect(mask, 0, 0, 3, 2, 12, &[0u8; 64]));
    assert!(!r.upload_texture(mask, 0, 0, 2, 2, 8, &mask_pixels));
    let dst = r.create_target(2, 2);
    assert_ne!(dst, 0);
    assert!(!r.clear_target(tex, 0));

    // Orientation and premultiplied normal over transparent.
    assert!(r.clear_target(dst, 0));
    assert!(r.draw_mesh(&MeshDraw {
        target: dst,
        texture: tex,
        mask: 0,
        flags: 0,
        blend: 30,
        opacity: 1.0,
        modulation: [1.0; 4],
        uniform_color: [0.0; 4],
        vertices: &QUAD_VERTS,
        indices: &QUAD_INDICES,
        scissor: None,
    }));
    let mut out = [0u8; 16];
    assert!(r.read_target(dst, &mut out, 8));
    // read_target returns bottom-up rows (image bottom row first).
    let expected: [[u8; 4]; 4] = [
        [0, 0, 128, 128],
        [64, 64, 64, 64],
        [255, 0, 0, 255],
        [0, 128, 0, 128],
    ];
    for p in 0..4 {
        for ch in 0..4 {
            assert!(
                (out[p * 4 + ch] as i32 - expected[p][ch] as i32).abs() <= 2,
                "pixel {p} ch {ch}: got {} expected {} ({:?})",
                out[p * 4 + ch],
                expected[p][ch],
                out
            );
        }
    }

    // Each blend mode with background, modulation, opacity, uniform color and inverted mask.
    let bg = [40u8, 80, 120, 200];
    let uniform = [200.0 / 255.0, 100.0 / 255.0, 50.0 / 255.0, 180.0 / 255.0];
    let modulation = [0.9f64, 0.8, 0.7, 0.6];
    let opacity = 0.75f64;
    let rgba = u32::from(bg[0])
        | (u32::from(bg[1]) << 8)
        | (u32::from(bg[2]) << 16)
        | (u32::from(bg[3]) << 24);
    for &(mode, uniform_enabled, inverted) in &[
        (0u32, false, true),
        (3u32, false, true),
        (1u32, false, true),
        (4u32, false, true),
        (21u32, true, true),
        (30u32, false, true),
        (31u32, false, true),
        (32u32, false, true),
        (30u32, false, false),
    ] {
        assert!(r.clear_target(dst, rgba));
        assert!(r.draw_mesh(&MeshDraw {
            target: dst,
            texture: tex,
            mask,
            flags: u32::from(inverted) | (u32::from(uniform_enabled) << 1),
            blend: mode,
            opacity: opacity as f32,
            modulation: [
                modulation[0] as f32,
                modulation[1] as f32,
                modulation[2] as f32,
                modulation[3] as f32,
            ],
            uniform_color: [
                uniform[0] as f32,
                uniform[1] as f32,
                uniform[2] as f32,
                uniform[3] as f32,
            ],
            vertices: &QUAD_VERTS,
            indices: &QUAD_INDICES,
            scissor: None,
        }));
        let mut out = [0u8; 16];
        assert!(r.read_target(dst, &mut out, 8));
        for p in 0..4 {
            let src = [
                f64::from(src_pixels[p * 4]) / 255.0,
                f64::from(src_pixels[p * 4 + 1]) / 255.0,
                f64::from(src_pixels[p * 4 + 2]) / 255.0,
                f64::from(src_pixels[p * 4 + 3]) / 255.0,
            ];
            let d = [
                f64::from(bg[0]) / 255.0,
                f64::from(bg[1]) / 255.0,
                f64::from(bg[2]) / 255.0,
                f64::from(bg[3]) / 255.0,
            ];
            let m = f64::from(mask_pixels[p * 4 + 3]) / 255.0;
            let exp = blend_expected(
                mode,
                src,
                d,
                opacity,
                modulation,
                uniform,
                uniform_enabled,
                Some(m),
                inverted,
            );
            let out_offset = ((1 - p / 2) * 2 + p % 2) * 4;
            for ch in 0..4 {
                assert!(
                    (out[out_offset + ch] as i32 - exp[ch] as i32).abs() <= 2,
                    "mode {mode} inv {inverted} pixel {p} ch {ch}: got {} expected {} ({:?})",
                    out[out_offset + ch],
                    exp[ch],
                    out
                );
            }
        }
    }

    // Validation rejects invalid ids, aliases and index bounds.
    let good = MeshDraw {
        target: dst,
        texture: tex,
        mask: 0,
        flags: 0,
        blend: 30,
        opacity: 1.0,
        modulation: [1.0; 4],
        uniform_color: [0.0; 4],
        vertices: &QUAD_VERTS,
        indices: &QUAD_INDICES,
        scissor: None,
    };
    assert!(!r.draw_mesh(&MeshDraw { texture: dst, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { target: 9999, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { texture: 9999, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { mask: 9999, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { mask: dst, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { blend: 6, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { blend: 99, ..good }));
    // Bit 31 selects nearest-neighbor texture sampling.
    assert!(r.draw_mesh(&MeshDraw { flags: 1 << 31, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { indices: &[0, 2, 4], ..good }));
    assert!(!r.draw_mesh(&MeshDraw { vertices: &QUAD_VERTS[..12], ..good }));
    assert!(!r.draw_mesh(&MeshDraw { opacity: f32::NAN, ..good }));

    // Clear value, upload and readback round trip; readback validates pitch and length.
    assert!(r.clear_target(dst, 0x44332211));
    let mut out = [0u8; 16];
    assert!(r.read_target(dst, &mut out, 8));
    assert_eq!(out, [0x11, 0x22, 0x33, 0x44].repeat(4).as_slice());
    assert!(!r.read_target(dst, &mut out, 4));
    assert!(!r.read_target(dst, &mut out[..12], 8));
    let pattern: [u8; 16] = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];
    assert!(r.upload_target(dst, 2, 2, 8, &pattern));
    assert!(r.read_target(dst, &mut out, 8));
    // Target upload accepts top-down rows and read_target flips physical rows
    // back, so the legacy upload/read pair is an identity round trip.
    assert_eq!(out, pattern);

    // Destroy invalidates handles.
    r.destroy_resource(tex);
    assert!(!r.upload_texture(tex, 0, 0, 2, 2, 8, &src_pixels));
    assert!(!r.draw_mesh(&good));
}

#[test]
fn layers_reference_targets() {
    let Some((device, queue)) = test_device() else {
        panic!("no gpu adapter");
    };
    let mut r = Renderer::new(&device, &queue);
    let src = r.create_texture(1, 1);
    assert!(r.upload_texture(src, 0, 0, 1, 1, 4, &[10, 20, 30, 255]));
    let target = r.create_target(2, 2);
    assert!(r.clear_target(target, 0));
    assert!(r.draw_mesh(&MeshDraw {
        target,
        texture: src,
        mask: 0,
        flags: 0,
        blend: 30,
        opacity: 1.0,
        modulation: [1.0; 4],
        uniform_color: [0.0; 4],
        vertices: &QUAD_VERTS,
        indices: &QUAD_INDICES,
        scissor: None,
    }));
    let mut target_bytes = [0u8; 16];
    assert!(r.read_target(target, &mut target_bytes, 8));
    for p in 0..4 {
        for ch in 0..4 {
            assert!((target_bytes[p * 4 + ch] as i32 - [10, 20, 30, 255][ch] as i32).abs() <= 2);
        }
    }
    let out = device.create_texture(&TextureDescriptor {
        label: None,
        size: Extent3d {
            width: 2,
            height: 2,
            depth_or_array_layers: 1,
        },
        mip_level_count: 1,
        sample_count: 1,
        dimension: TextureDimension::D2,
        format: TextureFormat::Rgba8Unorm,
        usage: TextureUsages::RENDER_ATTACHMENT | TextureUsages::COPY_SRC,
        view_formats: &[],
        texture_binding_view_dimension: None,
    });
    let view = out.create_view(&Default::default());
    let layer = LayerRef {
        resource: target,
        rect: [0.0, 0.0, 1.0, 1.0],
        blend: Blend::Premultiplied,
    };
    r.draw_layers(TextureFormat::Rgba8Unorm, &view, &[layer])
        .unwrap();
    let data = read_texture(&device, &queue, &out, 2, 2);
    for p in 0..4 {
        for ch in 0..3 {
            assert!(
                (data[p * 4 + ch] as i32 - [10, 20, 30][ch] as i32).abs() <= 2,
                "layer pixel {p}: {:?}",
                data
            );
        }
        assert_eq!(data[p * 4 + 3], 255);
    }
    let bad = LayerRef {
        resource: 9999,
        rect: [0.0, 0.0, 1.0, 1.0],
        blend: Blend::Straight,
    };
    assert!(r.draw_layers(TextureFormat::Rgba8Unorm, &view, &[bad]).is_err());
    assert!(
        r.draw_layers(
            TextureFormat::Rgba8Unorm,
            &view,
            &[LayerRef {
                resource: target,
                rect: [0.0, 0.0, 0.0, 1.0],
                blend: Blend::Straight,
            }]
        )
        .is_err()
    );
}

// Independent byte reference for TVPCompositor.cpp::LayerBlendPixel.
#[test]
fn layer_rect_matches_software() {
    let (device, queue) = test_device().expect("no gpu adapter");
    let mut r = Renderer::new(&device, &queue);
    let texture = r.create_texture(1, 1);
    let target = r.create_target(1, 1);
    let src = [201, 17, 93, 128];
    let base = [122, 234, 5, 181];
    let fill = [31, 92, 216, 42];
    assert!(r.upload_texture(texture, 0, 0, 1, 1, 4, &src));
    for op in [0, 107, 255] {
        for mode in 0..=10 {
            assert!(r.upload_target(target, 1, 1, 4, &base));
            let mut expected = base;
            for _ in 0..2 {
                assert!(r.draw_mesh(&MeshDraw {
                    target,
                    texture,
                    mask: 0,
                    flags: 0,
                    blend: 100 + mode,
                    opacity: op as f32 / 255.0,
                    modulation: [1.0; 4],
                    uniform_color: fill.map(|v| v as f32 / 255.0),
                    vertices: &QUAD_VERTS,
                    indices: &QUAD_INDICES,
                    scissor: None,
                }));
                for ch in 0..4 {
                    let d = expected[ch] as i32;
                    let s = src[ch] as i32;
                    let scaled = 255 - (((255 - s) * op) >> 8);
                    expected[ch] = match (mode, ch) {
                        (0, _) | (8 | 9, 0..=2) | (10, 3) => s,
                        (1, _) => d + (((s - d) * ((128 * op) >> 8)) >> 8),
                        (2, _) => d + (((s - d) * op) >> 8),
                        (3 | 6 | 8, 3) | (10, _) => d,
                        (3, _) => d + ((s * op) >> 8),
                        (4, 3) => d - s,
                        (4, _) => d - scaled,
                        (5, 3) => 0,
                        (5 | 6, _) => (d * scaled) >> 8,
                        (7, _) => fill[ch],
                        (9, 3) => 255,
                        _ => unreachable!(),
                    }
                    .clamp(0, 255) as u8;
                }
            }
            let mut out = [0; 4];
            assert!(r.read_target(target, &mut out, 4));
            assert_eq!(out, expected, "mode={mode} opacity={op}");
        }
    }
}

#[test]
fn readback_retires_in_flight_sources_without_present() {
    let (device, queue) = test_device().expect("no gpu adapter");
    let mut r = Renderer::new(&device, &queue);
    let target = r.create_target(1, 1);
    for i in 0..64 {
        let texture = r.create_texture(1, 1);
        let pixel = [i, 42, 123, 255];
        assert!(r.upload_texture(texture, 0, 0, 1, 1, 4, &pixel));
        assert!(r.draw_mesh(&MeshDraw {
            target,
            texture,
            mask: 0,
            flags: 0,
            blend: 100,
            opacity: 1.0,
            modulation: [1.0; 4],
            uniform_color: [0.0; 4],
            vertices: &QUAD_VERTS,
            indices: &QUAD_INDICES,
            scissor: None,
        }));
        r.destroy_resource(texture);
        assert!(!r.read_target(target, &mut [], 4));
        let mut out = [0; 4];
        assert!(r.read_target(target, &mut out, 4));
        assert_eq!(out, pixel);
        assert!(!r.upload_texture(texture, 0, 0, 1, 1, 4, &pixel));
    }
}

#[test]
fn layer_op_top_down_all_modes_and_subrects() {
    let (device, queue) = test_device().expect("no gpu adapter");
    let mut r = Renderer::new(&device, &queue);

    // 4x4 top-down target and source textures
    let dst = r.create_target(4, 4);
    let src = r.create_target(4, 4);
    let src2 = r.create_target(4, 4);
    assert_ne!(dst, 0);
    assert_ne!(src, 0);
    assert_ne!(src2, 0);

    // Distinct corners to verify top-down row order (no vertical flip)
    let mut src_px = [0u8; 4 * 4 * 4];
    for y in 0..4 {
        for x in 0..4 {
            let i = (y * 4 + x) * 4;
            src_px[i] = 40 + (x as u8) * 50;
            src_px[i + 1] = 30 + (y as u8) * 60;
            src_px[i + 2] = 180;
            src_px[i + 3] = 128;
        }
    }
    assert!(r.upload_target_rect(src, 0, 0, 4, 4, 16, &src_px));

    // Verify top-down readback matches uploaded bytes identically
    let mut readback = [0u8; 4 * 4 * 4];
    assert!(r.read_target_top_down(src, &mut readback, 16));
    assert_eq!(readback, src_px);

    // Sub-rect dirty upload + Copy into inner 2x2 preserving border pixels
    let border = [10u8, 20, 30, 200];
    let mut dst_init = [0u8; 4 * 4 * 4];
    for p in 0..16 {
        dst_init[p * 4..p * 4 + 4].copy_from_slice(&border);
    }
    assert!(r.upload_target_rect(dst, 0, 0, 4, 4, 16, &dst_init));
    assert!(r.layer_op(&LayerOp {
        dst,
        src,
        src2: 0,
        dst_rect: [1, 1, 2, 2],
        src_rect: [2, 1, 2, 2],
        src2_rect: [0; 4],
        mode: 0, // Copy
        flags: 0,
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    assert!(r.read_target_top_down(dst, &mut readback, 16));
    // Border untouched
    assert_eq!(&readback[0..4], &border);
    assert_eq!(&readback[(3 * 4 + 3) * 4..(3 * 4 + 3) * 4 + 4], &border);
    // Inner (1,1) got src(2,1)
    assert_eq!(&readback[(1 * 4 + 1) * 4..(1 * 4 + 1) * 4 + 4], &src_px[(1 * 4 + 2) * 4..(1 * 4 + 2) * 4 + 4]);
    // Inner (2,2) got src(3,2)
    assert_eq!(&readback[(2 * 4 + 2) * 4..(2 * 4 + 2) * 4 + 4], &src_px[(2 * 4 + 3) * 4..(2 * 4 + 3) * 4 + 4]);

    // Verify self-aliasing (src == dst) copy from (1,1,2,2) -> (0,0,2,2)
    let saved_inner = readback[(1 * 4 + 1) * 4..(1 * 4 + 1) * 4 + 4].to_vec();
    assert!(r.layer_op(&LayerOp {
        dst,
        src: dst,
        src2: 0,
        dst_rect: [0, 0, 2, 2],
        src_rect: [1, 1, 2, 2],
        src2_rect: [0; 4],
        mode: 0,
        flags: 0,
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    assert!(r.read_target_top_down(dst, &mut readback, 16));
    assert_eq!(&readback[0..4], &saved_inner[..]);

    // Verify upload-ordering hazard: queue Copy from src -> dst, then overwrite src before readback!
    let px_a = [200u8, 10, 20, 255];
    let px_b = [10u8, 220, 30, 255];
    assert!(r.upload_target_rect(src, 0, 0, 1, 1, 4, &px_a));
    assert!(r.layer_op(&LayerOp {
        dst,
        src,
        src2: 0,
        dst_rect: [0, 0, 1, 1],
        src_rect: [0, 0, 1, 1],
        src2_rect: [0; 4],
        mode: 0,
        flags: 0,
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    // Immediately overwrite src before dst is read — must auto-flush pending frame first!
    assert!(r.upload_target_rect(src, 0, 0, 1, 1, 4, &px_b));
    assert!(r.read_target_top_down(dst, &mut readback, 16));
    assert_eq!(&readback[0..4], &px_a, "upload hazard: dst saw overwritten src");

    // Verify blend modes on 1x1 pixel against exact reference
    let d_px = [80u8, 120, 200, 180];
    let s_px = [200u8, 60, 100, 128];
    let s2_px = [40u8, 220, 50, 200];
    let fill = [240u8, 30, 150, 90];
    let opa = 0.5f32;
    let d = d_px.map(|v| v as f32 / 255.0);
    let s = s_px.map(|v| v as f32 / 255.0);
    let s2 = s2_px.map(|v| v as f32 / 255.0);
    let f = fill.map(|v| v as f32 / 255.0);
    let sa = s[3] * opa;
    assert!(r.upload_target_rect(src, 0, 0, 1, 1, 4, &s_px));
    assert!(r.upload_target_rect(src2, 0, 0, 1, 1, 4, &s2_px));

    let approx = |got: [u8; 4], exp: [f32; 4], label: &str| {
        for ch in 0..4 {
            let e = (exp[ch].clamp(0.0, 1.0) * 255.0).round() as i32;
            assert!(
                (got[ch] as i32 - e).abs() <= 2,
                "{label} ch {ch}: got {} expected {e} (got={got:?})",
                got[ch]
            );
        }
    };

    let dodge = |dc: f32, sc: f32| -> f32 {
        if sc >= 1.0 - (0.5 / 255.0) { 1.0 } else { (dc / (1.0 - sc)).min(1.0) }
    };
    let burn = |dc: f32, sc: f32| -> f32 {
        if sc <= (0.5 / 255.0) { 0.0 } else { 1.0 - ((1.0 - dc) / sc).min(1.0) }
    };
    let overlay = |dc: f32, sc: f32| -> f32 {
        if dc < 0.5 { 2.0 * dc * sc } else { 1.0 - 2.0 * (1.0 - dc) * (1.0 - sc) }
    };
    let soft_light = |dc: f32, sc: f32| -> f32 {
        if dc <= 0.0 {
            0.0
        } else if sc >= 128.0 / 255.0 {
            dc.powf((128.0 / 255.0) / sc)
        } else {
            dc.powf(2.0 * (1.0 - sc))
        }
    };
    let mix3 = |a: [f32; 4], b: [f32; 3], t: f32, alpha: f32| -> [f32; 4] {
        [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t, alpha]
    };

    let cases: &[(u32, [f32; 4], &str)] = &[
        (0, s, "Copy"),
        (1, [s[0], s[1], s[2], 1.0], "CopyOpaqueImage"),
        (2, [s[0], s[1], s[2], d[3]], "CopyColor"),
        (3, [d[0], d[1], d[2], s[3]], "CopyMask"),
        (4, f, "FillARGB"),
        (5, [f[0], f[1], f[2], d[3]], "FillColor"),
        (6, [d[0], d[1], d[2], f[3]], "FillMask"),
        (7, [d[0], d[1], d[2], d[3] * (1.0 - opa)], "RemoveConstOpacity"),
        (8, mix3(d, [s[0], s[1], s[2]], sa, d[3]), "AlphaBlend"),
        (9, [(s[0] * opa + d[0] * (1.0 - sa)).min(1.0), (s[1] * opa + d[1] * (1.0 - sa)).min(1.0), (s[2] * opa + d[2] * (1.0 - sa)).min(1.0), d[3]], "AdditiveAlphaBlend"),
        (10, mix3(d, [f[0], f[1], f[2]], opa, d[3]), "ConstColorAlphaBlend"),
        (11, mix3(d, [s[0], s[1], s[2]], opa, d[3]), "ConstAlphaBlend_HDA"),
        (12, [s[0] + (s2[0] - s[0]) * opa, s[1] + (s2[1] - s[1]) * opa, s[2] + (s2[2] - s[2]) * opa, 0.0], "ConstAlphaBlend_SD"),
        (13, [(d[0] + s[0] * opa).min(1.0), (d[1] + s[1] * opa).min(1.0), (d[2] + s[2] * opa).min(1.0), d[3]], "AddBlend"),
        (14, mix3(d, [(d[0] + s[0]).min(1.0), (d[1] + s[1]).min(1.0), (d[2] + s[2]).min(1.0)], sa, d[3]), "PsAddBlend"),
        (15, [(f[0] * opa + d[0] * (1.0 - opa)).min(1.0), (f[1] * opa + d[1] * (1.0 - opa)).min(1.0), (f[2] * opa + d[2] * (1.0 - opa)).min(1.0), opa + d[3] * (1.0 - opa)], "ConstColorAlphaBlend_a"),
        (16, [d[0] + (s[0] - d[0]) * opa, d[1] + (s[1] - d[1]) * opa, d[2] + (s[2] - d[2]) * opa, 0.0], "ConstAlphaBlend"),
        (17, [(s[0] * sa + d[0] * (1.0 - sa)).min(1.0), (s[1] * sa + d[1] * (1.0 - sa)).min(1.0), (s[2] * sa + d[2] * (1.0 - sa)).min(1.0), sa + d[3] * (1.0 - sa)], "AlphaBlend_a"),
        (18, [(s[0] * opa + d[0] * (1.0 - sa)).min(1.0), (s[1] * opa + d[1] * (1.0 - sa)).min(1.0), (s[2] * opa + d[2] * (1.0 - sa)).min(1.0), sa + d[3] * (1.0 - sa)], "AdditiveAlphaBlend_a"),
        (19, [(s[0] + d[0] * (1.0 - opa)).min(1.0), (s[1] + d[1] * (1.0 - opa)).min(1.0), (s[2] + d[2] * (1.0 - opa)).min(1.0), opa + d[3] * (1.0 - opa)], "ConstAlphaBlend_a"),
        (20, {
            let oa = sa + d[3] * (1.0 - sa);
            [(s[0] * sa + d[0] * d[3] * (1.0 - sa)) / oa, (s[1] * sa + d[1] * d[3] * (1.0 - sa)) / oa, (s[2] * sa + d[2] * d[3] * (1.0 - sa)) / oa, oa]
        }, "AlphaBlend_d"),
        (21, {
            let oa = opa + d[3] * (1.0 - opa);
            [(s[0] * opa + d[0] * d[3] * (1.0 - opa)) / oa, (s[1] * opa + d[1] * d[3] * (1.0 - opa)) / oa, (s[2] * opa + d[2] * d[3] * (1.0 - opa)) / oa, oa]
        }, "ConstAlphaBlend_d"),
        (22, {
            let oa = opa + d[3] * (1.0 - opa);
            [(f[0] * opa + d[0] * d[3] * (1.0 - opa)) / oa, (f[1] * opa + d[1] * d[3] * (1.0 - opa)) / oa, (f[2] * opa + d[2] * d[3] * (1.0 - opa)) / oa, oa]
        }, "ConstColorAlphaBlend_d"),
        (23, [(d[0] - (1.0 - s[0]) * opa).max(0.0), (d[1] - (1.0 - s[1]) * opa).max(0.0), (d[2] - (1.0 - s[2]) * opa).max(0.0), d[3]], "SubBlend"),
        (24, mix3(d, [(d[0] + s[0] - 1.0).max(0.0), (d[1] + s[1] - 1.0).max(0.0), (d[2] + s[2] - 1.0).max(0.0)], sa, d[3]), "PsSubBlend"),
        (25, [dodge(d[0], s[0] * opa), dodge(d[1], s[1] * opa), dodge(d[2], s[2] * opa), d[3]], "ColorDodgeBlend"),
        (26, mix3(d, [dodge(d[0], s[0]), dodge(d[1], s[1]), dodge(d[2], s[2])], sa, d[3]), "PsColorDodgeBlend"),
        (27, [dodge(d[0], s[0] * sa), dodge(d[1], s[1] * sa), dodge(d[2], s[2] * sa), d[3]], "PsColorDodge5Blend"),
        (28, [s[0] + (s2[0] - s[0]) * opa, s[1] + (s2[1] - s[1]) * opa, s[2] + (s2[2] - s[2]) * opa, s[3] + (s2[3] - s[3]) * opa], "ConstAlphaBlend_SD_a"),
        (29, {
            let opa_i = (opa * 255.0).round();
            let opa_adj = if opa_i > 127.0 { opa_i + 1.0 } else { opa_i };
            let iopa = 256.0 - opa_adj;
            let a1 = ((s[3] * 255.0).round() * iopa / 256.0).floor() / 255.0;
            let a2 = ((s2[3] * 255.0).round() * opa_adj / 256.0).floor() / 255.0;
            let alpha = if a1 > 0.0 { a2 / (a1 * (1.0 - a2) + a2) } else { 1.0 };
            [
                s[0] + (s2[0] - s[0]) * alpha,
                s[1] + (s2[1] - s[1]) * alpha,
                s[2] + (s2[2] - s[2]) * alpha,
                s[3] + (s2[3] - s[3]) * opa,
            ]
        }, "ConstAlphaBlend_SD_d"),
        (30, mix3(d, [d[0].min(s[0]), d[1].min(s[1]), d[2].min(s[2])], opa, d[3]), "DarkenBlend"),
        (31, mix3(d, [d[0].min(s[0]), d[1].min(s[1]), d[2].min(s[2])], sa, d[3]), "PsDarkenBlend"),
        (32, mix3(d, [d[0].max(s[0]), d[1].max(s[1]), d[2].max(s[2])], opa, d[3]), "LightenBlend"),
        (33, mix3(d, [d[0].max(s[0]), d[1].max(s[1]), d[2].max(s[2])], sa, d[3]), "PsLightenBlend"),
        (34, mix3(d, [overlay(d[0], s[0]), overlay(d[1], s[1]), overlay(d[2], s[2])], sa, d[3]), "PsOverlayBlend"),
        (35, mix3(d, [overlay(s[0], d[0]), overlay(s[1], d[1]), overlay(s[2], d[2])], sa, d[3]), "PsHardLightBlend"),
        (36, mix3(d, [soft_light(d[0], s[0]), soft_light(d[1], s[1]), soft_light(d[2], s[2])], sa, d[3]), "PsSoftLightBlend"),
        (37, mix3(d, [burn(d[0], s[0]), burn(d[1], s[1]), burn(d[2], s[2])], sa, d[3]), "PsColorBurnBlend"),
        (38, mix3(d, [(d[0] - s[0]).abs(), (d[1] - s[1]).abs(), (d[2] - s[2]).abs()], sa, d[3]), "PsDiffBlend"),
        (39, [(d[0] - s[0] * sa).abs(), (d[1] - s[1] * sa).abs(), (d[2] - s[2] * sa).abs(), d[3]], "PsDiff5Blend"),
        (40, [d[0] * (1.0 - opa + opa * s[0]), d[1] * (1.0 - opa + opa * s[1]), d[2] * (1.0 - opa + opa * s[2]), d[3]], "MulBlend"),
        (41, [d[0] * (1.0 - sa + sa * s[0]), d[1] * (1.0 - sa + sa * s[1]), d[2] * (1.0 - sa + sa * s[2]), d[3]], "PsMulBlend"),
        (42, [d[0] + (s[0] * opa) * (1.0 - d[0]), d[1] + (s[1] * opa) * (1.0 - d[1]), d[2] + (s[2] * opa) * (1.0 - d[2]), d[3]], "ScreenBlend"),
        (43, [d[0] + (s[0] * sa) * (1.0 - d[0]), d[1] + (s[1] * sa) * (1.0 - d[1]), d[2] + (s[2] * sa) * (1.0 - d[2]), d[3]], "PsScreenBlend"),
        (44, mix3(d, [d[0] + s[0] - 2.0 * d[0] * s[0], d[1] + s[1] - 2.0 * d[1] * s[1], d[2] + s[2] - 2.0 * d[2] * s[2]], sa, d[3]), "PsExclusionBlend"),
    ];
    assert_eq!(cases.len(), 45);

    for &(mode, exp, name) in cases {
        assert!(r.upload_target_rect(dst, 0, 0, 1, 1, 4, &d_px));
        let needs_src = !matches!(mode, 4 | 5 | 6 | 7 | 10 | 15 | 22);
        let needs_src2 = matches!(mode, 12 | 28 | 29);
        assert!(
            r.layer_op(&LayerOp {
                dst,
                src: if needs_src { src } else { 0 },
                src2: if needs_src2 { src2 } else { 0 },
                dst_rect: [0, 0, 1, 1],
                src_rect: [0, 0, 1, 1],
                src2_rect: [0, 0, 1, 1],
                mode,
                flags: 0,
                opacity: opa,
                fill_color: f,
                src3: 0,
                src3_rect: [0; 4],
                param0: 0,
                param1: 0,
            }),
            "layer_op failed for {name}"
        );
        assert!(r.read_target_top_down(dst, &mut readback, 16));
        approx([readback[0], readback[1], readback[2], readback[3]], exp, name);
    }

    // Verify 100 batched fast-path alpha blends execute cleanly in one submit
    assert!(r.upload_target_rect(dst, 0, 0, 4, 4, 16, &dst_init));
    for _ in 0..100 {
        assert!(r.layer_op(&LayerOp {
            dst,
            src,
            src2: 0,
            dst_rect: [0, 0, 4, 4],
            src_rect: [0, 0, 4, 4],
            src2_rect: [0; 4],
            mode: 8,
            flags: 0,
            opacity: 0.25,
            fill_color: [0.0; 4],
            src3: 0,
            src3_rect: [0; 4],
            param0: 0,
            param1: 0,
        }));
    }
    assert!(r.read_target_top_down(dst, &mut readback, 16));
    assert_eq!(readback[3], border[3], "AlphaBlend must preserve dst alpha");

    // Verify stretch (2x2 -> 4x4) nearest & linear plus invalid bounds rejection
    let small = r.create_target(2, 2);
    let small_px: [u8; 16] = [
        255, 0, 0, 255, 0, 255, 0, 255, // top row: R, G
        0, 0, 255, 255, 255, 255, 0, 255, // bottom row: B, Y
    ];
    assert!(r.upload_target_rect(small, 0, 0, 2, 2, 8, &small_px));
    assert!(r.layer_op(&LayerOp {
        dst,
        src: small,
        src2: 0,
        dst_rect: [0, 0, 4, 4],
        src_rect: [0, 0, 2, 2],
        src2_rect: [0; 4],
        mode: 0,
        flags: 0, // nearest
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    assert!(r.read_target_top_down(dst, &mut readback, 16));
    assert_eq!(&readback[0..4], &[255, 0, 0, 255]);
    assert_eq!(&readback[4..8], &[255, 0, 0, 255]);
    assert_eq!(&readback[8..12], &[0, 255, 0, 255]);
    assert_eq!(&readback[(3 * 4 + 3) * 4..(3 * 4 + 3) * 4 + 4], &[255, 255, 0, 255]);

    // Linear stretch produces smooth intermediate values between R and G
    assert!(r.layer_op(&LayerOp {
        dst,
        src: small,
        src2: 0,
        dst_rect: [0, 0, 4, 4],
        src_rect: [0, 0, 2, 2],
        src2_rect: [0; 4],
        mode: 0,
        flags: 1, // linear
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    assert!(r.read_target_top_down(dst, &mut readback, 16));
    assert!(readback[4] > 0 && readback[4] < 255 && readback[5] > 0 && readback[5] < 255);

    // Out-of-bounds dst_rect / unknown mode must be rejected cleanly
    assert!(!r.layer_op(&LayerOp {
        dst,
        src: small,
        src2: 0,
        dst_rect: [2, 2, 3, 3],
        src_rect: [0, 0, 2, 2],
        src2_rect: [0; 4],
        mode: 0,
        flags: 0,
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    assert!(!r.layer_op(&LayerOp {
        dst,
        src: small,
        src2: 0,
        dst_rect: [0, 0, 2, 2],
        src_rect: [0, 0, 2, 2],
        src2_rect: [0; 4],
        mode: 999,
        flags: 0,
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
}

fn test_renderer() -> (Device, Queue, Renderer) {
    let instance = Instance::new(InstanceDescriptor {
        backends: Backends::METAL | Backends::VULKAN,
        ..InstanceDescriptor::new_without_display_handle()
    });
    let adapter = pollster::block_on(instance.request_adapter(&Default::default())).unwrap();
    let (device, queue) =
        pollster::block_on(adapter.request_device(&DeviceDescriptor::default())).unwrap();
    let renderer = Renderer::new(&device, &queue);
    (device, queue, renderer)
}

#[test]
fn high_vertex_frame_preserves_both_batches_and_discards_unsubmitted_work() {
    let (_device, _queue, mut r) = test_renderer();
    let white = r.create_texture(1, 1);
    assert!(r.upload_texture(white, 0, 0, 1, 1, 4, &[255; 4]));
    let dst = r.create_target(4, 4);
    assert!(r.clear_target(dst, 0));

    // Fill the vertex batch with left-half draws, then draw the right half
    // across the flush boundary. Keep the index count and raster work small.
    let mut vertices = QUAD_VERTS.repeat(16384);
    vertices[4] = 0.0;
    vertices[12] = 0.0;
    for i in 0..17 {
        if i == 16 {
            vertices[0] = 0.0;
            vertices[8] = 0.0;
            vertices[4] = 1.0;
            vertices[12] = 1.0;
        }
        assert!(r.draw_mesh(&MeshDraw {
            target: dst,
            texture: white,
            mask: 0,
            flags: 0,
            blend: 30,
            opacity: 1.0,
            modulation: [1.0; 4],
            uniform_color: [0.0; 4],
            vertices: &vertices,
            indices: &QUAD_INDICES,
            scissor: None,
        }));
    }
    let mut pixels = [0u8; 64];
    assert!(r.read_target_top_down(dst, &mut pixels, 16));
    assert_eq!(pixels, [255; 64]);

    assert!(r.clear_target(dst, 0));
    r.discard_frame();
    pixels.fill(0);
    assert!(r.read_target_top_down(dst, &mut pixels, 16));
    assert_eq!(pixels, [255; 64]);
}

#[test]
fn validation_failure_preserves_retired_resources_for_pending_frame() {
    let (_device, _queue, mut r) = test_renderer();
    let dst = r.create_target(4, 4);
    let src = r.create_target(4, 4);
    // Targets are 4x4; upload 4x4 top-down pixels (pitch is 16 bytes).
    let mut px = vec![0u8; 4 * 4 * 4];
    for i in 0..16 {
        px[i * 4..i * 4 + 4].copy_from_slice(&[255, 0, 0, 255]);
    }
    assert!(r.upload_target_rect(src, 0, 0, 4, 4, 16, &px));
    assert!(r.layer_op(&LayerOp {
        dst,
        src,
        src2: 0,
        dst_rect: [0, 0, 4, 4],
        src_rect: [0, 0, 4, 4],
        src2_rect: [0; 4],
        mode: 0,
        flags: 0,
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    // Queue references src; destroy moves it to the retired set until flushed.
    r.destroy_resource(src);
    // Validation failure before taking the pending frame must not release retired.
    assert!(r.capture_layers(4, 4, &[]).is_none());
    let mut out = vec![0u8; 4 * 4 * 4];
    assert!(r.read_target_top_down(dst, &mut out, 16));
    assert_eq!(&out[0..4], &[255, 0, 0, 255]);
}

#[test]
fn snapshot_retention_is_bounded_and_releaseable() {
    let (_device, _queue, mut r) = test_renderer();
    // 2048x2120 * 4 = ~17.4 MiB > 16 MiB retention cap: released after flush.
    let dst = r.create_target(2048, 2120);
    let src = r.create_target(1, 1);
    let px = [255u8, 255, 255, 255];
    assert!(r.upload_target_rect(src, 0, 0, 1, 1, 4, &px));
    assert!(r.layer_op(&LayerOp {
        dst,
        src,
        src2: 0,
        dst_rect: [0, 0, 2048, 2120],
        src_rect: [0, 0, 1, 1],
        src2_rect: [0; 4],
        mode: 20,
        flags: 0,
        opacity: 0.5,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    assert!(r.flush_and_poll().is_ok());
    assert_eq!(r.cached_snapshot_bytes(), 0);

    // A small snapshot is reusable, and explicit trim releases it on compact.
    let small = r.create_target(64, 64);
    let small_src = r.create_target(4, 4);
    let spx = [255u8, 0, 0, 255].repeat(16);
    assert!(r.upload_target_rect(small_src, 0, 0, 4, 4, 16, &spx));
    assert!(r.layer_op(&LayerOp {
        dst: small,
        src: small_src,
        src2: 0,
        dst_rect: [0, 0, 64, 64],
        src_rect: [0, 0, 4, 4],
        src2_rect: [0; 4],
        mode: 20,
        flags: 0,
        opacity: 0.5,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    let mut small_out = vec![0u8; 64 * 64 * 4];
    assert!(r.read_target_top_down(small, &mut small_out, 64 * 4));
    assert!(r.cached_snapshot_bytes() > 0);
    r.release_snapshots();
    assert_eq!(r.cached_snapshot_bytes(), 0);
}

#[test]
fn oversized_snapshot_layer_op_is_rejected_for_cpu_fallback() {
    let (_device, _queue, mut r) = test_renderer();
    // 4096x3200 * 4 = ~50 MiB > 48 MiB single snapshot cap.
    let dst = r.create_target(4096, 3200);
    let src = r.create_target(1, 1);
    assert!(!r.layer_op(&LayerOp {
        dst,
        src,
        src2: 0,
        dst_rect: [0, 0, 4096, 3200],
        src_rect: [0, 0, 1, 1],
        src2_rect: [0; 4],
        mode: 20,
        flags: 0,
        opacity: 0.5,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
}

#[test]
fn copy_target_to_texture_preserves_orientation() {
    let Some((device, queue)) = test_device() else {
        return;
    };
    let mut r = Renderer::new(&device, &queue);
    let src = r.create_target(4, 4);
    let tex = r.create_texture(4, 4);
    let dst = r.create_target(4, 4);
    assert!(src != 0 && tex != 0 && dst != 0);
    let mut pattern = vec![0u8; 4 * 4 * 4];
    for y in 0..4usize {
        for x in 0..4usize {
            let p = &mut pattern[(y * 4 + x) * 4..(y * 4 + x) * 4 + 4];
            p[0] = (y * 60 + x) as u8;
            p[1] = (x * 50 + y * 10) as u8;
            p[2] = (y * 30 + x * 7) as u8;
            p[3] = 255;
        }
    }
    assert!(r.upload_target_rect(src, 0, 0, 4, 4, 16, &pattern));
    assert!(r.copy_target_to_texture(src, tex));
    assert!(r.layer_op(&LayerOp {
        dst,
        src: tex,
        src2: 0,
        dst_rect: [0, 0, 4, 4],
        src_rect: [0, 0, 4, 4],
        src2_rect: [0; 4],
        mode: 0,
        flags: 0,
        opacity: 1.0,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    let mut out = vec![0u8; 4 * 4 * 4];
    assert!(r.read_target_top_down(dst, &mut out, 16));
    assert_eq!(out, pattern);
}

#[test]
fn read_target_rect_top_down_copies_only_requested_region() {
    let Some((device, queue)) = test_device() else {
        return;
    };
    let mut r = Renderer::new(&device, &queue);
    let target = r.create_target(4, 4);
    let mut pattern = vec![0u8; 4 * 4 * 4];
    for y in 0..4usize {
        for x in 0..4usize {
            let p = &mut pattern[(y * 4 + x) * 4..(y * 4 + x) * 4 + 4];
            p[0] = (y * 40 + x) as u8;
            p[1] = (x * 30 + y * 5) as u8;
            p[2] = (y * 20 + x * 3) as u8;
            p[3] = 255;
        }
    }
    assert!(r.upload_target_rect(target, 0, 0, 4, 4, 16, &pattern));
    let mut out = vec![0xAAu8; 2 * 8];
    assert!(r.read_target_rect_top_down(target, 1, 1, 2, 2, &mut out, 8));
    for row in 0..2usize {
        for col in 0..2usize {
            let src = ((row + 1) * 4 + (col + 1)) * 4;
            let dst = row * 8 + col * 4;
            assert_eq!(&out[dst..dst + 4], &pattern[src..src + 4]);
        }
    }
    let mut small = vec![0u8; 4];
    assert!(!r.read_target_rect_top_down(target, 3, 3, 2, 1, &mut small, 8));
    assert!(!r.read_target_rect_top_down(target, 0, 0, 0, 1, &mut small, 8));
}


#[test]
fn gpu_generated_mask_stays_aligned() {
    let Some((device, queue)) = test_device() else {
        return;
    };
    let mut r = Renderer::new(&device, &queue);
    let white = r.create_texture(1, 1);
    assert!(r.upload_texture(white, 0, 0, 1, 1, 4, &[255; 4]));
    let mask = r.create_target(4, 4);
    let dst = r.create_target(4, 4);
    let mut upper = QUAD_VERTS;
    upper[9] = 0.0;
    upper[13] = 0.0;
    let mut result = Vec::new();
    for (target, mask_id, vertices, flags) in [
        (mask, 0, &upper, 0),
        (dst, mask, &QUAD_VERTS, 0),
        (dst, mask, &QUAD_VERTS, 1),
    ] {
        assert!(r.clear_target(target, 0));
        assert!(r.draw_mesh(&MeshDraw {
            target,
            texture: white,
            mask: mask_id,
            flags,
            blend: 30,
            opacity: 1.0,
            modulation: [1.0; 4],
            uniform_color: [0.0; 4],
            vertices,
            indices: &QUAD_INDICES,
            scissor: None,
        }));
        let mut pixels = [0u8; 64];
        assert!(r.read_target_top_down(target, &mut pixels, 16));
        result.push([pixels[3], pixels[19], pixels[35], pixels[51]]);
    }
    assert_eq!(result, [[255, 255, 0, 0], [255, 255, 0, 0], [0, 0, 255, 255]]);
}

#[test]
fn layer_op_src2_self_alias_uses_src2_rect_origin() {
    let Some((device, queue)) = test_device() else {
        return;
    };
    let mut r = Renderer::new(&device, &queue);
    let dst = r.create_target(4, 4);
    let src = r.create_texture(4, 4);
    let mut dst_px = vec![0u8; 4 * 4 * 4];
    for y in 0..4usize {
        for x in 0..4usize {
            let p = &mut dst_px[(y * 4 + x) * 4..(y * 4 + x) * 4 + 4];
            p[0] = (x * 40 + 10) as u8;
            p[1] = (y * 40 + 10) as u8;
            p[2] = 0;
            p[3] = 255;
        }
    }
    assert!(r.upload_target_rect(dst, 0, 0, 4, 4, 16, &dst_px));
    assert!(r.upload_texture(src, 0, 0, 4, 4, 16, &[0, 0, 255, 255].repeat(16)));
    assert!(r.layer_op(&LayerOp {
        dst,
        src,
        src2: dst,
        dst_rect: [0, 0, 2, 2],
        src_rect: [0, 0, 2, 2],
        src2_rect: [1, 1, 2, 2],
        mode: 28, // ConstAlphaBlend_SD_a: mix(src, src2, opacity)
        flags: 0,
        opacity: 0.5,
        fill_color: [0.0; 4],
        src3: 0,
        src3_rect: [0; 4],
        param0: 0,
        param1: 0,
    }));
    let mut out = vec![0u8; 4 * 4 * 4];
    assert!(r.read_target_top_down(dst, &mut out, 16));
    // dst(0,0) should mix src(0,0) with dst(1,1), not dst(0,0).
    let g = out[1] as i32;
    assert!((g - 25).abs() <= 2, "green={g} out={out:?}");
}

#[test]
fn orthogonal_snapshot_requirements_flush_instead_of_dropping_frame() {
    let Some((device, queue)) = test_device() else {
        return;
    };
    let mut r = Renderer::new(&device, &queue);
    let a = r.create_target(4096, 1);
    let b = r.create_target(1, 4096);
    let src = r.create_texture(1, 1);
    assert!(r.upload_texture(src, 0, 0, 1, 1, 4, &[255, 255, 255, 255]));
    for (dst, rect) in [(a, [0u32, 0, 4096, 1]), (b, [0u32, 0, 1, 4096])] {
        assert!(r.layer_op(&LayerOp {
            dst,
            src,
            src2: 0,
            dst_rect: rect,
            src_rect: [0, 0, 1, 1],
            src2_rect: [0; 4],
            mode: 20, // AlphaBlend_d: needs destination snapshot
            flags: 0,
            opacity: 0.5,
            fill_color: [0.0; 4],
            src3: 0,
            src3_rect: [0; 4],
            param0: 0,
            param1: 0,
        }));
    }
    assert!(r.flush_and_poll().is_ok());
}

#[test]
fn read_target_rect_rejects_zero_extent() {
    let Some((device, queue)) = test_device() else {
        return;
    };
    let mut r = Renderer::new(&device, &queue);
    let target = r.create_target(4, 4);
    let mut out = vec![0u8; 4 * 4 * 4];
    assert!(!r.read_target_rect_top_down(target, 0, 0, 0, 0, &mut out, 16));
    assert!(!r.read_target_rect_top_down(target, 0, 0, 0, 1, &mut out, 16));
}

#[test]
fn filtered_atlas_edges_preserve_interior_and_separate_quads() {
    let (device, queue) = test_device().unwrap();
    let mut r = Renderer::new(&device, &queue);
    let tex = r.create_texture(8, 4);
    let mut pixels = [255, 0, 255, 255].repeat(32);
    for y in 1..3 {
        for (x, green) in [(1, 0), (2, 200), (5, 100)] {
            let offset = (y * 8 + x) * 4;
            pixels[offset..offset + 4].copy_from_slice(&[0, green, 0, 255]);
        }
    }
    assert!(r.upload_texture(tex, 0, 0, 8, 4, 32, &pixels));
    let dst = r.create_target(16, 8);
    let mut verts = Vec::new();
    for (left, u0, u1) in [(-1.0, 1.0, 3.0), (0.0, 6.0, 5.0)] {
        for v in QUAD_VERTS.chunks_exact(4) {
            let t = v[2];
            verts.extend([left + t, v[1], (u0 + t * (u1 - u0)) / 8.0, 0.25 + v[3] * 0.5]);
        }
    }
    let draw = MeshDraw {
        target: dst,
        texture: tex,
        mask: 0,
        flags: 1 << 30,
        blend: 50,
        opacity: 1.0,
        modulation: [1.0; 4],
        uniform_color: [0.0; 4],
        vertices: &verts,
        indices: &[0, 2, 1, 1, 2, 3, 4, 6, 5, 5, 6, 7],
        scissor: None,
    };
    assert!(r.draw_mesh(&draw));
    let mut out = [0; 16 * 8 * 4];
    assert!(r.read_target(dst, &mut out, 64));
    for row in out.chunks_exact(64) {
        for (x, pixel) in row.chunks_exact(4).enumerate() {
            let green = [0, 0, 25, 75, 125, 175, 200, 200].get(x).copied().unwrap_or(100);
            assert_eq!(pixel, [0, green, 0, 255]);
        }
    }

    // A triangle pair shares bounds even with duplicated vertices.
    assert!(r.clear_target(dst, 0));
    let mut pair = Vec::new();
    for index in [0, 1, 2, 1, 2, 3] {
        pair.extend_from_slice(&verts[index * 4..index * 4 + 4]);
    }
    assert!(r.draw_mesh(&MeshDraw {
        flags: 1 << 29,
        vertices: &pair,
        indices: &[0, 1, 2, 3, 4, 5],
        ..draw
    }));
    let mut affine = [0; 16 * 8 * 4];
    assert!(r.read_target(dst, &mut affine, 64));
    for (row, expected) in affine.chunks_exact(64).zip(out.chunks_exact(64)) {
        assert_eq!(&row[..32], &expected[..32]);
    }

    for uv_mode in [1 << 29, 1 << 30] {
        assert!(r.clear_target(dst, 0));
        assert!(r.draw_mesh(&MeshDraw {
            flags: uv_mode | (1 << 31),
            ..draw
        }));
        let mut nearest = [0; 16 * 8 * 4];
        assert!(r.read_target(dst, &mut nearest, 64));
        for pixel in nearest.chunks_exact(4) {
            assert!(matches!(pixel[1], 0 | 100 | 200));
            assert_eq!(pixel[3], 255);
        }
    }
}
