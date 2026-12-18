//! Platform-neutral window compositor. The owner supplies the device and output view.
// Link the scheduler C ABI into this staticlib so the kernel gets one Rust runtime.
#[cfg(feature = "scheduler")]
extern crate kr_runtime;

pub mod gpu;
pub use gpu::{LayerRef, MeshDraw, Renderer};

use wgpu::*;

#[derive(Clone, Copy)]
pub struct Rect {
    pub x: u32,
    pub y: u32,
    pub width: u32,
    pub height: u32,
}

impl Rect {
    pub fn span(self, size: [u32; 2], pitch: u32) -> Option<usize> {
        let row = self.width.checked_mul(4)?;
        if row == 0
            || pitch < row
            || self.x.checked_add(self.width)? > size[0]
            || self.y.checked_add(self.height)? > size[1]
        {
            return None;
        }
        (pitch as usize)
            .checked_mul(self.height.checked_sub(1)? as usize)?
            .checked_add(row as usize)
    }
}

pub struct Image {
    pub(crate) texture: Texture,
    pub(crate) view: TextureView,
    pub(crate) group: BindGroup,
}

pub struct Layer<'a> {
    pub image: &'a Image,
    /// Top-left origin, in fractions of the output size. Geometry clips at the output edges.
    pub rect: [f32; 4],
    pub blend: Blend,
}

#[repr(u32)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Blend {
    Straight,
    Premultiplied,
    OpaqueRgb,
    KeyedRgb,
}

pub(crate) fn create_texture_layout(device: &Device) -> BindGroupLayout {
    device.create_bind_group_layout(&BindGroupLayoutDescriptor {
        label: Some("TVP texture layout"),
        entries: &[
            BindGroupLayoutEntry {
                binding: 0,
                visibility: ShaderStages::FRAGMENT,
                ty: BindingType::Texture {
                    sample_type: TextureSampleType::Float { filterable: true },
                    view_dimension: TextureViewDimension::D2,
                    multisampled: false,
                },
                count: None,
            },
            BindGroupLayoutEntry {
                binding: 1,
                visibility: ShaderStages::FRAGMENT,
                ty: BindingType::Sampler(SamplerBindingType::Filtering),
                count: None,
            },
        ],
    })
}

pub(crate) fn create_image(
    device: &Device,
    layout: &BindGroupLayout,
    sampler: &Sampler,
    width: u32,
    height: u32,
    usage: TextureUsages,
) -> Result<Image, &'static str> {
    if width == 0
        || height == 0
        || width.max(height) > device.limits().max_texture_dimension_2d
    {
        return Err("invalid texture extent");
    }
    let texture = device.create_texture(&TextureDescriptor {
        label: None,
        size: Extent3d {
            width,
            height,
            depth_or_array_layers: 1,
        },
        mip_level_count: 1,
        sample_count: 1,
        dimension: TextureDimension::D2,
        format: TextureFormat::Rgba8Unorm,
        usage,
        view_formats: &[],
        texture_binding_view_dimension: None,
    });
    let view = texture.create_view(&Default::default());
    let group = device.create_bind_group(&BindGroupDescriptor {
        label: None,
        layout,
        entries: &[
            BindGroupEntry {
                binding: 0,
                resource: BindingResource::TextureView(&view),
            },
            BindGroupEntry {
                binding: 1,
                resource: BindingResource::Sampler(sampler),
            },
        ],
    });
    Ok(Image {
        texture,
        view,
        group,
    })
}

