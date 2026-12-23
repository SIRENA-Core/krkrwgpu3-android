//! GPU textures, render targets, mesh/mask rendering for plugin composition.
use crate::{create_image, create_texture_layout, Blend, Compositor, Image, Layer, Rect};
use std::collections::HashMap;
use std::num::NonZeroU64;
use wgpu::*;

const MAX_DRAWS: usize = 16384;
const MAX_COMMANDS: usize = 32768;
const MAX_VERTICES: u32 = 1 << 16;
const MAX_INDICES: u32 = 1 << 18;
const MAX_FRAME_VERTICES: usize = 1 << 24;
const MAX_FRAME_INDICES: usize = 1 << 24;
const MAX_RESOURCES: usize = 512;
const MAX_DIM: u32 = 8192;
const UNIFORM_SIZE: u64 = 64;
const UNIFORM_STRIDE: u64 = 256;
const READBACK_ALIGN: u32 = 256;

#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
enum MeshBlend {
    Alpha,
    MulOld,
    Uniform,
    PmaNormal,
    PmaAdd,
    PmaMul,
    Layer,
    MotionAlpha,
    MotionAlphaAdd,
    MotionPsAdd,
    MotionPsSub,
    MotionPsMul,
    MotionPsScreen,
}

impl MeshBlend {
    fn from_code(code: u32) -> Option<Self> {
        match code {
            100..=110 => Some(Self::Layer),
            0 | 3 => Some(Self::Alpha),
            1 | 4 => Some(Self::MulOld),
            21 => Some(Self::Uniform),
            30 => Some(Self::PmaNormal),
            31 => Some(Self::PmaAdd),
            32 => Some(Self::PmaMul),
            // Motion (E-mote) reference modes; codes 0..5 are mapped to 40..45 by
            // the C++ wgpu backend so legacy codes keep their old meaning.
            40 => Some(Self::MotionAlpha),
            41 => Some(Self::MotionAlphaAdd),
            42 => Some(Self::MotionPsAdd),
            43 => Some(Self::MotionPsSub),
            44 => Some(Self::MotionPsMul),
            45 => Some(Self::MotionPsScreen),
            _ => None,
        }
    }
    fn premultiplies(self) -> bool {
        matches!(self, Self::PmaNormal | Self::PmaAdd | Self::PmaMul)
    }
    fn blend_state(self) -> BlendState {
        let add = |src, dst| BlendComponent {
            src_factor: src,
            dst_factor: dst,
            operation: BlendOperation::Add,
        };
        let (color, alpha) = match self {
            Self::Layer | Self::MotionPsAdd | Self::MotionPsSub => {
                return BlendState::REPLACE
            }
            Self::Alpha => (
                add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
                BlendComponent {
                    src_factor: BlendFactor::One,
                    dst_factor: BlendFactor::One,
                    operation: BlendOperation::Max,
                },
            ),
            Self::MulOld => (
                add(BlendFactor::Dst, BlendFactor::One),
                add(BlendFactor::Zero, BlendFactor::One),
            ),
            Self::Uniform => (
                add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
                add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
            ),
            Self::PmaNormal => (
                add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
                add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
            ),
            Self::PmaAdd => (
                add(BlendFactor::One, BlendFactor::One),
                add(BlendFactor::Zero, BlendFactor::One),
            ),
            Self::PmaMul => (
                add(BlendFactor::Dst, BlendFactor::OneMinusSrcAlpha),
                add(BlendFactor::Zero, BlendFactor::One),
            ),
            // AlphaBlend_color_a: RGB (SRC_ALPHA, ONE_MINUS_SRC_ALPHA),
            // alpha (ONE, ONE_MINUS_SRC_ALPHA).
            Self::MotionAlpha => (
                add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
                add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
            ),
            // AlphaBlend_color: RGB (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), alpha (ZERO, ONE).
            Self::MotionAlphaAdd => (
                add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
                add(BlendFactor::Zero, BlendFactor::One),
            ),
            // PsMulBlend_color: RGB (ZERO, SRC_COLOR), alpha (ZERO, ONE).
            Self::MotionPsMul => (
                add(BlendFactor::Zero, BlendFactor::Src),
                add(BlendFactor::Zero, BlendFactor::One),
            ),
            // PsScreenBlend_color: RGB (ONE_MINUS_DST_COLOR, ONE), alpha (ZERO, ONE).
            Self::MotionPsScreen => (
                add(BlendFactor::OneMinusDst, BlendFactor::One),
                add(BlendFactor::Zero, BlendFactor::One),
            ),
        };
        BlendState { color, alpha }
    }
}

/// Pipeline key for GL-equivalent stencil states. The stencil reference value is
/// dynamic (`pass.set_stencil_reference`); compare/replace/write-mask are baked.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
struct StencilKey {
    less_equal: bool,
    replace: bool,
    write_mask: u8,
}

struct Resource {
    image: Image,
    target: bool,
    width: u32,
    height: u32,
    /// Lazily created depth24plus-stencil8 attachment for targets.
    stencil: Option<TextureView>,
}

#[derive(Clone, Copy)]
enum FrameCmd {
    Clear { target: u64, color: [f64; 4] },
    ClearStencil { target: u64 },
    Draw(usize),
}

struct DrawCmd {
    target: u64,
    target_w: f32,
    target_h: f32,
    texture: u64,
    mask: u64,
    blend: MeshBlend,
    layer_code: u32,
    mask_inverted: bool,
    uniform_enabled: bool,
    opacity: f32,
    modulation: [f32; 4],
    uniform_color: [f32; 4],
    stencil_mode: u8,
    stencil_ref: u32,
    stencil_write_mask: u8,
    alpha_threshold: f32,
    vertex_offset: u32,
    index_offset: u32,
    index_count: u32,
}

