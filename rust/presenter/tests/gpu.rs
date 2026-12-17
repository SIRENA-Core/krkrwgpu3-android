use kr_presenter::{Blend, Compositor, Layer, Rect};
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