pub struct Compositor {
    pub(crate) device: Device,
    pub(crate) queue: Queue,
    pipeline: RenderPipeline,
    pub(crate) layout: BindGroupLayout,
    pub(crate) sampler: Sampler,
    instances: Buffer,
}
pub const LIMIT: usize = 1024;
impl Compositor {
    pub fn new(device: &Device, queue: &Queue, format: TextureFormat) -> Self {
        let layout = create_texture_layout(device);
        Self::new_with_layout(device, queue, format, layout)
    }
    pub(crate) fn new_with_layout(
        device: &Device,
        queue: &Queue,
        format: TextureFormat,
        layout: BindGroupLayout,
    ) -> Self {
        let shader = device.create_shader_module(include_wgsl!("window.wgsl"));
        let pipeline_layout = device.create_pipeline_layout(&PipelineLayoutDescriptor {
            label: Some("TVP windows"),
            bind_group_layouts: &[Some(&layout)],
            immediate_size: 0,
        });
        let pipeline = device.create_render_pipeline(&RenderPipelineDescriptor {
            label: Some("TVP windows"),
            layout: Some(&pipeline_layout),
            vertex: VertexState {
                module: &shader,
                entry_point: Some("vs"),
                compilation_options: Default::default(),
                buffers: &[Some(VertexBufferLayout {
                    array_stride: 20,
                    step_mode: VertexStepMode::Instance,
                    attributes: &vertex_attr_array![0=>Float32x4,1=>Uint32],
                })],
            },
            primitive: PrimitiveState {
                topology: PrimitiveTopology::TriangleStrip,
                ..Default::default()
            },
            depth_stencil: None,
            multisample: Default::default(),
            fragment: Some(FragmentState {
                module: &shader,
                entry_point: Some("fs"),
                compilation_options: Default::default(),
                targets: &[Some(ColorTargetState {
                    format,
                    blend: Some(BlendState::PREMULTIPLIED_ALPHA_BLENDING),
                    write_mask: ColorWrites::ALL,
                })],
            }),
            multiview_mask: None,
            cache: None,
        });
        let sampler = device.create_sampler(&SamplerDescriptor {
            mag_filter: FilterMode::Linear,
            min_filter: FilterMode::Linear,
            ..Default::default()
        });
        let instances = device.create_buffer(&BufferDescriptor {
            label: None,
            size: (LIMIT * 20) as u64,
            usage: BufferUsages::VERTEX | BufferUsages::COPY_DST,
            mapped_at_creation: false,
        });
        Self {
            device: device.clone(),
            queue: queue.clone(),
            pipeline,
            layout,
            sampler,
            instances,
        }
    }
    pub fn image(&self, width: u32, height: u32) -> Result<Image, &'static str> {
        create_image(
            &self.device,
            &self.layout,
            &self.sampler,
            width,
            height,
            TextureUsages::TEXTURE_BINDING | TextureUsages::COPY_DST,
        )
    }
    /// Bytes begin at the dirty rectangle, not the texture origin.
    pub fn upload(
        &self,
        image: &Image,
        rect: Rect,
        pitch: u32,
        bytes: &[u8],
    ) -> Result<(), &'static str> {
        let len = rect
            .span([image.texture.width(), image.texture.height()], pitch)
            .ok_or("invalid upload")?;
        let data = bytes.get(..len).ok_or("short upload")?;
        self.queue.write_texture(
            TexelCopyTextureInfo {
                origin: Origin3d {
                    x: rect.x,
                    y: rect.y,
                    z: 0,
                },
                ..image.texture.as_image_copy()
            },
            data,
            TexelCopyBufferLayout {
                offset: 0,
                bytes_per_row: Some(pitch),
                rows_per_image: None,
            },
            Extent3d {
                width: rect.width,
                height: rect.height,
                depth_or_array_layers: 1,
            },
        );
        Ok(())
    }
    pub(crate) fn record(
        &self,
        encoder: &mut CommandEncoder,
        target: &TextureView,
        layers: &[Layer<'_>],
    ) -> Result<(), &'static str> {
        if layers.len() > LIMIT {
            return Err("too many layers");
        }
        let mut batch = Vec::with_capacity(layers.len());
        for layer in layers {
            let [x, y, w, h] = layer.rect;
            if !layer.rect.iter().all(|v| v.is_finite()) || w <= 0.0 || h <= 0.0 {
                return Err("invalid layer");
            }
            batch.push([
                x.to_bits(),
                y.to_bits(),
                w.to_bits(),
                h.to_bits(),
                layer.blend as u32,
            ]);
        }
        if !batch.is_empty() {
            self.queue
                .write_buffer(&self.instances, 0, bytemuck::cast_slice(&batch));
        }
        let mut pass = encoder.begin_render_pass(&RenderPassDescriptor {
            label: None,
            color_attachments: &[Some(RenderPassColorAttachment {
                view: target,
                depth_slice: None,
                resolve_target: None,
                ops: Operations {
                    load: LoadOp::Clear(Color::BLACK),
                    store: StoreOp::Store,
                },
            })],
            depth_stencil_attachment: None,
            timestamp_writes: None,
            occlusion_query_set: None,
            multiview_mask: None,
        });
        pass.set_pipeline(&self.pipeline);
        pass.set_vertex_buffer(0, self.instances.slice(..));
        for (index, layer) in layers.iter().enumerate() {
            pass.set_bind_group(0, &layer.image.group, &[]);
            pass.draw(0..4, index as u32..index as u32 + 1);
        }
        Ok(())
    }
    pub fn draw(
        &mut self,
        target: &TextureView,
        layers: &[Layer<'_>],
    ) -> Result<SubmissionIndex, &'static str> {
        let mut encoder = self.device.create_command_encoder(&Default::default());
        self.record(&mut encoder, target, layers)?;
        self.queue
            .submit([encoder.finish()])
            .ok_or("submission failed")
    }
}

#[cfg(target_os = "android")]
mod android;
#[cfg(any(target_os = "android", target_os = "macos"))]
mod surface;
