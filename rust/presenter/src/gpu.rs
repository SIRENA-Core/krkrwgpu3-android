//! GPU textures, render targets, mesh/mask rendering for plugin composition.
use crate::{create_image, create_texture_layout, Blend, Compositor, Image, Layer, Rect};
use std::collections::{HashMap, HashSet};
use std::num::NonZeroU64;
use wgpu::*;

// A single animation frame can span multiple draw batches.
const MAX_DRAWS: usize = 8192;
const MAX_COMMANDS: usize = 16384;
const MAX_BATCH_LAYER_OPS: usize = 256;
const MAX_BATCH_COPIES: usize = 32;
const MAX_BIND_CACHE: usize = 1024;
pub(crate) const MAX_VERTICES: u32 = 1 << 16;
pub(crate) const MAX_INDICES: u32 = 1 << 18;
const MAX_MESH_PIPELINE_CACHE: usize = 2048;
const MAX_FRAME_VERTEX_FLOATS: usize = 1 << 22;
const MAX_FRAME_INDICES: usize = 1 << 23;
const MAX_RESOURCES: usize = 8192;
const MAX_DIM: u32 = 8192;
// Snapshots are scratch copies of a target/self-aliased source rect. Bound a
// single temporary snapshot so a huge layer op cannot request hundreds of MiB
// of GPU memory; callers fall back to the CPU path when this limit is exceeded.
const MAX_SNAPSHOT_BYTES: u64 = 48 * 1024 * 1024;
// Do not keep oversized scratch textures allocated between frames; release
// them after each flush and let the next frame recreate only what it needs.
const MAX_RETAINED_SNAPSHOT_BYTES: u64 = 16 * 1024 * 1024;
// Bound synchronous GPU->CPU readback waits so a stalled driver/queue cannot
// freeze the main thread for multiple seconds per texture.
const READBACK_POLL_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(1);
const READBACK_MAP_TIMEOUT: std::time::Duration = std::time::Duration::from_millis(500);
const UNIFORM_SIZE: u64 = 64;
const LAYER_OP_UNIFORM_SIZE: u64 = 128;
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
    Replace,
    ReplaceColor,
    ConstAlphaHda,
    ConstAlpha,
    Add,
    PremulAll,
    AdditiveAlphaHda,
    ReplaceOpaque,
    ConstAlphaA,
    AdditiveAlphaA,
    AlphaBlendD,
    ConstAlphaBlendD,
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
            50 => Some(Self::Replace),
            51 => Some(Self::ReplaceColor),
            52 => Some(Self::ConstAlphaHda),
            53 => Some(Self::ConstAlpha),
            54 => Some(Self::Add),
            55 => Some(Self::PremulAll),
            56 => Some(Self::AdditiveAlphaHda),
            57 => Some(Self::ReplaceOpaque),
            58 => Some(Self::ConstAlphaA),
            59 => Some(Self::AdditiveAlphaA),
            61 => Some(Self::AlphaBlendD),
            62 => Some(Self::ConstAlphaBlendD),
            _ => None,
        }
    }
    fn premultiplies(self) -> bool {
        matches!(self, Self::PmaNormal | Self::PmaAdd | Self::PmaMul)
    }
    fn constant_alpha(self) -> bool {
        matches!(
            self,
            Self::ConstAlphaHda
                | Self::ConstAlpha
                | Self::Add
                | Self::ConstAlphaA
                | Self::ConstAlphaBlendD
        )
    }
    fn scale_rgb_by_opacity(self) -> bool {
        matches!(self, Self::AdditiveAlphaHda | Self::AdditiveAlphaA)
    }
    fn force_opaque(self) -> bool {
        matches!(self, Self::ReplaceOpaque)
    }
    fn blend_state(self) -> BlendState {
        let add = |src, dst| BlendComponent {
            src_factor: src,
            dst_factor: dst,
            operation: BlendOperation::Add,
        };
        let (color, alpha) = match self {
            Self::Layer | Self::MotionPsAdd | Self::MotionPsSub | Self::Replace | Self::ReplaceColor => {
                return BlendState::REPLACE
            }
            Self::Alpha | Self::ConstAlphaHda => (
                add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
                BlendComponent {
                    src_factor: BlendFactor::One,
                    dst_factor: BlendFactor::One,
                    operation: BlendOperation::Max,
                },
            ),
            Self::ConstAlpha => (
                add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
                add(BlendFactor::Zero, BlendFactor::Zero),
            ),
            Self::Add => (
                add(BlendFactor::SrcAlpha, BlendFactor::One),
                add(BlendFactor::Zero, BlendFactor::One),
            ),
            Self::PremulAll | Self::ConstAlphaA | Self::AdditiveAlphaA => (
                add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
                add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
            ),
            Self::AdditiveAlphaHda => (
                add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
                add(BlendFactor::Zero, BlendFactor::One),
            ),
            Self::ReplaceOpaque | Self::AlphaBlendD | Self::ConstAlphaBlendD => {
                return BlendState::REPLACE
            }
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
    fn write_mask(self) -> ColorWrites {
        match self {
            Self::ReplaceColor
            | Self::ConstAlphaHda
            | Self::Add
            | Self::AdditiveAlphaHda => ColorWrites::COLOR,
            _ => ColorWrites::ALL,
        }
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

#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
enum LayerOpBlend {
    ReplaceAll,
    ReplaceColor,
    ReplaceAlpha,
    RemoveOpacity,
    AlphaColor,
    AlphaZeroA,
    PremulColor,
    PremulAll,
    AddColor,
    MulColor,
    ScreenColor,
}

impl LayerOpBlend {
    fn target_state(self) -> (BlendState, ColorWrites) {
        let add = |src, dst| BlendComponent {
            src_factor: src,
            dst_factor: dst,
            operation: BlendOperation::Add,
        };
        match self {
            Self::ReplaceAll => (BlendState::REPLACE, ColorWrites::ALL),
            Self::ReplaceColor => (BlendState::REPLACE, ColorWrites::COLOR),
            Self::ReplaceAlpha => (BlendState::REPLACE, ColorWrites::ALPHA),
            Self::RemoveOpacity => (
                BlendState {
                    color: BlendComponent::REPLACE,
                    alpha: add(BlendFactor::Zero, BlendFactor::SrcAlpha),
                },
                ColorWrites::ALPHA,
            ),
            Self::AlphaColor => (
                BlendState {
                    color: add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
                    alpha: BlendComponent::REPLACE,
                },
                ColorWrites::COLOR,
            ),
            Self::AlphaZeroA => (
                BlendState {
                    color: add(BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha),
                    alpha: add(BlendFactor::Zero, BlendFactor::Zero),
                },
                ColorWrites::ALL,
            ),
            Self::PremulColor => (
                BlendState {
                    color: add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
                    alpha: BlendComponent::REPLACE,
                },
                ColorWrites::COLOR,
            ),
            Self::PremulAll => (
                BlendState {
                    color: add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
                    alpha: add(BlendFactor::One, BlendFactor::OneMinusSrcAlpha),
                },
                ColorWrites::ALL,
            ),
            Self::AddColor => (
                BlendState {
                    color: add(BlendFactor::SrcAlpha, BlendFactor::One),
                    alpha: BlendComponent::REPLACE,
                },
                ColorWrites::COLOR,
            ),
            Self::MulColor => (
                BlendState {
                    color: add(BlendFactor::Zero, BlendFactor::Src),
                    alpha: BlendComponent::REPLACE,
                },
                ColorWrites::COLOR,
            ),
            Self::ScreenColor => (
                BlendState {
                    color: add(BlendFactor::OneMinusDst, BlendFactor::One),
                    alpha: BlendComponent::REPLACE,
                },
                ColorWrites::COLOR,
            ),
        }
    }
}

/// (blend, needs_dst_snapshot, needs_src, needs_src2)
fn classify_layer_op(mode: u32) -> Option<(LayerOpBlend, bool, bool, bool, bool)> {
    use LayerOpBlend::*;
    Some(match mode {
        0 | 1 => (ReplaceAll, false, true, false, false), // Copy, CopyOpaqueImage
        2 => (ReplaceColor, false, true, false, false),   // CopyColor
        3 => (ReplaceAlpha, false, true, false, false),   // CopyMask
        4 => (ReplaceAll, false, false, false, false),    // FillARGB
        5 => (ReplaceColor, false, false, false, false),  // FillColor
        6 => (ReplaceAlpha, false, false, false, false),  // FillMask
        7 => (RemoveOpacity, false, false, false, false), // RemoveConstOpacity
        8 => (AlphaColor, false, true, false, false),     // AlphaBlend / PsAlphaBlend
        9 => (PremulColor, false, true, false, false),    // AdditiveAlphaBlend (HDA)
        10 => (AlphaColor, false, false, false, false),   // ConstColorAlphaBlend
        11 => (AlphaColor, false, true, false, false),    // ConstAlphaBlend_HDA
        12 | 28 | 29 => (ReplaceAll, false, true, true, false), // ConstAlphaBlend_SD / _a / _d
        13 => (AddColor, false, true, false, false),      // AddBlend
        14 => (ReplaceAll, true, true, false, false),     // PsAddBlend
        15 => (PremulAll, false, false, false, false),    // ConstColorAlphaBlend_a
        16 => (AlphaZeroA, false, true, false, false),    // ConstAlphaBlend (non-HDA)
        17..=19 => (PremulAll, false, true, false, false), // AlphaBlend_a, AdditiveAlphaBlend_a, ConstAlphaBlend_a
        20 | 21 => (ReplaceAll, true, true, false, false), // AlphaBlend_d, ConstAlphaBlend_d
        22 => (ReplaceAll, true, false, false, false),    // ConstColorAlphaBlend_d
        23..=27 | 30..=39 | 44 => (ReplaceAll, true, true, false, false), // Sub, Dodge, Darken, Lighten, Ps*
        40 | 41 => (MulColor, false, true, false, false), // MulBlend / PsMulBlend
        42 | 43 => (ScreenColor, false, true, false, false), // ScreenBlend / PsScreenBlend
        45..=47 => (ReplaceAll, false, true, true, true), // UnivTransBlend / _a / _d
        _ => return None,
    })
}

/// One GPU 2D layer operation on top-down RGBA8 targets (R6C).
#[derive(Clone, Copy, Debug)]
pub struct LayerOp {
    pub dst: u64,
    pub src: u64,
    pub src2: u64,
    pub dst_rect: [u32; 4],
    pub src_rect: [u32; 4],
    pub src2_rect: [u32; 4],
    pub mode: u32,
    pub flags: u32,
    pub opacity: f32,
    pub fill_color: [f32; 4],
    pub src3: u64,
    pub src3_rect: [u32; 4],
    pub param0: i32,
    pub param1: i32,
}

#[derive(Clone, Copy)]
enum FrameCmd {
    Clear { target: u64, color: [f64; 4] },
    ClearStencil { target: u64 },
    Draw(usize),
    LayerOp(usize),
}

struct LayerOpCmd {
    dst: u64,
    dst_w: u32,
    dst_h: u32,
    src: u64,
    src2: u64,
    src_w: u32,
    src_h: u32,
    src2_w: u32,
    src2_h: u32,
    src3: u64,
    src3_w: u32,
    src3_h: u32,
    src3_rect: [u32; 4],
    param0: i32,
    param1: i32,
    dst_rect: [u32; 4],
    src_rect: [u32; 4],
    src2_rect: [u32; 4],
    mode: u32,
    flags: u32,
    opacity: f32,
    fill_color: [f32; 4],
    blend: LayerOpBlend,
    needs_dst_snapshot: bool,
    self_alias_src: bool,
    self_alias_src2: bool,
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
    nearest: bool,
    vertex_offset: u32,
    index_offset: u32,
    index_count: u32,
    scissor: Option<[u32; 4]>,
}

#[derive(Default)]
struct FrameState {
    cmds: Vec<FrameCmd>,
    draws: Vec<DrawCmd>,
    layer_ops: Vec<LayerOpCmd>,
    vertices: Vec<[f32; 8]>,
    indices: Vec<u16>,
    referenced: HashSet<u64>,
    copy_ops: usize,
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
    /// threshold, bit 28 stencil-clear command. Bits 29..30 select UV bounds
    /// (0 disabled, 1 whole mesh, 2 per quad), bit 31 selects nearest sampling.
    pub flags: u32,
    pub blend: u32,
    pub opacity: f32,
    pub modulation: [f32; 4],
    pub uniform_color: [f32; 4],
    pub vertices: &'a [f32],
    pub indices: &'a [u16],
    /// Optional target-pixel scissor rectangle (x, y, width, height).
    pub scissor: Option<[u32; 4]>,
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
    layer_op_layout: BindGroupLayout,
    layer_op_shader: ShaderModule,
    layer_op_pipeline_layout: PipelineLayout,
    layer_op_pipelines: HashMap<LayerOpBlend, RenderPipeline>,
    dummy_mask: Image,
    layer_snapshot: Option<Image>,
    layer_op_dst_snapshot: Option<Image>,
    layer_op_src_snapshot: Option<Image>,
    compositors: Vec<(TextureFormat, Compositor)>,
    resources: HashMap<u64, Resource>,
    retired: HashMap<u64, Resource>,
    next_id: u64,
    frame: FrameState,
    vertex_buf: Option<Buffer>,
    index_buf: Option<Buffer>,
    uniform_buf: Option<Buffer>,
    layer_op_uniform_buf: Option<Buffer>,
    readback_buf: Option<(Buffer, u64)>,
    bind_cache: HashMap<(u64, u64), BindGroup>,
    layer_op_bind_cache: HashMap<(u64, u64, bool, u64), BindGroup>,
}

impl DrawCmd {
    fn needs_snapshot(&self) -> bool {
        // Layer modes that read the previous destination plus motion PsAdd/PsSub.
        matches!(self.layer_code, 101..=106 | 108 | 110 | 200 | 201 | 204 | 205)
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
        let layer_op_layout = device.create_bind_group_layout(&BindGroupLayoutDescriptor {
            label: Some("TVP layer op"),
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
                    ty: BindingType::Texture {
                        sample_type: TextureSampleType::Float { filterable: true },
                        view_dimension: TextureViewDimension::D2,
                        multisampled: false,
                    },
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
                    ty: BindingType::Sampler(SamplerBindingType::Filtering),
                    count: None,
                },
                BindGroupLayoutEntry {
                    binding: 4,
                    visibility: ShaderStages::VERTEX_FRAGMENT,
                    ty: BindingType::Buffer {
                        ty: BufferBindingType::Uniform,
                        has_dynamic_offset: true,
                        min_binding_size: NonZeroU64::new(LAYER_OP_UNIFORM_SIZE),
                    },
                    count: None,
                },
                BindGroupLayoutEntry {
                    binding: 5,
                    visibility: ShaderStages::FRAGMENT,
                    ty: BindingType::Texture {
                        sample_type: TextureSampleType::Float { filterable: true },
                        view_dimension: TextureViewDimension::D2,
                        multisampled: false,
                    },
                    count: None,
                },
            ],
        });
        let layer_op_shader = device.create_shader_module(include_wgsl!("layer_op.wgsl"));
        let layer_op_pipeline_layout =
            device.create_pipeline_layout(&PipelineLayoutDescriptor {
                label: Some("TVP layer op"),
                bind_group_layouts: &[Some(&layer_op_layout)],
                immediate_size: 0,
            });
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
            layer_op_layout,
            layer_op_shader,
            layer_op_pipeline_layout,
            layer_op_pipelines: HashMap::new(),
            dummy_mask,
            layer_snapshot: None,
            layer_op_dst_snapshot: None,
            layer_op_src_snapshot: None,
            compositors: Vec::new(),
            resources: HashMap::new(),
            retired: HashMap::new(),
            next_id: 1,
            frame: FrameState::default(),
            vertex_buf: None,
            index_buf: None,
            uniform_buf: None,
            layer_op_uniform_buf: None,
            readback_buf: None,
            bind_cache: HashMap::new(),
            layer_op_bind_cache: HashMap::new(),
        }
    }

    fn layer_op_pipeline(&mut self, blend: LayerOpBlend) -> RenderPipeline {
        if let Some(pipeline) = self.layer_op_pipelines.get(&blend) {
            return pipeline.clone();
        }
        let (blend_state, write_mask) = blend.target_state();
        let pipeline = self.device.create_render_pipeline(&RenderPipelineDescriptor {
            label: Some("TVP layer op"),
            layout: Some(&self.layer_op_pipeline_layout),
            vertex: VertexState {
                module: &self.layer_op_shader,
                entry_point: Some("vs"),
                compilation_options: Default::default(),
                buffers: &[],
            },
            primitive: PrimitiveState {
                topology: PrimitiveTopology::TriangleStrip,
                cull_mode: None,
                ..Default::default()
            },
            depth_stencil: None,
            multisample: Default::default(),
            fragment: Some(FragmentState {
                module: &self.layer_op_shader,
                entry_point: Some("fs"),
                compilation_options: Default::default(),
                targets: &[Some(ColorTargetState {
                    format: TextureFormat::Rgba8Unorm,
                    blend: Some(blend_state),
                    write_mask,
                })],
            }),
            multiview_mask: None,
            cache: None,
        });
        self.layer_op_pipelines.insert(blend, pipeline.clone());
        pipeline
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
                    array_stride: 32,
                    step_mode: VertexStepMode::Vertex,
                    attributes: &vertex_attr_array![0=>Float32x2,1=>Float32x2,2=>Float32x4],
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
                    write_mask: blend.write_mask(),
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
        if self.mesh_pipelines.len() >= MAX_MESH_PIPELINE_CACHE {
            self.mesh_pipelines.clear();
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
        let Some(res) = self
            .resources
            .get_mut(&id)
            .or_else(|| self.retired.get_mut(&id))
        else {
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
        if self.resources.len() + self.retired.len() >= MAX_RESOURCES {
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
        self.frame.referenced.contains(&id)
    }

    fn get_frame_resource(&self, id: u64) -> Option<&Resource> {
        self.resources.get(&id).or_else(|| self.retired.get(&id))
    }

    fn evict_resource_caches(&mut self, id: u64) {
        self.bind_cache
            .retain(|(texture, mask), _| *texture != id && *mask != id);
        self.layer_op_bind_cache
            .retain(|(src, src2, _, src3), _| *src != id && *src2 != id && *src3 != id);
    }

    fn snapshot_bytes(image: &Option<Image>) -> u64 {
        image.as_ref().map_or(0, |image| {
            u64::from(image.texture.width())
                * u64::from(image.texture.height())
                * 4
        })
    }

    fn grow_snapshot(
        device: &Device,
        layout: &BindGroupLayout,
        sampler: &Sampler,
        slot: &mut Option<Image>,
        w: u32,
        h: u32,
    ) -> Result<bool, &'static str> {
        if w == 0 || h == 0 {
            return Ok(false);
        }
        let needs_new = slot
            .as_ref()
            .is_none_or(|s| s.texture.width() < w || s.texture.height() < h);
        if !needs_new {
            return Ok(false);
        }
        let (nw, nh) = if let Some(existing) = slot.as_ref() {
            let cw = existing.texture.width().max(w);
            let ch = existing.texture.height().max(h);
            if u64::from(cw) * u64::from(ch) * 4 <= MAX_SNAPSHOT_BYTES {
                (cw, ch)
            } else {
                if u64::from(w) * u64::from(h) * 4 > MAX_SNAPSHOT_BYTES {
                    return Err("snapshot too large");
                }
                (w, h)
            }
        } else {
            if u64::from(w) * u64::from(h) * 4 > MAX_SNAPSHOT_BYTES {
                return Err("snapshot too large");
            }
            (w, h)
        };
        *slot = Some(create_image(
            device,
            layout,
            sampler,
            nw,
            nh,
            TextureUsages::TEXTURE_BINDING | TextureUsages::COPY_DST,
        )?);
        Ok(true)
    }

    fn mesh_snapshot_overflow(&self, w: u32, h: u32) -> bool {
        let (mut mw, mut mh) = (w, h);
        for d in &self.frame.draws {
            if d.needs_snapshot() {
                mw = mw.max(d.target_w as u32);
                mh = mh.max(d.target_h as u32);
            }
        }
        u64::from(mw) * u64::from(mh) * 4 > MAX_SNAPSHOT_BYTES
    }

    fn layer_op_dst_snapshot_overflow(&self, w: u32, h: u32) -> bool {
        let (mut mw, mut mh) = (w, h);
        for op in &self.frame.layer_ops {
            if op.needs_dst_snapshot {
                mw = mw.max(op.dst_rect[2]);
                mh = mh.max(op.dst_rect[3]);
            }
        }
        u64::from(mw) * u64::from(mh) * 4 > MAX_SNAPSHOT_BYTES
    }

    fn layer_op_src_snapshot_overflow(&self, w: u32, h: u32) -> bool {
        let (mut mw, mut mh) = (w, h);
        for op in &self.frame.layer_ops {
            if op.self_alias_src || op.self_alias_src2 {
                mw = mw.max(op.src_rect[2]);
                mh = mh.max(op.src_rect[3]);
            }
        }
        u64::from(mw) * u64::from(mh) * 4 > MAX_SNAPSHOT_BYTES
    }

    /// Total size of the retained scratch snapshot textures, in bytes.
    pub fn cached_snapshot_bytes(&self) -> u64 {
        Self::snapshot_bytes(&self.layer_snapshot)
            + Self::snapshot_bytes(&self.layer_op_dst_snapshot)
            + Self::snapshot_bytes(&self.layer_op_src_snapshot)
    }

    /// Drop all scratch snapshot textures and any bind groups that reference them.
    pub fn release_snapshots(&mut self) {
        if self.layer_snapshot.take().is_some() {
            self.bind_cache.clear();
        }
        let had_layer_snapshot = self.layer_op_dst_snapshot.take().is_some()
            | self.layer_op_src_snapshot.take().is_some();
        if had_layer_snapshot {
            self.layer_op_bind_cache.clear();
        }
        // Compact/memory-pressure also releases the reusable readback staging buffer.
        self.readback_buf = None;
    }

    fn trim_large_snapshots(&mut self) {
        let mut sizes = [
            Self::snapshot_bytes(&self.layer_snapshot),
            Self::snapshot_bytes(&self.layer_op_dst_snapshot),
            Self::snapshot_bytes(&self.layer_op_src_snapshot),
        ];
        let mut total: u64 = sizes.iter().sum();
        while total > MAX_RETAINED_SNAPSHOT_BYTES {
            let mut victim: Option<usize> = None;
            for i in 0..sizes.len() {
                if sizes[i] > 0
                    && victim.is_none_or(|j| sizes[i] > sizes[j])
                {
                    victim = Some(i);
                }
            }
            let Some(i) = victim else {
                break;
            };
            total = total.saturating_sub(sizes[i]);
            sizes[i] = 0;
            match i {
                0 => {
                    self.layer_snapshot = None;
                    self.bind_cache.clear();
                }
                1 => {
                    self.layer_op_dst_snapshot = None;
                    self.layer_op_bind_cache.clear();
                }
                _ => {
                    self.layer_op_src_snapshot = None;
                    self.layer_op_bind_cache.clear();
                }
            }
        }
    }

    fn flush_frame(&mut self) -> Result<(), &'static str> {
        if self.frame.cmds.is_empty() {
            let had_retired = !self.retired.is_empty();
            self.release_retired();
            let poll_failed = had_retired && self.device.poll(PollType::Poll).is_err();
            self.trim_large_snapshots();
            if poll_failed {
                return Err("device poll failed");
            }
            return Ok(());
        }
        let frame = std::mem::take(&mut self.frame);
        let mut encoder = self.device.create_command_encoder(&Default::default());
        let record_res = self.record_frame(&mut encoder, frame);
        let submit_res = match record_res {
            Ok(()) => self
                .queue
                .submit([encoder.finish()])
                .ok_or("submission failed")
                .map(|_| ()),
            Err(e) => Err(e),
        };
        self.release_retired();
        self.trim_large_snapshots();
        let poll_res = self.device.poll(PollType::Poll);
        submit_res?;
        if poll_res.is_err() {
            return Err("device poll failed");
        }
        Ok(())
    }

    pub fn flush_and_poll(&mut self) -> Result<(), &'static str> {
        if !self.frame.cmds.is_empty() || !self.retired.is_empty() {
            return self.flush_frame();
        }
        self.trim_large_snapshots();
        if self.device.poll(PollType::Poll).is_err() {
            return Err("device poll failed");
        }
        Ok(())
    }

    pub fn destroy_resource(&mut self, id: u64) {
        let Some(res) = self.resources.remove(&id) else {
            return;
        };
        self.evict_resource_caches(id);
        if self.resource_in_frame(id) {
            self.retired.insert(id, res);
        }
    }

    fn release_retired(&mut self) {
        if self.retired.is_empty() {
            return;
        }
        let ids: Vec<u64> = self.retired.keys().copied().collect();
        for id in ids {
            self.evict_resource_caches(id);
        }
        self.retired.clear();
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
        if self.resource_in_frame(id) && self.flush_frame().is_err() {
            return false;
        }
        let Some(res) = self.resources.get(&id) else {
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

    pub fn upload_target_rect(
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
        if !res.target {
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
        if self.resource_in_frame(id) && self.flush_frame().is_err() {
            return false;
        }
        let Some(res) = self.resources.get(&id) else {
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
        if self.resource_in_frame(id) && self.flush_frame().is_err() {
            return false;
        }
        let Some(res) = self.resources.get(&id) else {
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
        if self.frame.cmds.len() >= MAX_COMMANDS && self.flush_frame().is_err() {
            return false;
        }
        let Some(res) = self.resources.get(&id) else {
            return false;
        };
        if !res.target {
            return false;
        }
        let color = [
            f64::from(rgba & 0xff) / 255.0,
            f64::from((rgba >> 8) & 0xff) / 255.0,
            f64::from((rgba >> 16) & 0xff) / 255.0,
            f64::from((rgba >> 24) & 0xff) / 255.0,
        ];
        self.frame.referenced.insert(id);
        self.frame.cmds.push(FrameCmd::Clear { target: id, color });
        true
    }

    pub fn draw_mesh(&mut self, draw: &MeshDraw<'_>) -> bool {
        let uv_mode = (draw.flags >> 29) & 3;
        if uv_mode > 2
            || !draw.opacity.is_finite()
            || !draw.modulation.iter().all(|v| v.is_finite())
            || !draw.uniform_color.iter().all(|v| v.is_finite())
        {
            return false;
        }
        let stencil_clear = draw.flags & (1 << 28) != 0;
        if stencil_clear {
            if self.frame.cmds.len() >= MAX_COMMANDS && self.flush_frame().is_err() {
                return false;
            }
            let Some(target) = self.resources.get(&draw.target) else {
                return false;
            };
            if !target.target {
                return false;
            }
            self.frame.referenced.insert(draw.target);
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
        if matches!(
            blend,
            MeshBlend::MotionPsAdd
                | MeshBlend::MotionPsSub
                | MeshBlend::AlphaBlendD
                | MeshBlend::ConstAlphaBlendD
        ) && draw.mask != 0
        {
            // These modes sample the destination snapshot through the mask binding;
            // combining them with an alpha mask is not supported and must fail loudly.
            return false;
        }
        if draw.vertices.is_empty() || draw.vertices.len() % 4 != 0 {
            return false;
        }
        let vertex_count = draw.vertices.len() / 4;
        if vertex_count > MAX_VERTICES as usize
            || draw.indices.is_empty()
            || draw.indices.len() % 3 != 0
            || draw.indices.len() > MAX_INDICES as usize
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
        let group_size = match uv_mode {
            0 | 1 => vertex_count,
            2 if vertex_count % 4 == 0 => 4,
            _ => return false,
        };
        let layer_code = match blend {
            MeshBlend::Layer => draw.blend,
            MeshBlend::MotionPsAdd => 200,
            MeshBlend::MotionPsSub => 201,
            MeshBlend::MotionPsMul => 202,
            MeshBlend::MotionPsScreen => 203,
            MeshBlend::AlphaBlendD => 204,
            MeshBlend::ConstAlphaBlendD => 205,
            _ => 0,
        };
        let needs_snap = matches!(layer_code, 101..=106 | 108 | 110 | 200 | 201 | 204 | 205);
        let target_dims = self
            .resources
            .get(&draw.target)
            .filter(|t| t.target)
            .map(|t| (t.width, t.height));
        let snapshot_overflow = needs_snap
            && target_dims.is_some_and(|(w, h)| self.mesh_snapshot_overflow(w, h));
        if self.frame.draws.len() >= MAX_DRAWS
            || self.frame.cmds.len() >= MAX_COMMANDS
            || (self.frame.vertices.len() + vertex_count) * 8 > MAX_FRAME_VERTEX_FLOATS
            || self.frame.indices.len() + draw.indices.len() > MAX_FRAME_INDICES
            || (needs_snap && self.frame.copy_ops >= MAX_BATCH_COPIES)
            || snapshot_overflow
        {
            if self.flush_frame().is_err() {
                return false;
            }
        }
        let Some(target) = self.resources.get(&draw.target) else {
            return false;
        };
        if !target.target || draw.texture == draw.target {
            return false;
        }
        let Some(source) = self.resources.get(&draw.texture) else {
            return false;
        };
        if draw.mask != 0 && (draw.mask == draw.target || !self.resources.contains_key(&draw.mask))
        {
            return false;
        }
        if let Some([sx, sy, sw, sh]) = draw.scissor {
            if sw == 0
                || sh == 0
                || sx.checked_add(sw).is_none_or(|v| v > target.width)
                || sy.checked_add(sh).is_none_or(|v| v > target.height)
            {
                return false;
            }
        }
        let target_w = target.width as f32;
        let target_h = target.height as f32;
        if needs_snap
            && u64::from(target.width) * u64::from(target.height) * 4 > MAX_SNAPSHOT_BYTES
        {
            return false;
        }
        let vertex_offset = self.frame.vertices.len() as u32;
        let index_offset = self.frame.indices.len() as u32;
        self.frame.vertices.reserve(vertex_count);
        for group in draw.vertices.chunks_exact(group_size * 4) {
            let mut bounds = [0.0, 0.0, 1.0, 1.0];
            if uv_mode != 0 {
                for (axis, size) in [source.width, source.height].into_iter().enumerate() {
                    let mut lo = f32::INFINITY;
                    let mut hi = f32::NEG_INFINITY;
                    for vertex in group.chunks_exact(4) {
                        lo = lo.min(vertex[2 + axis]);
                        hi = hi.max(vertex[2 + axis]);
                    }
                    let inset = (0.5 / size as f32).min((hi - lo) * 0.5);
                    bounds[axis] = lo + inset;
                    bounds[axis + 2] = (hi - inset).max(bounds[axis]);
                }
            }
            let [u0, v0, u1, v1] = bounds;
            self.frame.vertices.extend(group.chunks_exact(4).map(|v| {
                [v[0], v[1], v[2], v[3], u0, v0, u1, v1]
            }));
        }
        self.frame.indices.extend_from_slice(draw.indices);
        let slot = self.frame.draws.len();
        self.frame.referenced.insert(draw.target);
        self.frame.referenced.insert(draw.texture);
        if draw.mask != 0 {
            self.frame.referenced.insert(draw.mask);
        }
        if needs_snap {
            self.frame.copy_ops += 1;
        }
        self.frame.draws.push(DrawCmd {
            target: draw.target,
            target_w,
            target_h,
            texture: draw.texture,
            mask: draw.mask,
            blend,
            layer_code,
            mask_inverted: draw.flags & 1 != 0,
            uniform_enabled: draw.flags & 2 != 0,
            opacity: draw.opacity,
            modulation: draw.modulation,
            uniform_color: draw.uniform_color,
            stencil_mode,
            stencil_ref,
            stencil_write_mask,
            alpha_threshold: alpha_test as f32 / 255.0,
            nearest: draw.flags & (1 << 31) != 0,
            vertex_offset,
            index_offset,
            index_count: draw.indices.len() as u32,
            scissor: draw.scissor,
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

    fn layer_op_uniform_buffer(&mut self, needed: u64) -> Buffer {
        if let Some(buffer) = &self.layer_op_uniform_buf {
            if buffer.size() >= needed {
                return buffer.clone();
            }
        }
        let size = needed.max(1024).next_multiple_of(256);
        let buffer = self.device.create_buffer(&BufferDescriptor {
            label: Some("TVP layer op uniforms"),
            size,
            usage: BufferUsages::UNIFORM | BufferUsages::COPY_DST,
            mapped_at_creation: false,
        });
        self.layer_op_uniform_buf = Some(buffer.clone());
        self.layer_op_bind_cache.clear();
        buffer
    }

    pub fn layer_op(&mut self, op: &LayerOp) -> bool {
        if op.flags & !1 != 0
            || !op.opacity.is_finite()
            || !op.fill_color.iter().all(|v| v.is_finite())
        {
            return false;
        }
        let Some((blend, needs_dst_snapshot, needs_src, needs_src2, needs_src3)) =
            classify_layer_op(op.mode)
        else {
            return false;
        };
        let Some(dst_res) = self.resources.get(&op.dst) else {
            return false;
        };
        if !dst_res.target {
            return false;
        }
        let dst_w = dst_res.width;
        let dst_h = dst_res.height;
        if op.dst_rect[2] == 0
            || op.dst_rect[3] == 0
            || op.dst_rect[0].checked_add(op.dst_rect[2]).is_none_or(|v| v > dst_w)
            || op.dst_rect[1].checked_add(op.dst_rect[3]).is_none_or(|v| v > dst_h)
        {
            return false;
        }
        let mut src_w = dst_w;
        let mut src_h = dst_h;
        if needs_src {
            let Some(src_res) = self.resources.get(&op.src) else {
                return false;
            };
            src_w = src_res.width;
            src_h = src_res.height;
            if op.src_rect[2] == 0
                || op.src_rect[3] == 0
                || op.src_rect[0].checked_add(op.src_rect[2]).is_none_or(|v| v > src_w)
                || op.src_rect[1].checked_add(op.src_rect[3]).is_none_or(|v| v > src_h)
            {
                return false;
            }
        }
        let mut src2_w = src_w;
        let mut src2_h = src_h;
        if needs_src2 {
            let Some(src2_res) = self.resources.get(&op.src2) else {
                return false;
            };
            src2_w = src2_res.width;
            src2_h = src2_res.height;
            if op.src2_rect[2] != op.src_rect[2]
                || op.src2_rect[3] != op.src_rect[3]
                || op.src2_rect[0].checked_add(op.src2_rect[2]).is_none_or(|v| v > src2_w)
                || op.src2_rect[1].checked_add(op.src2_rect[3]).is_none_or(|v| v > src2_h)
            {
                return false;
            }
        }
        let mut src3_w = src_w;
        let mut src3_h = src_h;
        if needs_src3 {
            let Some(src3_res) = self.resources.get(&op.src3) else {
                return false;
            };
            src3_w = src3_res.width;
            src3_h = src3_res.height;
            if op.src3_rect[2] == 0
                || op.src3_rect[3] == 0
                || op.src3_rect[0].checked_add(op.src3_rect[2]).is_none_or(|v| v > src3_w)
                || op.src3_rect[1].checked_add(op.src3_rect[3]).is_none_or(|v| v > src3_h)
                || op.src3 == op.dst
                || op.src3 == op.src
                || op.src3 == op.src2
            {
                return false;
            }
        }
        let self_alias_src = needs_src && op.src == op.dst;
        let self_alias_src2 = needs_src2 && op.src2 == op.dst;
        if self_alias_src
            && self_alias_src2
            && (op.src_rect[0] != op.src2_rect[0] || op.src_rect[1] != op.src2_rect[1])
        {
            return false;
        }
        if needs_dst_snapshot
            && u64::from(op.dst_rect[2]) * u64::from(op.dst_rect[3]) * 4 > MAX_SNAPSHOT_BYTES
        {
            return false;
        }
        if (self_alias_src || self_alias_src2)
            && u64::from(op.src_rect[2]) * u64::from(op.src_rect[3]) * 4 > MAX_SNAPSHOT_BYTES
        {
            return false;
        }
        let copy_increment = usize::from(needs_dst_snapshot)
            + usize::from(self_alias_src || self_alias_src2);
        let dst_snapshot_overflow = needs_dst_snapshot
            && self.layer_op_dst_snapshot_overflow(op.dst_rect[2], op.dst_rect[3]);
        let src_snapshot_overflow = (self_alias_src || self_alias_src2)
            && self.layer_op_src_snapshot_overflow(op.src_rect[2], op.src_rect[3]);
        if self.frame.cmds.len() >= MAX_COMMANDS
            || self.frame.layer_ops.len() >= MAX_BATCH_LAYER_OPS
            || (copy_increment > 0 && self.frame.copy_ops + copy_increment > MAX_BATCH_COPIES)
            || dst_snapshot_overflow
            || src_snapshot_overflow
        {
            if self.flush_frame().is_err() {
                return false;
            }
        }
        let slot = self.frame.layer_ops.len();
        self.frame.referenced.insert(op.dst);
        if needs_src {
            self.frame.referenced.insert(op.src);
        }
        if needs_src2 {
            self.frame.referenced.insert(op.src2);
        }
        if needs_src3 {
            self.frame.referenced.insert(op.src3);
        }
        self.frame.copy_ops += copy_increment;
        self.frame.layer_ops.push(LayerOpCmd {
            dst: op.dst,
            dst_w,
            dst_h,
            src: if needs_src { op.src } else { 0 },
            src2: if needs_src2 { op.src2 } else { 0 },
            src_w,
            src_h,
            src2_w,
            src2_h,
            src3: if needs_src3 { op.src3 } else { 0 },
            src3_w,
            src3_h,
            src3_rect: op.src3_rect,
            param0: op.param0,
            param1: op.param1,
            dst_rect: op.dst_rect,
            src_rect: op.src_rect,
            src2_rect: op.src2_rect,
            mode: op.mode,
            flags: op.flags,
            opacity: op.opacity,
            fill_color: op.fill_color,
            blend,
            needs_dst_snapshot,
            self_alias_src,
            self_alias_src2,
        });
        self.frame.cmds.push(FrameCmd::LayerOp(slot));
        true
    }

    fn encode_layer_op_uniform(op: &LayerOpCmd, src_snap_size: Option<[u32; 2]>, out: &mut [u8]) {
        let dw = op.dst_w as f32;
        let dh = op.dst_h as f32;
        let x0 = (op.dst_rect[0] as f32 / dw) * 2.0 - 1.0;
        let y0 = 1.0 - (op.dst_rect[1] as f32 / dh) * 2.0;
        let x1 = ((op.dst_rect[0] + op.dst_rect[2]) as f32 / dw) * 2.0 - 1.0;
        let y1 = 1.0 - ((op.dst_rect[1] + op.dst_rect[3]) as f32 / dh) * 2.0;
        let sw = op.src_rect[2] as f32;
        let sh = op.src_rect[3] as f32;
        let (sx, sy, tex_w, tex_h) = if op.self_alias_src {
            let [snap_w, snap_h] = src_snap_size.unwrap_or([op.src_w.max(1), op.src_h.max(1)]);
            (0.0f32, 0.0f32, snap_w as f32, snap_h as f32)
        } else {
            (
                op.src_rect[0] as f32,
                op.src_rect[1] as f32,
                op.src_w.max(1) as f32,
                op.src_h.max(1) as f32,
            )
        };
        let (s2x, s2y, tex2_w, tex2_h) = if op.self_alias_src2 {
            let [snap_w, snap_h] = src_snap_size.unwrap_or([op.src2_w.max(1), op.src2_h.max(1)]);
            (0.0f32, 0.0f32, snap_w as f32, snap_h as f32)
        } else {
            (
                op.src2_rect[0] as f32,
                op.src2_rect[1] as f32,
                op.src2_w.max(1) as f32,
                op.src2_h.max(1) as f32,
            )
        };
        let dst_norm = [x0, y0, x1, y1];
        let src_px = [sx, sy, sw, sh];
        for i in 0..4 {
            out[i * 4..(i + 1) * 4].copy_from_slice(&dst_norm[i].to_le_bytes());
            out[16 + i * 4..20 + i * 4].copy_from_slice(&src_px[i].to_le_bytes());
            out[48 + i * 4..52 + i * 4].copy_from_slice(&op.fill_color[i].to_le_bytes());
        }
        out[32..36].copy_from_slice(&tex_w.to_le_bytes());
        out[36..40].copy_from_slice(&tex_h.to_le_bytes());
        out[40..44].copy_from_slice(&(op.dst_rect[0] as f32).to_le_bytes());
        out[44..48].copy_from_slice(&(op.dst_rect[1] as f32).to_le_bytes());
        out[64..68].copy_from_slice(&op.mode.to_le_bytes());
        out[68..72].copy_from_slice(&op.flags.to_le_bytes());
        out[72..76].copy_from_slice(&op.opacity.to_le_bytes());
        out[76..80].fill(0);
        out[80..84].copy_from_slice(&s2x.to_le_bytes());
        out[84..88].copy_from_slice(&s2y.to_le_bytes());
        out[88..92].copy_from_slice(&tex2_w.to_le_bytes());
        out[92..96].copy_from_slice(&tex2_h.to_le_bytes());
        out[96..100].copy_from_slice(&(op.src3_rect[0] as f32).to_le_bytes());
        out[100..104].copy_from_slice(&(op.src3_rect[1] as f32).to_le_bytes());
        out[104..108].copy_from_slice(&(op.src3_rect[2] as f32).to_le_bytes());
        out[108..112].copy_from_slice(&(op.src3_rect[3] as f32).to_le_bytes());
        out[112..116].copy_from_slice(&(op.src3_w.max(1) as f32).to_le_bytes());
        out[116..120].copy_from_slice(&(op.src3_h.max(1) as f32).to_le_bytes());
        out[120..124].copy_from_slice(&(op.param0 as f32).to_le_bytes());
        out[124..128].copy_from_slice(&(op.param1 as f32).to_le_bytes());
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
        if draw.blend.constant_alpha() {
            flags |= 8;
        }
        if draw.blend.scale_rgb_by_opacity() {
            flags |= 16;
        }
        if draw.blend.force_opaque() {
            flags |= 32;
        }
        if draw.nearest {
            flags |= 64;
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
            let vb = self.vertex_buffer(std::mem::size_of_val(frame.vertices.as_slice()) as u64);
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
            if w > 0 {
                let mut snap = self.layer_snapshot.take();
                let grow = Self::grow_snapshot(
                    &self.device,
                    &self.texture_layout,
                    &self.sampler,
                    &mut snap,
                    w,
                    h,
                );
                self.layer_snapshot = snap;
                grow?;
            }
            if self.bind_cache.len() >= MAX_BIND_CACHE {
                self.bind_cache.clear();
            }
            bind_groups.reserve(frame.draws.len());
            for draw in &frame.draws {
                let key = (draw.texture, draw.mask);
                if draw.needs_snapshot() || !self.bind_cache.contains_key(&key) {
                    let texture_view = self
                        .get_frame_resource(draw.texture)
                        .ok_or("missing texture")?
                        .image
                        .view
                        .clone();
                    let mask_view = if draw.needs_snapshot() {
                        self.layer_snapshot.as_ref().unwrap().view.clone()
                    } else if draw.mask != 0 {
                        self.get_frame_resource(draw.mask)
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
                    if self.bind_cache.len() < MAX_BIND_CACHE {
                        bind_groups.push(group.clone());
                        self.bind_cache.insert(key, group);
                    } else {
                        bind_groups.push(group);
                    }
                    continue;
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
        let mut layer_op_bind_groups = Vec::new();
        let mut layer_op_pipelines = Vec::with_capacity(frame.layer_ops.len());
        if !frame.layer_ops.is_empty() {
            let lub = self.layer_op_uniform_buffer(
                (frame.layer_ops.len() as u64) * UNIFORM_STRIDE,
            );
            let (dst_sw, dst_sh) = frame
                .layer_ops
                .iter()
                .filter(|op| op.needs_dst_snapshot)
                .fold((0u32, 0u32), |(w, h), op| {
                    (w.max(op.dst_rect[2]), h.max(op.dst_rect[3]))
                });
            if dst_sw > 0 {
                let mut snap = self.layer_op_dst_snapshot.take();
                let grow = Self::grow_snapshot(
                    &self.device,
                    &self.texture_layout,
                    &self.sampler,
                    &mut snap,
                    dst_sw,
                    dst_sh,
                );
                self.layer_op_dst_snapshot = snap;
                if grow? {
                    self.layer_op_bind_cache.clear();
                }
            }
            let (src_sw, src_sh) = frame
                .layer_ops
                .iter()
                .filter(|op| op.self_alias_src || op.self_alias_src2)
                .fold((0u32, 0u32), |(w, h), op| {
                    (w.max(op.src_rect[2]), h.max(op.src_rect[3]))
                });
            if src_sw > 0 {
                let mut snap = self.layer_op_src_snapshot.take();
                let grow = Self::grow_snapshot(
                    &self.device,
                    &self.texture_layout,
                    &self.sampler,
                    &mut snap,
                    src_sw,
                    src_sh,
                );
                self.layer_op_src_snapshot = snap;
                if grow? {
                    self.layer_op_bind_cache.clear();
                }
            }
            let src_snap_dims = self
                .layer_op_src_snapshot
                .as_ref()
                .map(|s| [s.texture.width(), s.texture.height()]);
            let mut uniforms = vec![0u8; frame.layer_ops.len() * UNIFORM_STRIDE as usize];
            for (slot, op) in frame.layer_ops.iter().enumerate() {
                let offset = slot * UNIFORM_STRIDE as usize;
                let snap = if op.self_alias_src || op.self_alias_src2 {
                    src_snap_dims
                } else {
                    None
                };
                Self::encode_layer_op_uniform(
                    op,
                    snap,
                    &mut uniforms[offset..offset + LAYER_OP_UNIFORM_SIZE as usize],
                );
            }
            self.queue.write_buffer(&lub, 0, &uniforms);
            if self.layer_op_bind_cache.len() >= MAX_BIND_CACHE {
                self.layer_op_bind_cache.clear();
            }
            layer_op_bind_groups.reserve(frame.layer_ops.len());
            for op in &frame.layer_ops {
                layer_op_pipelines.push(self.layer_op_pipeline(op.blend));
                let src_key = if op.self_alias_src { u64::MAX } else { op.src };
                let src2_key = if op.self_alias_src2 { u64::MAX } else { op.src2 };
                let src3_key = op.src3;
                let key = (src_key, src2_key, op.needs_dst_snapshot, src3_key);
                if !self.layer_op_bind_cache.contains_key(&key) {
                    let src_view = if op.self_alias_src {
                        self.layer_op_src_snapshot.as_ref().unwrap().view.clone()
                    } else if op.src != 0 {
                        self.get_frame_resource(op.src)
                            .ok_or("missing layer op src")?
                            .image
                            .view
                            .clone()
                    } else {
                        self.dummy_mask.view.clone()
                    };
                    let src2_view = if op.self_alias_src2 {
                        self.layer_op_src_snapshot.as_ref().unwrap().view.clone()
                    } else if op.src2 != 0 {
                        self.get_frame_resource(op.src2)
                            .ok_or("missing layer op src2")?
                            .image
                            .view
                            .clone()
                    } else {
                        self.dummy_mask.view.clone()
                    };
                    let dst_view = if op.needs_dst_snapshot {
                        self.layer_op_dst_snapshot.as_ref().unwrap().view.clone()
                    } else {
                        self.dummy_mask.view.clone()
                    };
                    let rule_view = if op.src3 != 0 {
                        self.get_frame_resource(op.src3)
                            .ok_or("missing layer op rule")?
                            .image
                            .view
                            .clone()
                    } else {
                        self.dummy_mask.view.clone()
                    };
                    let group = self.device.create_bind_group(&BindGroupDescriptor {
                        label: Some("TVP layer op draw"),
                        layout: &self.layer_op_layout,
                        entries: &[
                            BindGroupEntry {
                                binding: 0,
                                resource: BindingResource::TextureView(&src_view),
                            },
                            BindGroupEntry {
                                binding: 1,
                                resource: BindingResource::TextureView(&src2_view),
                            },
                            BindGroupEntry {
                                binding: 2,
                                resource: BindingResource::TextureView(&dst_view),
                            },
                            BindGroupEntry {
                                binding: 3,
                                resource: BindingResource::Sampler(&self.sampler),
                            },
                            BindGroupEntry {
                                binding: 4,
                                resource: BindingResource::Buffer(BufferBinding {
                                    buffer: &lub,
                                    offset: 0,
                                    size: NonZeroU64::new(LAYER_OP_UNIFORM_SIZE),
                                }),
                            },
                            BindGroupEntry {
                                binding: 5,
                                resource: BindingResource::TextureView(&rule_view),
                            },
                        ],
                    });
                    if self.layer_op_bind_cache.len() < MAX_BIND_CACHE {
                        layer_op_bind_groups.push(group.clone());
                        self.layer_op_bind_cache.insert(key, group);
                    } else {
                        layer_op_bind_groups.push(group);
                    }
                } else {
                    layer_op_bind_groups.push(self.layer_op_bind_cache[&key].clone());
                }
            }
        }
        let mut i = 0usize;
        while i < frame.cmds.len() {
            match frame.cmds[i] {
                FrameCmd::Clear { target, color } => {
                    let view = self
                        .get_frame_resource(target)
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
                        .get_frame_resource(target)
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
                            .get_frame_resource(target)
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
                        .get_frame_resource(target)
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
                    let target_dims = self
                        .get_frame_resource(target)
                        .ok_or("missing target")?
                        .image
                        .texture
                        .size();
                    let mut active_scissor: Option<[u32; 4]> = None;
                    for k in i..end {
                        let FrameCmd::Draw(draw_index) = frame.cmds[k] else {
                            continue;
                        };
                        let draw = &frame.draws[draw_index];
                        if draw.scissor != active_scissor {
                            let [sx, sy, sw, sh] = draw.scissor.unwrap_or([
                                0,
                                0,
                                target_dims.width,
                                target_dims.height,
                            ]);
                            pass.set_scissor_rect(sx, sy, sw, sh);
                            active_scissor = draw.scissor;
                        }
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
                FrameCmd::LayerOp(slot) => {
                    let target = frame.layer_ops[slot].dst;
                    let first_op = &frame.layer_ops[slot];
                    if first_op.needs_dst_snapshot {
                        let src_tex = &self
                            .get_frame_resource(target)
                            .ok_or("missing target")?
                            .image
                            .texture;
                        let dst_snap = &self.layer_op_dst_snapshot.as_ref().unwrap().texture;
                        encoder.copy_texture_to_texture(
                            TexelCopyTextureInfo {
                                origin: Origin3d {
                                    x: first_op.dst_rect[0],
                                    y: first_op.dst_rect[1],
                                    z: 0,
                                },
                                ..src_tex.as_image_copy()
                            },
                            dst_snap.as_image_copy(),
                            Extent3d {
                                width: first_op.dst_rect[2],
                                height: first_op.dst_rect[3],
                                depth_or_array_layers: 1,
                            },
                        );
                    }
                    if first_op.self_alias_src || first_op.self_alias_src2 {
                        let src_tex = &self
                            .get_frame_resource(target)
                            .ok_or("missing target")?
                            .image
                            .texture;
                        let src_snap = &self.layer_op_src_snapshot.as_ref().unwrap().texture;
                        let copy_rect = if first_op.self_alias_src {
                            first_op.src_rect
                        } else {
                            first_op.src2_rect
                        };
                        encoder.copy_texture_to_texture(
                            TexelCopyTextureInfo {
                                origin: Origin3d {
                                    x: copy_rect[0],
                                    y: copy_rect[1],
                                    z: 0,
                                },
                                ..src_tex.as_image_copy()
                            },
                            src_snap.as_image_copy(),
                            Extent3d {
                                width: copy_rect[2],
                                height: copy_rect[3],
                                depth_or_array_layers: 1,
                            },
                        );
                    }
                    let mut end = i + 1;
                    while end < frame.cmds.len() {
                        match frame.cmds[end] {
                            FrameCmd::LayerOp(next)
                                if frame.layer_ops[next].dst == target
                                    && !frame.layer_ops[next].needs_dst_snapshot
                                    && !frame.layer_ops[next].self_alias_src
                                    && !frame.layer_ops[next].self_alias_src2 =>
                            {
                                end += 1
                            }
                            _ => break,
                        }
                    }
                    let view = self
                        .get_frame_resource(target)
                        .ok_or("missing target")?
                        .image
                        .view
                        .clone();
                    let mut pass = encoder.begin_render_pass(&RenderPassDescriptor {
                        label: Some("TVP layer op pass"),
                        color_attachments: &[Some(RenderPassColorAttachment {
                            view: &view,
                            depth_slice: None,
                            resolve_target: None,
                            ops: Operations {
                                load: LoadOp::Load,
                                store: StoreOp::Store,
                            },
                        })],
                        depth_stencil_attachment: None,
                        timestamp_writes: None,
                        occlusion_query_set: None,
                        multiview_mask: None,
                    });
                    for k in i..end {
                        let FrameCmd::LayerOp(op_index) = frame.cmds[k] else {
                            continue;
                        };
                        pass.set_pipeline(&layer_op_pipelines[op_index]);
                        let dynamic_offset = (op_index as u64 * UNIFORM_STRIDE) as u32;
                        pass.set_bind_group(0, &layer_op_bind_groups[op_index], &[dynamic_offset]);
                        pass.draw(0..4, 0..1);
                    }
                    i = end;
                }
            }
        }
        Ok(())
    }

    pub fn read_target(&mut self, id: u64, dst: &mut [u8], pitch: u32) -> bool {
        self.read_target_impl(id, 0, 0, 0, 0, dst, pitch, true)
    }

    pub fn read_target_top_down(&mut self, id: u64, dst: &mut [u8], pitch: u32) -> bool {
        self.read_target_impl(id, 0, 0, 0, 0, dst, pitch, false)
    }

    pub fn read_target_rect_top_down(
        &mut self,
        id: u64,
        x: u32,
        y: u32,
        width: u32,
        height: u32,
        dst: &mut [u8],
        pitch: u32,
    ) -> bool {
        if width == 0 || height == 0 {
            return false;
        }
        self.read_target_impl(id, x, y, width, height, dst, pitch, false)
    }

    pub fn read_target_pixel(&mut self, id: u64, x: u32, y: u32) -> Option<u32> {
        let res = self.resources.get(&id)?;
        if !res.target || x >= res.width || y >= res.height {
            return None;
        }
        let texture = res.image.texture.clone();
        let frame = std::mem::take(&mut self.frame);
        let mut encoder = self.device.create_command_encoder(&Default::default());
        if self.record_frame(&mut encoder, frame).is_err() {
            self.release_retired();
            self.trim_large_snapshots();
            return None;
        }
        const PIXEL_BYTES: u64 = 256;
        if self
            .readback_buf
            .as_ref()
            .map_or(true, |(_, cap)| *cap < PIXEL_BYTES)
        {
            let buffer = self.device.create_buffer(&BufferDescriptor {
                label: Some("TVP pixel readback"),
                size: PIXEL_BYTES,
                usage: BufferUsages::COPY_DST | BufferUsages::MAP_READ,
                mapped_at_creation: false,
            });
            self.readback_buf = Some((buffer, PIXEL_BYTES));
        }
        let buffer = self.readback_buf.as_ref().unwrap().0.clone();
        encoder.copy_texture_to_buffer(
            TexelCopyTextureInfo {
                texture: &texture,
                mip_level: 0,
                origin: Origin3d { x, y, z: 0 },
                aspect: TextureAspect::All,
            },
            TexelCopyBufferInfo {
                buffer: &buffer,
                layout: TexelCopyBufferLayout {
                    offset: 0,
                    bytes_per_row: Some(READBACK_ALIGN),
                    rows_per_image: Some(1),
                },
            },
            Extent3d {
                width: 1,
                height: 1,
                depth_or_array_layers: 1,
            },
        );
        let submitted = self.queue.submit([encoder.finish()]);
        self.release_retired();
        self.trim_large_snapshots();
        let index = submitted?;
        let slice = buffer.slice(..4);
        let (tx, rx) = std::sync::mpsc::channel();
        slice.map_async(MapMode::Read, move |result| {
            let _ = tx.send(result);
        });
        let polled = self
            .device
            .poll(PollType::Wait {
                submission_index: Some(index),
                timeout: Some(READBACK_POLL_TIMEOUT),
            })
            .is_ok();
        let mapped_ok = polled
            && matches!(
                rx.recv_timeout(READBACK_MAP_TIMEOUT),
                Ok(Ok(()))
            );
        let mut pixel = None;
        if mapped_ok {
            if let Ok(mapped) = slice.get_mapped_range() {
                if mapped.len() >= 4 {
                    pixel = Some(u32::from_le_bytes([
                        mapped[0], mapped[1], mapped[2], mapped[3],
                    ]));
                }
            }
        }
        buffer.unmap();
        if pixel.is_none() {
            self.readback_buf = None;
            let _ = self.device.poll(PollType::Poll);
        }
        pixel
    }

    pub fn copy_target_to_texture(&mut self, target_id: u64, texture_id: u64) -> bool {
        let Some(target_res) = self.resources.get(&target_id) else {
            return false;
        };
        if !target_res.target {
            return false;
        }
        let width = target_res.width;
        let height = target_res.height;
        let target_image = target_res.image.texture.clone();
        let Some(texture_res) = self.resources.get(&texture_id) else {
            return false;
        };
        if texture_res.target || texture_res.width != width || texture_res.height != height {
            return false;
        }
        let texture_image = texture_res.image.texture.clone();
        let frame = std::mem::take(&mut self.frame);
        let mut encoder = self.device.create_command_encoder(&Default::default());
        if self.record_frame(&mut encoder, frame).is_err() {
            self.release_retired();
            self.trim_large_snapshots();
            return false;
        }
        // GPU layer targets and window textures share the same top-down row
        // order, so a single full-texture copy preserves orientation.
        encoder.copy_texture_to_texture(
            target_image.as_image_copy(),
            texture_image.as_image_copy(),
            Extent3d {
                width,
                height,
                depth_or_array_layers: 1,
            },
        );
        let submitted = self.queue.submit([encoder.finish()]);
        self.release_retired();
        self.trim_large_snapshots();
        submitted.is_some()
    }

    fn read_target_impl(
        &mut self,
        id: u64,
        x: u32,
        y: u32,
        width: u32,
        height: u32,
        dst: &mut [u8],
        pitch: u32,
        flip_y: bool,
    ) -> bool {
        let Some(res) = self.resources.get(&id) else {
            return false;
        };
        if !res.target {
            return false;
        }
        let full_width = res.width;
        let full_height = res.height;
        let (width, height) = if width == 0 && height == 0 {
            (full_width, full_height)
        } else {
            (width, height)
        };
        if width == 0
            || height == 0
            || x.checked_add(width).is_none_or(|v| v > full_width)
            || y.checked_add(height).is_none_or(|v| v > full_height)
            || pitch / 4 < width
        {
            return false;
        }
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
            self.trim_large_snapshots();
            return false;
        }
        encoder.copy_texture_to_buffer(
            TexelCopyTextureInfo {
                origin: Origin3d { x, y, z: 0 },
                ..texture.as_image_copy()
            },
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
        self.trim_large_snapshots();
        let Some(index) = submitted else {
            return false;
        };
        let slice = buffer.slice(..size);
        let (tx, rx) = std::sync::mpsc::channel();
        slice.map_async(MapMode::Read, move |result| {
            let _ = tx.send(result);
        });
        let polled = self
            .device
            .poll(PollType::Wait {
                submission_index: Some(index),
                timeout: Some(READBACK_POLL_TIMEOUT),
            })
            .is_ok();
        let mapped_ok = polled
            && matches!(
                rx.recv_timeout(READBACK_MAP_TIMEOUT),
                Ok(Ok(()))
            );
        let mut ok = false;
        if mapped_ok {
            if let Ok(mapped) = slice.get_mapped_range() {
                for row in 0..height as usize {
                    let src_row = if flip_y {
                        height as usize - 1 - row
                    } else {
                        row
                    };
                    let src = src_row * aligned as usize;
                    let dst_offset = row * pitch as usize;
                    dst[dst_offset..dst_offset + width as usize * 4]
                        .copy_from_slice(&mapped[src..src + width as usize * 4]);
                }
                ok = true;
            }
        }
        buffer.unmap();
        if !ok {
            // Never reuse a buffer whose map state is uncertain.
            self.readback_buf = None;
            let _ = self.device.poll(PollType::Poll);
        }
        ok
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
        let polled = self
            .device
            .poll(PollType::Wait {
                submission_index: Some(index),
                timeout: Some(READBACK_POLL_TIMEOUT),
            })
            .is_ok();
        let mapped_ok = polled
            && matches!(
                rx.recv_timeout(READBACK_MAP_TIMEOUT),
                Ok(Ok(()))
            );
        let mut out = None;
        if mapped_ok {
            if let Ok(mapped) = slice.get_mapped_range() {
                let mut bytes = vec![0u8; width as usize * height as usize * 4];
                for y in 0..height as usize {
                    let src = y * aligned as usize;
                    let dst = y * width as usize * 4;
                    bytes[dst..dst + width as usize * 4]
                        .copy_from_slice(&mapped[src..src + width as usize * 4]);
                }
                out = Some(bytes);
            }
        }
        buffer.unmap();
        out
    }

    pub fn draw_layers(
        &mut self,
        format: TextureFormat,
        target: &TextureView,
        layers: &[LayerRef],
    ) -> Result<(), &'static str> {
        // Validation failures must not drop resources retired by the pending
        // frame: its queued commands still reference them until it is flushed.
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
        self.trim_large_snapshots();
        result
    }
}

#[cfg(test)]
mod frame_budget_tests {
    use super::*;

    const QUAD_VERTS: [f32; 16] = [
        -1.0, 1.0, 0.0, 0.0, 1.0, 1.0, 1.0, 0.0, -1.0, -1.0, 0.0, 1.0, 1.0, -1.0, 1.0, 1.0,
    ];
    const QUAD_INDICES: [u16; 6] = [0, 2, 1, 1, 2, 3];

    fn test_renderer() -> Option<(Device, Queue, Renderer)> {
        let instance = Instance::new(InstanceDescriptor {
            backends: Backends::METAL | Backends::VULKAN,
            ..InstanceDescriptor::new_without_display_handle()
        });
        let adapter = pollster::block_on(instance.request_adapter(&Default::default())).ok()?;
        let (device, queue) =
            pollster::block_on(adapter.request_device(&DeviceDescriptor::default())).ok()?;
        let renderer = Renderer::new(&device, &queue);
        Some((device, queue, renderer))
    }

    fn draw<'a>(
        target: u64,
        texture: u64,
        vertices: &'a [f32],
        indices: &'a [u16],
    ) -> MeshDraw<'a> {
        MeshDraw {
            target,
            texture,
            mask: 0,
            flags: 0,
            blend: 30,
            opacity: 0.25,
            modulation: [1.0; 4],
            uniform_color: [0.0; 4],
            vertices,
            indices,
            scissor: None,
        }
    }

    fn assert_overlays(pixels: &[u8], draws: usize) {
        let expected = ((1.0 - 0.75f64.powi(draws as i32)) * 255.0).round() as i32;
        for (i, pixel) in pixels.chunks_exact(4).enumerate() {
            for ch in 0..4 {
                let got = i32::from(pixel[ch]);
                assert!(
                    (got - expected).abs() <= 3,
                    "pixel {i} channel {ch}: got {got} expected {expected}"
                );
            }
        }
    }

    #[test]
    fn mesh_frame_budget_exact_boundaries_accumulation_and_reset() {
        let Some((_device, _queue, mut r)) = test_renderer() else {
            return;
        };
        let tex = r.create_texture(1, 1);
        assert!(r.upload_texture(tex, 0, 0, 1, 1, 4, &[255; 4]));
        let dst = r.create_target(4, 4);
        assert!(r.clear_target(dst, 0));
        assert!(r.flush_and_poll().is_ok());

        let max_per_draw = MAX_VERTICES as usize;
        let budget_vertices = MAX_FRAME_VERTEX_FLOATS / 8;
        assert_eq!(budget_vertices, 8 * max_per_draw);

        let mut max_vertices = vec![0.0f32; max_per_draw * 4];
        max_vertices[..QUAD_VERTS.len()].copy_from_slice(&QUAD_VERTS);
        let near_vertices = &max_vertices[..(max_per_draw - 1) * 4];
        let small_vertices = &max_vertices[..QUAD_VERTS.len()];

        // Near threshold: one vertex below the frame budget must stay in the
        // current frame (no flush, no partial submission).
        for _ in 0..7 {
            assert!(r.draw_mesh(&draw(dst, tex, &max_vertices, &QUAD_INDICES)));
        }
        assert!(r.draw_mesh(&draw(dst, tex, near_vertices, &QUAD_INDICES)));
        assert_eq!(r.frame.vertices.len(), budget_vertices - 1);
        assert_eq!(r.frame.draws.len(), 8);
        assert_eq!(r.frame.cmds.len(), 8);
        assert!(r.vertex_buf.is_none());

        // Exceeding by one draw flushes the exact pending batch, then queues the
        // new draw in a fresh frame. All nine overlays must execute exactly once.
        assert!(r.draw_mesh(&draw(dst, tex, small_vertices, &QUAD_INDICES)));
        assert_eq!(r.frame.vertices.len(), 4);
        assert_eq!(r.frame.draws.len(), 1);
        assert_eq!(r.frame.cmds.len(), 1);
        assert!(r.vertex_buf.is_some());
        let mut pixels = [0u8; 64];
        assert!(r.read_target_top_down(dst, &mut pixels, 16));
        assert_overlays(&pixels, 9);

        // Exact threshold: eight maximum-size draws fill the budget exactly and
        // must not flush until the next draw arrives.
        assert!(r.clear_target(dst, 0));
        assert!(r.flush_and_poll().is_ok());
        for _ in 0..8 {
            assert!(r.draw_mesh(&draw(dst, tex, &max_vertices, &QUAD_INDICES)));
        }
        assert_eq!(r.frame.vertices.len(), budget_vertices);
        assert_eq!(r.frame.draws.len(), 8);
        assert_eq!(r.frame.cmds.len(), 8);
        assert!(r.draw_mesh(&draw(dst, tex, small_vertices, &QUAD_INDICES)));
        assert_eq!(r.frame.vertices.len(), 4);
        assert_eq!(r.frame.draws.len(), 1);
        assert_eq!(r.frame.cmds.len(), 1);
        let mut pixels = [0u8; 64];
        assert!(r.read_target_top_down(dst, &mut pixels, 16));
        assert_overlays(&pixels, 9);

        // Reset: after the frame is retired, eight more maximum draws fit in a
        // fresh budget. Discarding that frame must also reset its accounting.
        assert!(r.clear_target(dst, 0));
        assert!(r.flush_and_poll().is_ok());
        for _ in 0..8 {
            assert!(r.draw_mesh(&draw(dst, tex, &max_vertices, &QUAD_INDICES)));
        }
        assert_eq!(r.frame.draws.len(), 8);
        assert_eq!(r.frame.vertices.len(), budget_vertices);
        r.discard_frame();
        assert_eq!(r.frame.draws.len(), 0);
        assert_eq!(r.frame.vertices.len(), 0);

        assert!(r.draw_mesh(&draw(dst, tex, small_vertices, &QUAD_INDICES)));
        let mut pixels = [0u8; 64];
        assert!(r.read_target_top_down(dst, &mut pixels, 16));
        assert_overlays(&pixels, 1);

        // A rejected oversized draw must return false without mutating the
        // pending frame or causing duplicate/missing work.
        let oversized_vertices = vec![0.0f32; (MAX_VERTICES as usize + 1) * 4];
        assert!(!r.draw_mesh(&draw(dst, tex, &oversized_vertices, &QUAD_INDICES)));
        assert_eq!(r.frame.draws.len(), 0);
        assert_eq!(r.frame.vertices.len(), 0);
        assert!(r.flush_and_poll().is_ok());
        let mut pixels = [0u8; 64];
        assert!(r.read_target_top_down(dst, &mut pixels, 16));
        assert_overlays(&pixels, 1);
    }
}
