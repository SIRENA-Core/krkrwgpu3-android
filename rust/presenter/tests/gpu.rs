use kr_presenter::{Blend, Compositor, Layer, LayerRef, MeshDraw, Rect, Renderer};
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
    assert!(r.upload_target(mask, 2, 2, 8, &mask_pixels));
    assert!(!r.upload_target(mask, 3, 2, 12, &[0u8; 64]));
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
    };
    assert!(!r.draw_mesh(&MeshDraw { texture: dst, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { target: 9999, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { texture: 9999, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { mask: 9999, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { mask: dst, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { blend: 6, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { blend: 99, ..good }));
    assert!(!r.draw_mesh(&MeshDraw { flags: 4, ..good }));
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
    let reversed: [u8; 16] = [
        9, 10, 11, 12, 13, 14, 15, 16, 1, 2, 3, 4, 5, 6, 7, 8,
    ];
    assert_eq!(out, reversed);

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
        }));
        r.destroy_resource(texture);
        assert!(!r.read_target(target, &mut [], 4));
        let mut out = [0; 4];
        assert!(r.read_target(target, &mut out, 4));
        assert_eq!(out, pixel);
        assert!(!r.upload_texture(texture, 0, 0, 1, 1, 4, &pixel));
    }
}