#[derive(Default)]
struct FrameState {
    cmds: Vec<FrameCmd>,
    draws: Vec<DrawCmd>,
    vertices: Vec<f32>,
    indices: Vec<u16>,
}

/// One layer of the presented frame. `resource` refers to a texture or target.
#[derive(Clone, Copy)]
pub struct LayerRef {
    pub resource: u64,
    pub rect: [f32; 4],
    pub blend: Blend,
}

/// One indexed triangle mesh draw in the current frame.
pub struct MeshDraw<'a> {
    pub target: u64,
    pub texture: u64,
    pub mask: u64,
    /// bit0: mask_inverted, bit1: uniform_color_enable.
    /// Motion extension bits (0 = disabled): bits 2..3 stencil mode, bits 4..11
    /// stencil reference, bits 12..19 stencil write mask, bits 20..27 alpha test
    /// threshold, bit 28 stencil-clear command. See rust/presenter/krwg.h.
    pub flags: u32,
    pub blend: u32,
    pub opacity: f32,
    pub modulation: [f32; 4],
    pub uniform_color: [f32; 4],
    pub vertices: &'a [f32],
    pub indices: &'a [u16],
}

pub struct Renderer {
    device: Device,
    queue: Queue,
    texture_layout: BindGroupLayout,
    sampler: Sampler,
    mesh_layout: BindGroupLayout,
    mesh_shader: ShaderModule,
    mesh_pipeline_layout: PipelineLayout,
    mesh_pipelines: HashMap<(MeshBlend, Option<StencilKey>), RenderPipeline>,
    dummy_mask: Image,
    layer_snapshot: Option<Image>,
    compositors: Vec<(TextureFormat, Compositor)>,
    resources: HashMap<u64, Resource>,
    retired: Vec<u64>,
    next_id: u64,
    frame: FrameState,
    vertex_buf: Option<Buffer>,
    index_buf: Option<Buffer>,
    uniform_buf: Option<Buffer>,
    readback_buf: Option<(Buffer, u64)>,
    bind_cache: HashMap<(u64, u64), BindGroup>,
}

impl DrawCmd {
    fn needs_snapshot(&self) -> bool {
        // Layer modes that read the previous destination plus motion PsAdd/PsSub.
        matches!(self.layer_code, 101..=106 | 108 | 110 | 200 | 201)
    }

    fn stencil_key(&self) -> Option<StencilKey> {
        match self.stencil_mode {
            1 => Some(StencilKey {
                less_equal: true,
                replace: false,
                write_mask: 0,
            }),
            2 => Some(StencilKey {
                less_equal: true,
                replace: true,
                write_mask: self.stencil_write_mask,
            }),
            3 => Some(StencilKey {
                less_equal: false,
                replace: true,
                write_mask: self.stencil_write_mask,
            }),
            _ => None,
        }
    }
}

