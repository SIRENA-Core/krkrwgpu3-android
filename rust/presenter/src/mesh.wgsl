struct Uniforms {
    target_size: vec2<f32>,
    opacity: f32,
    mask_inverted: u32,
    modulation: vec4<f32>,
    uniform_color: vec4<f32>,
    flags: u32,
    pad0: u32,
    pad1: u32,
    pad2: u32,
}

@group(0) @binding(0) var source_texture: texture_2d<f32>;
@group(0) @binding(1) var source_sampler: sampler;
@group(0) @binding(2) var mask_texture: texture_2d<f32>;
@group(0) @binding(3) var<uniform> u: Uniforms;

struct VsOut {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
}

@vertex
fn vs(@location(0) pos: vec2f, @location(1) uv: vec2f) -> VsOut {
    var out: VsOut;
    out.position = vec4f(pos, 0.0, 1.0);
    out.uv = uv;
    return out;
}

@fragment
fn fs(in: VsOut) -> @location(0) vec4f {
    var color = textureSampleLevel(source_texture, source_sampler, in.uv, 0.0);
    if ((u.flags & 1u) != 0u) {
        var mask_value = textureSampleLevel(
            mask_texture, source_sampler, in.position.xy / u.target_size, 0.0).a;
        if (u.mask_inverted != 0u) {
            mask_value = 1.0 - mask_value;
        }
        color = color * mask_value;
    }
    if ((u.flags & 2u) != 0u) {
        color = vec4f(u.uniform_color.rgb, u.uniform_color.a * color.a);
    }
    color = color * u.modulation;
    color.a = color.a * u.opacity;
    if ((u.flags & 4u) != 0u) {
        color = vec4f(color.rgb * color.a, color.a);
    }
    return color;
}