impl Renderer {
    pub fn new(device: &Device, queue: &Queue) -> Self {
        let texture_layout = create_texture_layout(device);
        let sampler = device.create_sampler(&SamplerDescriptor {
            mag_filter: FilterMode::Linear,
            min_filter: FilterMode::Linear,
            ..Default::default()
        });
        let mesh_layout = device.create_bind_group_layout(&BindGroupLayoutDescriptor {
            label: Some("TVP mesh"),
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
                BindGroupLayoutEntry {
                    binding: 2,
                    visibility: ShaderStages::FRAGMENT,
                    ty: BindingType::Texture {
                        sample_type: TextureSampleType::Float { filterable: true },
                        view_dimension: TextureViewDimension::D2,
                        multisampled: false,
                    },
                    count: None,
                },
                BindGroupLayoutEntry {
                    binding: 3,
                    visibility: ShaderStages::FRAGMENT,
                    ty: BindingType::Buffer {
                        ty: BufferBindingType::Uniform,
                        has_dynamic_offset: true,
                        min_binding_size: NonZeroU64::new(UNIFORM_SIZE),
                    },
                    count: None,
                },
            ],
        });
        let mesh_shader = device.create_shader_module(include_wgsl!("mesh.wgsl"));
        let mesh_pipeline_layout = device.create_pipeline_layout(&PipelineLayoutDescriptor {
            label: Some("TVP mesh"),
            bind_group_layouts: &[Some(&mesh_layout)],
            immediate_size: 0,
        });
        let mut mesh_pipelines = HashMap::new();
        for blend in [
            MeshBlend::Layer,
            MeshBlend::Alpha,
            MeshBlend::MulOld,
            MeshBlend::Uniform,
            MeshBlend::PmaNormal,
            MeshBlend::PmaAdd,
            MeshBlend::PmaMul,
        ] {
            let pipeline = Self::create_mesh_pipeline(
                device,
                &mesh_shader,
                &mesh_pipeline_layout,
                blend,
                None,
            );
            mesh_pipelines.insert((blend, None), pipeline);
        }
        let dummy_mask = create_image(
            device,
            &texture_layout,
            &sampler,
            1,
            1,
            TextureUsages::TEXTURE_BINDING | TextureUsages::COPY_DST,
        )
        .expect("dummy mask texture");
        queue.write_texture(
            dummy_mask.texture.as_image_copy(),
            &[255, 255, 255, 255],
            TexelCopyBufferLayout {
                offset: 0,
                bytes_per_row: Some(4),
                rows_per_image: None,
            },
            Extent3d {
                width: 1,
                height: 1,
                depth_or_array_layers: 1,
            },
        );
        Self {
            device: device.clone(),
            queue: queue.clone(),
            texture_layout,
            sampler,
            mesh_layout,
            mesh_shader,
            mesh_pipeline_layout,
            mesh_pipelines,
            dummy_mask,
            layer_snapshot: None,
            compositors: Vec::new(),
            resources: HashMap::new(),
            retired: Vec::new(),
            next_id: 1,
            frame: FrameState::default(),
            vertex_buf: None,
            index_buf: None,
            uniform_buf: None,
            readback_buf: None,
            bind_cache: HashMap::new(),
        }
    }

    fn create_mesh_pipeline(
        device: &Device,
        shader: &ShaderModule,
        pipeline_layout: &PipelineLayout,
        blend: MeshBlend,
        stencil: Option<StencilKey>,
    ) -> RenderPipeline {
        // Every mesh pipeline shares the Depth24PlusStencil8 attachment so draws
        // with and without stencil state can stay in one render pass. Non-stencil
        // draws compare Always and keep the stencil untouched.
        let (face, write_mask) = match stencil {
            Some(key) => (
                StencilFaceState {
                    compare: if key.less_equal {
                        CompareFunction::LessEqual
                    } else {
                        CompareFunction::Always
                    },
                    fail_op: StencilOperation::Keep,
                    depth_fail_op: StencilOperation::Keep,
                    pass_op: if key.replace {
                        StencilOperation::Replace
                    } else {
                        StencilOperation::Keep
                    },
                },
                u32::from(key.write_mask),
            ),
            None => (
                StencilFaceState {
                    compare: CompareFunction::Always,
                    fail_op: StencilOperation::Keep,
                    depth_fail_op: StencilOperation::Keep,
                    pass_op: StencilOperation::Keep,
                },
                0,
            ),
        };
        // Depth24PlusStencil8 has a depth aspect, so wgpu requires
        // depth_write_enabled to be Some; the depth test is always disabled
        // for the mesh pipeline (motionplayer only uses stencil).
        let depth_stencil = Some(DepthStencilState {
            format: TextureFormat::Depth24PlusStencil8,
            depth_write_enabled: Some(false),
            depth_compare: Some(CompareFunction::Always),
            stencil: StencilState {
                front: face,
                back: face,
                read_mask: 0xFF,
                write_mask,
            },
            bias: Default::default(),
        });
        device.create_render_pipeline(&RenderPipelineDescriptor {
            label: Some("TVP mesh"),
            layout: Some(pipeline_layout),
            vertex: VertexState {
                module: shader,
                entry_point: Some("vs"),
                compilation_options: Default::default(),
                buffers: &[Some(VertexBufferLayout {
                    array_stride: 16,
                    step_mode: VertexStepMode::Vertex,
                    attributes: &vertex_attr_array![0=>Float32x2,1=>Float32x2],
                })],
            },
            primitive: PrimitiveState {
                topology: PrimitiveTopology::TriangleList,
                cull_mode: None,
                ..Default::default()
            },
            depth_stencil,
            multisample: Default::default(),
            fragment: Some(FragmentState {
                module: shader,
                entry_point: Some("fs"),
                compilation_options: Default::default(),
                targets: &[Some(ColorTargetState {
                    format: TextureFormat::Rgba8Unorm,
                    blend: Some(blend.blend_state()),
                    write_mask: ColorWrites::ALL,
                })],
            }),
            multiview_mask: None,
            cache: None,
        })
    }

    fn mesh_pipeline(&mut self, blend: MeshBlend, stencil: Option<StencilKey>) -> RenderPipeline {
        let key = (blend, stencil);
        if let Some(pipeline) = self.mesh_pipelines.get(&key) {
            return pipeline.clone();
        }
        let pipeline = Self::create_mesh_pipeline(
            &self.device,
            &self.mesh_shader,
            &self.mesh_pipeline_layout,
            blend,
            stencil,
        );
        self.mesh_pipelines.insert(key, pipeline.clone());
        pipeline
    }

    fn ensure_stencil(&mut self, id: u64) -> Option<TextureView> {
        let Some(res) = self.resources.get_mut(&id) else {
            return None;
        };
        if !res.target {
            return None;
        }
        if let Some(view) = &res.stencil {
            return Some(view.clone());
        }
        let width = res.width;
        let height = res.height;
        let texture = self.device.create_texture(&TextureDescriptor {
            label: Some("TVP target stencil"),
            size: Extent3d {
                width,
                height,
                depth_or_array_layers: 1,
            },
            mip_level_count: 1,
            sample_count: 1,
            dimension: TextureDimension::D2,
            format: TextureFormat::Depth24PlusStencil8,
            usage: TextureUsages::RENDER_ATTACHMENT,
            view_formats: &[],
            texture_binding_view_dimension: None,
        });
        let view = texture.create_view(&Default::default());
        res.stencil = Some(view.clone());
        Some(view)
    }

    fn alloc_id(&mut self) -> Option<u64> {
        if self.resources.len() >= MAX_RESOURCES {
            return None;
        }
        let id = self.next_id;
        self.next_id = self.next_id.wrapping_add(1).max(1);
        Some(id)
    }

    pub fn create_texture(&mut self, width: u32, height: u32) -> u64 {
        if width == 0 || height == 0 || width > MAX_DIM || height > MAX_DIM {
            return 0;
        }
        let Ok(image) = create_image(
            &self.device,
            &self.texture_layout,
            &self.sampler,
            width,
            height,
            TextureUsages::TEXTURE_BINDING | TextureUsages::COPY_DST,
        ) else {
            return 0;
        };
        let Some(id) = self.alloc_id() else {
            return 0;
        };
        self.resources.insert(
            id,
            Resource {
                image,
                target: false,
                width,
                height,
                stencil: None,
            },
        );
        id
    }

    pub fn create_target(&mut self, width: u32, height: u32) -> u64 {
        if width == 0 || height == 0 || width > MAX_DIM || height > MAX_DIM {
            return 0;
        }
        let usage = TextureUsages::RENDER_ATTACHMENT
            | TextureUsages::TEXTURE_BINDING
            | TextureUsages::COPY_DST
            | TextureUsages::COPY_SRC;
        let Ok(image) = create_image(
            &self.device,
            &self.texture_layout,
            &self.sampler,
            width,
            height,
            usage,
        ) else {
            return 0;
        };
        let Some(id) = self.alloc_id() else {
            return 0;
        };
        self.resources.insert(
            id,
            Resource {
                image,
                target: true,
                width,
                height,
                stencil: None,
            },
        );
        id
    }

    fn resource_in_frame(&self, id: u64) -> bool {
        self.frame.cmds.iter().any(|cmd| match cmd {
            FrameCmd::Clear { target, .. } | FrameCmd::ClearStencil { target } => *target == id,
            FrameCmd::Draw(_) => false,
        }) || self.frame.draws.iter().any(|draw| {
                draw.target == id || draw.texture == id || draw.mask == id
            })
    }

    fn forget_resource(&mut self, id: u64) {
        if self.resources.remove(&id).is_some() {
            self.bind_cache
                .retain(|(texture, mask), _| *texture != id && *mask != id);
        }
    }

    pub fn destroy_resource(&mut self, id: u64) {
        if !self.resources.contains_key(&id) {
            return;
        }
        if self.resource_in_frame(id) {
            if !self.retired.contains(&id) {
                self.retired.push(id);
            }
        } else {
            self.forget_resource(id);
        }
    }

    fn release_retired(&mut self) {
        for id in std::mem::take(&mut self.retired) {
            self.forget_resource(id);
        }
    }

    pub fn discard_frame(&mut self) {
        self.frame = FrameState::default();
        self.release_retired();
    }

    pub fn upload_texture(
        &mut self,
        id: u64,
        x: u32,
        y: u32,
        width: u32,
        height: u32,
        pitch: u32,
        data: &[u8],
    ) -> bool {
        let Some(res) = self.resources.get(&id) else {
            return false;
        };
        if res.target {
            return false;
        }
        let rect = Rect {
            x,
            y,
            width,
            height,
        };
        let Some(span) = rect.span([res.width, res.height], pitch) else {
            return false;
        };
        let Some(bytes) = data.get(..span) else {
            return false;
        };
        self.queue.write_texture(
            TexelCopyTextureInfo {
                origin: Origin3d { x, y, z: 0 },
                ..res.image.texture.as_image_copy()
            },
            bytes,
            TexelCopyBufferLayout {
                offset: 0,
                bytes_per_row: Some(pitch),
                rows_per_image: None,
            },
            Extent3d {
                width,
                height,
                depth_or_array_layers: 1,
            },
        );
        true
    }

    pub fn upload_target(
        &mut self,
        id: u64,
        width: u32,
        height: u32,
        pitch: u32,
        data: &[u8],
    ) -> bool {
        let Some(res) = self.resources.get(&id) else {
            return false;
        };
        if !res.target || width == 0 || height == 0 || width > res.width || height > res.height {
            return false;
        }
        let rect = Rect {
            x: 0,
            y: 0,
            width,
            height,
        };
        let Some(span) = rect.span([res.width, res.height], pitch) else {
            return false;
        };
        let Some(bytes) = data.get(..span) else {
            return false;
        };
        // Target textures are stored bottom-up (the renderer maps logical row 0
        // to the physical bottom row and read_target flips the rows back), so a
        // top-down target upload must be flipped into physical row order.
        let row_bytes = width as usize * 4;
        let rows = height as usize;
        let mut flipped = vec![0u8; row_bytes * rows];
        for row in 0..rows {
            let src_start = row * pitch as usize;
            let dst_row = rows - 1 - row;
            flipped[dst_row * row_bytes..(dst_row + 1) * row_bytes]
                .copy_from_slice(&bytes[src_start..src_start + row_bytes]);
        }
        self.queue.write_texture(
            TexelCopyTextureInfo {
                origin: Origin3d {
                    x: 0,
                    y: res.height - height,
                    z: 0,
                },
                ..res.image.texture.as_image_copy()
            },
            &flipped,
            TexelCopyBufferLayout {
                offset: 0,
                bytes_per_row: Some(width * 4),
                rows_per_image: None,
            },
            Extent3d {
                width,
                height,
                depth_or_array_layers: 1,
            },
        );
        true
    }

    pub fn clear_target(&mut self, id: u64, rgba: u32) -> bool {
        let Some(res) = self.resources.get(&id) else {
            return false;
        };
        if !res.target || self.frame.cmds.len() >= MAX_COMMANDS {
            return false;
        }
        let color = [
            f64::from(rgba & 0xff) / 255.0,
            f64::from((rgba >> 8) & 0xff) / 255.0,
            f64::from((rgba >> 16) & 0xff) / 255.0,
            f64::from((rgba >> 24) & 0xff) / 255.0,
        ];
        self.frame.cmds.push(FrameCmd::Clear { target: id, color });
        true
    }

    pub fn draw_mesh(&mut self, draw: &MeshDraw<'_>) -> bool {
        if self.frame.draws.len() >= MAX_DRAWS
            || self.frame.cmds.len() >= MAX_COMMANDS
            || draw.flags & 0xE000_0000 != 0
            || !draw.opacity.is_finite()
            || !draw.modulation.iter().all(|v| v.is_finite())
            || !draw.uniform_color.iter().all(|v| v.is_finite())
        {
            return false;
        }
        let stencil_clear = draw.flags & (1 << 28) != 0;
        if stencil_clear {
            let Some(target) = self.resources.get(&draw.target) else {
                return false;
            };
            if !target.target || self.frame.cmds.len() >= MAX_COMMANDS {
                return false;
            }
            self.frame.cmds.push(FrameCmd::ClearStencil {
                target: draw.target,
            });
            return true;
        }
        let stencil_mode = ((draw.flags >> 2) & 3) as u8;
        let stencil_ref = (draw.flags >> 4) & 0xFF;
        let stencil_write_mask = ((draw.flags >> 12) & 0xFF) as u8;
        let alpha_test = (draw.flags >> 20) & 0xFF;
        let Some(blend) = MeshBlend::from_code(draw.blend) else {
            return false;
        };
        if blend == MeshBlend::Layer && (draw.flags & 3 != 0 || draw.mask != 0) {
            return false;
        }
        if matches!(blend, MeshBlend::MotionPsAdd | MeshBlend::MotionPsSub) && draw.mask != 0 {
            // PsAdd/PsSub sample the destination snapshot through the mask binding;
            // combining them with an alpha mask is not supported and must fail loudly.
            return false;
        }
        let Some(target) = self.resources.get(&draw.target) else {
            return false;
        };
        if !target.target || draw.texture == draw.target {
            return false;
        }
        let Some(texture) = self.resources.get(&draw.texture) else {
            return false;
        };
        let _ = texture;
        if draw.mask != 0 {
            if draw.mask == draw.target || !self.resources.contains_key(&draw.mask) {
                return false;
            }
        }
        if draw.vertices.is_empty() || draw.vertices.len() % 4 != 0 {
            return false;
        }
        let vertex_count = draw.vertices.len() / 4;
        if vertex_count > MAX_VERTICES as usize
            || self.frame.vertices.len() + draw.vertices.len() > MAX_FRAME_VERTICES
            || draw.indices.is_empty()
            || draw.indices.len() % 3 != 0
            || draw.indices.len() > MAX_INDICES as usize
            || self.frame.indices.len() + draw.indices.len() > MAX_FRAME_INDICES
        {
            return false;
        }
        if draw
            .indices
            .iter()
            .any(|&index| usize::from(index) >= vertex_count)
        {
            return false;
        }
        let target_w = target.width as f32;
        let target_h = target.height as f32;
        let vertex_offset = (self.frame.vertices.len() / 4) as u32;
        let index_offset = self.frame.indices.len() as u32;
        self.frame.vertices.extend_from_slice(draw.vertices);
        self.frame.indices.extend_from_slice(draw.indices);
        let slot = self.frame.draws.len();
        self.frame.draws.push(DrawCmd {
            target: draw.target,
            target_w,
            target_h,
            texture: draw.texture,
            mask: draw.mask,
            blend,
            layer_code: match blend {
                MeshBlend::Layer => draw.blend,
                MeshBlend::MotionPsAdd => 200,
                MeshBlend::MotionPsSub => 201,
                MeshBlend::MotionPsMul => 202,
                MeshBlend::MotionPsScreen => 203,
                _ => 0,
            },
            mask_inverted: draw.flags & 1 != 0,
            uniform_enabled: draw.flags & 2 != 0,
            opacity: draw.opacity,
            modulation: draw.modulation,
            uniform_color: draw.uniform_color,
            stencil_mode,
            stencil_ref,
            stencil_write_mask,
            alpha_threshold: alpha_test as f32 / 255.0,
            vertex_offset,
            index_offset,
            index_count: draw.indices.len() as u32,
        });
        self.frame.cmds.push(FrameCmd::Draw(slot));
        true
    }

    fn vertex_buffer(&mut self, needed: u64) -> Buffer {
        if let Some(buffer) = &self.vertex_buf {
            if buffer.size() >= needed {
                return buffer.clone();
            }
        }
        let size = needed.max(1024).next_multiple_of(256);
        let buffer = self.device.create_buffer(&BufferDescriptor {
            label: Some("TVP mesh vertices"),
            size,
            usage: BufferUsages::VERTEX | BufferUsages::COPY_DST,
            mapped_at_creation: false,
        });
        self.vertex_buf = Some(buffer.clone());
        buffer
    }

    fn index_buffer(&mut self, needed: u64) -> Buffer {
        if let Some(buffer) = &self.index_buf {
            if buffer.size() >= needed {
                return buffer.clone();
            }
        }
        let size = needed.max(1024).next_multiple_of(256);
        let buffer = self.device.create_buffer(&BufferDescriptor {
            label: Some("TVP mesh indices"),
            size,
            usage: BufferUsages::INDEX | BufferUsages::COPY_DST,
            mapped_at_creation: false,
        });
        self.index_buf = Some(buffer.clone());
        buffer
    }

    fn uniform_buffer(&mut self, needed: u64) -> Buffer {
        if let Some(buffer) = &self.uniform_buf {
            if buffer.size() >= needed {
                return buffer.clone();
            }
        }
        let size = needed.max(1024).next_multiple_of(256);
        let buffer = self.device.create_buffer(&BufferDescriptor {
            label: Some("TVP mesh uniforms"),
            size,
            usage: BufferUsages::UNIFORM | BufferUsages::COPY_DST,
            mapped_at_creation: false,
        });
        self.uniform_buf = Some(buffer.clone());
        self.bind_cache.clear();
        buffer
    }

    fn encode_uniform(draw: &DrawCmd, out: &mut [u8]) {
        let mut flags = 0u32;
        if draw.mask != 0 {
            flags |= 1;
        }
        if draw.uniform_enabled {
            flags |= 2;
        }
        if draw.blend.premultiplies() {
            flags |= 4;
        }
        out[0..4].copy_from_slice(&draw.target_w.to_le_bytes());
        out[4..8].copy_from_slice(&draw.target_h.to_le_bytes());
        out[8..12].copy_from_slice(&draw.opacity.to_le_bytes());
        out[12..16].copy_from_slice(&(u32::from(draw.mask_inverted)).to_le_bytes());
        for i in 0..4 {
            out[16 + i * 4..20 + i * 4].copy_from_slice(&draw.modulation[i].to_le_bytes());
            out[32 + i * 4..36 + i * 4].copy_from_slice(&draw.uniform_color[i].to_le_bytes());
        }
        out[48..52].copy_from_slice(&flags.to_le_bytes());
        out[52..56].copy_from_slice(&draw.layer_code.to_le_bytes());
        // pad1 slot now carries the normalized alpha-test threshold (0 = off).
        out[56..60].copy_from_slice(&draw.alpha_threshold.to_le_bytes());
        out[60..64].fill(0);
    }

    fn record_frame(
        &mut self,
        encoder: &mut CommandEncoder,
        frame: FrameState,
    ) -> Result<(), &'static str> {
        if frame.cmds.is_empty() {
            return Ok(());
        }
        let mut vertex_buf = None;
        let mut index_buf = None;
        let mut bind_groups = Vec::new();
        if !frame.draws.is_empty() {
            let vb = self.vertex_buffer((frame.vertices.len() * 4) as u64);
            let ib = self.index_buffer((frame.indices.len().div_ceil(2) * 4) as u64);
            let ub = self.uniform_buffer((frame.draws.len() as u64) * UNIFORM_STRIDE);
            self.queue
                .write_buffer(&vb, 0, bytemuck::cast_slice(&frame.vertices));
            let mut indices = frame.indices.clone();
            if indices.len() % 2 != 0 {
                indices.push(0);
            }
            self.queue
                .write_buffer(&ib, 0, bytemuck::cast_slice(&indices));
            let mut uniforms = vec![0u8; frame.draws.len() * UNIFORM_STRIDE as usize];
            for (slot, draw) in frame.draws.iter().enumerate() {
                let offset = slot * UNIFORM_STRIDE as usize;
                Self::encode_uniform(draw, &mut uniforms[offset..offset + UNIFORM_SIZE as usize]);
            }
            self.queue.write_buffer(&ub, 0, &uniforms);
            // A layer pass samples the previous destination via the unused mask slot.
            // Reuse one snapshot across passes. COPY, FILL and COPYOPAQUE need no destination.
            let (w, h) = frame
                .draws
                .iter()
                .filter(|d| d.needs_snapshot())
                .fold((0, 0), |(w, h): (u32, u32), d| {
                    (w.max(d.target_w as u32), h.max(d.target_h as u32))
                });
            if w > 0
                && self
                    .layer_snapshot
                    .as_ref()
                    .is_none_or(|s| s.texture.width() < w || s.texture.height() < h)
            {
                self.layer_snapshot = Some(create_image(
                    &self.device,
                    &self.texture_layout,
                    &self.sampler,
                    w,
                    h,
                    TextureUsages::TEXTURE_BINDING | TextureUsages::COPY_DST,
                )?);
            }
            bind_groups.reserve(frame.draws.len());
            for draw in &frame.draws {
                let key = (draw.texture, draw.mask);
                if draw.needs_snapshot() || !self.bind_cache.contains_key(&key) {
                    let texture_view = self
                        .resources
                        .get(&draw.texture)
                        .ok_or("missing texture")?
                        .image
                        .view
                        .clone();
                    let mask_view = if draw.needs_snapshot() {
                        self.layer_snapshot.as_ref().unwrap().view.clone()
                    } else if draw.mask != 0 {
                        self.resources
                            .get(&draw.mask)
                            .ok_or("missing mask")?
                            .image
                            .view
                            .clone()
                    } else {
                        self.dummy_mask.view.clone()
                    };
                    let group = self.device.create_bind_group(&BindGroupDescriptor {
                        label: Some("TVP mesh draw"),
                        layout: &self.mesh_layout,
                        entries: &[
                            BindGroupEntry {
                                binding: 0,
                                resource: BindingResource::TextureView(&texture_view),
                            },
                            BindGroupEntry {
                                binding: 1,
                                resource: BindingResource::Sampler(&self.sampler),
                            },
                            BindGroupEntry {
                                binding: 2,
                                resource: BindingResource::TextureView(&mask_view),
                            },
                            BindGroupEntry {
                                binding: 3,
                                resource: BindingResource::Buffer(BufferBinding {
                                    buffer: &ub,
                                    offset: 0,
                                    size: NonZeroU64::new(UNIFORM_SIZE),
                                }),
                            },
                        ],
                    });
                    if draw.needs_snapshot() {
                        bind_groups.push(group);
                        continue;
                    }
                    self.bind_cache.insert(key, group);
                }
                bind_groups.push(self.bind_cache[&key].clone());
            }
            vertex_buf = Some(vb);
            index_buf = Some(ib);
        }
        let mut draw_pipelines = Vec::with_capacity(frame.draws.len());
        for draw in &frame.draws {
            draw_pipelines.push(self.mesh_pipeline(draw.blend, draw.stencil_key()));
        }
        let mut i = 0usize;
        while i < frame.cmds.len() {
            match frame.cmds[i] {
                FrameCmd::Clear { target, color } => {
                    let view = self
                        .resources
                        .get(&target)
                        .ok_or("missing target")?
                        .image
                        .view
                        .clone();
                    let _pass = encoder.begin_render_pass(&RenderPassDescriptor {
                        label: Some("TVP target clear"),
                        color_attachments: &[Some(RenderPassColorAttachment {
                            view: &view,
                            depth_slice: None,
                            resolve_target: None,
                            ops: Operations {
                                load: LoadOp::Clear(Color {
                                    r: color[0],
                                    g: color[1],
                                    b: color[2],
                                    a: color[3],
                                }),
                                store: StoreOp::Store,
                            },
                        })],
                        depth_stencil_attachment: None,
                        timestamp_writes: None,
                        occlusion_query_set: None,
                        multiview_mask: None,
                    });
                    i += 1;
                }
                FrameCmd::ClearStencil { target } => {
                    let color_view = self
                        .resources
                        .get(&target)
                        .ok_or("missing target")?
                        .image
                        .view
                        .clone();
                    let stencil_view = self.ensure_stencil(target).ok_or("missing stencil target")?;
                    let _pass = encoder.begin_render_pass(&RenderPassDescriptor {
                        label: Some("TVP target stencil clear"),
                        color_attachments: &[Some(RenderPassColorAttachment {
                            view: &color_view,
                            depth_slice: None,
                            resolve_target: None,
                            ops: Operations {
                                load: LoadOp::Load,
                                store: StoreOp::Store,
                            },
                        })],
                        depth_stencil_attachment: Some(RenderPassDepthStencilAttachment {
                            view: &stencil_view,
                            depth_ops: Some(Operations {
                                load: LoadOp::Clear(1.0),
                                store: StoreOp::Store,
                            }),
                            stencil_ops: Some(Operations {
                                load: LoadOp::Clear(0),
                                store: StoreOp::Store,
                            }),
                        }),
                        timestamp_writes: None,
                        occlusion_query_set: None,
                        multiview_mask: None,
                    });
                    i += 1;
                }
                FrameCmd::Draw(slot) => {
                    let target = frame.draws[slot].target;
                    if frame.draws[slot].needs_snapshot() {
                        let src = &self
                            .resources
                            .get(&target)
                            .ok_or("missing target")?
                            .image
                            .texture;
                        let dst = &self.layer_snapshot.as_ref().unwrap().texture;
                        encoder.copy_texture_to_texture(
                            src.as_image_copy(),
                            dst.as_image_copy(),
                            src.size(),
                        );
                    }
                    let mut end = i + 1;
                    while end < frame.cmds.len() {
                        match frame.cmds[end] {
                            FrameCmd::Draw(next)
                                if frame.draws[next].target == target
                                    && !frame.draws[next].needs_snapshot() =>
                            {
                                end += 1
                            }
                            _ => break,
                        }
                    }
                    let view = self
                        .resources
                        .get(&target)
                        .ok_or("missing target")?
                        .image
                        .view
                        .clone();
                    let stencil_view = self.ensure_stencil(target).ok_or("missing stencil target")?;
                    let mut pass = encoder.begin_render_pass(&RenderPassDescriptor {
                        label: Some("TVP mesh pass"),
                        color_attachments: &[Some(RenderPassColorAttachment {
                            view: &view,
                            depth_slice: None,
                            resolve_target: None,
                            ops: Operations {
                                load: LoadOp::Load,
                                store: StoreOp::Store,
                            },
                        })],
                        depth_stencil_attachment: Some(RenderPassDepthStencilAttachment {
                            view: &stencil_view,
                            depth_ops: Some(Operations {
                                load: LoadOp::Load,
                                store: StoreOp::Store,
                            }),
                            stencil_ops: Some(Operations {
                                load: LoadOp::Load,
                                store: StoreOp::Store,
                            }),
                        }),
                        timestamp_writes: None,
                        occlusion_query_set: None,
                        multiview_mask: None,
                    });
                    let vb = vertex_buf.as_ref().ok_or("missing vertex buffer")?;
                    let ib = index_buf.as_ref().ok_or("missing index buffer")?;
                    pass.set_vertex_buffer(0, vb.slice(..));
                    pass.set_index_buffer(ib.slice(..), IndexFormat::Uint16);
                    for k in i..end {
                        let FrameCmd::Draw(draw_index) = frame.cmds[k] else {
                            continue;
                        };
                        let draw = &frame.draws[draw_index];
                        if draw.stencil_mode != 0 {
                            pass.set_stencil_reference(draw.stencil_ref);
                        }
                        pass.set_pipeline(&draw_pipelines[draw_index]);
                        let dynamic_offset = (draw_index as u64 * UNIFORM_STRIDE) as u32;
                        pass.set_bind_group(0, &bind_groups[draw_index], &[dynamic_offset]);
                        pass.draw_indexed(
                            draw.index_offset..draw.index_offset + draw.index_count,
                            draw.vertex_offset as i32,
                            0..1,
                        );
                    }
                    i = end;
                }
            }
        }
        Ok(())
    }

    pub fn read_target(&mut self, id: u64, dst: &mut [u8], pitch: u32) -> bool {
        let Some(res) = self.resources.get(&id) else {
            return false;
        };
        if !res.target || pitch / 4 < res.width {
            return false;
        }
        let width = res.width;
        let height = res.height;
        let Some(required) = (height as usize - 1)
            .checked_mul(pitch as usize)
            .and_then(|v| v.checked_add(width as usize * 4))
        else {
            return false;
        };
        if dst.len() < required {
            return false;
        }
        let aligned = (width * 4)
            .checked_add(READBACK_ALIGN - 1)
            .map(|v| v / READBACK_ALIGN * READBACK_ALIGN);
        let Some(aligned) = aligned else {
            return false;
        };
        let Some(size) = aligned.checked_mul(height).map(u64::from) else {
            return false;
        };
        if self
            .readback_buf
            .as_ref()
            .map_or(true, |(_, cap)| *cap < size)
        {
            let buffer = self.device.create_buffer(&BufferDescriptor {
                label: Some("TVP readback"),
                size: size.max(1024).next_multiple_of(256),
                usage: BufferUsages::COPY_DST | BufferUsages::MAP_READ,
                mapped_at_creation: false,
            });
            self.readback_buf = Some((buffer, size));
        }
        let buffer = self.readback_buf.as_ref().unwrap().0.clone();
        let texture = res.image.texture.clone();
        let frame = std::mem::take(&mut self.frame);
        let mut encoder = self.device.create_command_encoder(&Default::default());
        if self.record_frame(&mut encoder, frame).is_err() {
            self.release_retired();
            return false;
        }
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
        let submitted = self.queue.submit([encoder.finish()]);
        // The queue owns submitted references, even when mapping later fails.
        self.release_retired();
        let Some(index) = submitted else {
            return false;
        };
        let slice = buffer.slice(0..size);
        let (tx, rx) = std::sync::mpsc::channel();
        slice.map_async(MapMode::Read, move |result| {
            let _ = tx.send(result);
        });
        if self
            .device
            .poll(PollType::Wait {
                submission_index: Some(index),
                timeout: Some(std::time::Duration::from_secs(5)),
            })
            .is_err()
        {
            return false;
        }
        if rx.try_recv().map_or(true, |r| r.is_err()) {
            return false;
        }
        {
            let Ok(mapped) = slice.get_mapped_range() else {
                return false;
            };
            // Bottom-up rows, matching GL readback and the plugin NDC conventions.
            for y in 0..height as usize {
                let src = (height as usize - 1 - y) * aligned as usize;
                let dst_offset = y * pitch as usize;
                dst[dst_offset..dst_offset + width as usize * 4]
                    .copy_from_slice(&mapped[src..src + width as usize * 4]);
            }
        }
        buffer.unmap();
        true
    }

    pub fn capture_layers(
        &mut self,
        width: u32,
        height: u32,
        layers: &[LayerRef],
    ) -> Option<Vec<u8>> {
        if width == 0 || height == 0 || width.max(height) > MAX_DIM {
            return None;
        }
        let format = TextureFormat::Rgba8Unorm;
        let texture = self.device.create_texture(&TextureDescriptor {
            label: Some("TVP capture"),
            size: Extent3d {
                width,
                height,
                depth_or_array_layers: 1,
            },
            mip_level_count: 1,
            sample_count: 1,
            dimension: TextureDimension::D2,
            format,
            usage: TextureUsages::RENDER_ATTACHMENT | TextureUsages::COPY_SRC,
            view_formats: &[],
            texture_binding_view_dimension: None,
        });
        let view = texture.create_view(&Default::default());
        self.draw_layers(format, &view, layers).ok()?;
        let aligned = (width * 4).checked_add(READBACK_ALIGN - 1)? / READBACK_ALIGN
            * READBACK_ALIGN;
        let size = u64::from(aligned).checked_mul(u64::from(height))?;
        let buffer = self.device.create_buffer(&BufferDescriptor {
            label: Some("TVP capture readback"),
            size: size.max(1024).next_multiple_of(256),
            usage: BufferUsages::COPY_DST | BufferUsages::MAP_READ,
            mapped_at_creation: false,
        });
        let mut encoder = self.device.create_command_encoder(&Default::default());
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
        let index = self.queue.submit([encoder.finish()])?;
        let slice = buffer.slice(0..size);
        let (tx, rx) = std::sync::mpsc::channel();
        slice.map_async(MapMode::Read, move |result| {
            let _ = tx.send(result);
        });
        if self
            .device
            .poll(PollType::Wait {
                submission_index: Some(index),
                timeout: Some(std::time::Duration::from_secs(5)),
            })
            .is_err()
        {
            return None;
        }
        if rx.try_recv().map_or(true, |r| r.is_err()) {
            return None;
        }
        let mut out = vec![0u8; width as usize * height as usize * 4];
        {
            let Ok(mapped) = slice.get_mapped_range() else {
                return None;
            };
            for y in 0..height as usize {
                let src = y * aligned as usize;
                let dst = y * width as usize * 4;
                out[dst..dst + width as usize * 4]
                    .copy_from_slice(&mapped[src..src + width as usize * 4]);
            }
        }
        buffer.unmap();
        Some(out)
    }

    pub fn draw_layers(
        &mut self,
        format: TextureFormat,
        target: &TextureView,
        layers: &[LayerRef],
    ) -> Result<(), &'static str> {
        if layers.is_empty() || layers.len() > crate::LIMIT {
            return Err("invalid layers");
        }
        for layer in layers {
            if !layer.rect.iter().all(|v| v.is_finite())
                || layer.rect[2] <= 0.0
                || layer.rect[3] <= 0.0
                || !self.resources.contains_key(&layer.resource)
            {
                return Err("invalid layer");
            }
        }
        if !self.compositors.iter().any(|(f, _)| *f == format) {
            let compositor = Compositor::new_with_layout(
                &self.device,
                &self.queue,
                format,
                self.texture_layout.clone(),
            );
            self.compositors.push((format, compositor));
        }
        let frame = std::mem::take(&mut self.frame);
        let result = (|| -> Result<(), &'static str> {
            let mut encoder = self.device.create_command_encoder(&Default::default());
            self.record_frame(&mut encoder, frame)?;
            {
                let compositor = &self
                    .compositors
                    .iter()
                    .find(|(f, _)| *f == format)
                    .ok_or("missing compositor")?
                    .1;
                let mut draw_layers = Vec::with_capacity(layers.len());
                for layer in layers {
                    let resource =
                        self.resources.get(&layer.resource).ok_or("missing layer")?;
                    draw_layers.push(Layer {
                        image: &resource.image,
                        rect: layer.rect,
                        blend: layer.blend,
                    });
                }
                compositor.record(&mut encoder, target, &draw_layers)?;
            }
            self.queue
                .submit([encoder.finish()])
                .ok_or("submission failed")?;
            Ok(())
        })();
        self.release_retired();
        result
    }
}
