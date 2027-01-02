struct Uniforms {
    target_size: vec2<f32>,
    opacity: f32,
    mask_inverted: u32,
    modulation: vec4<f32>,
    uniform_color: vec4<f32>,
    flags: u32,
    layer_code: u32,
    alpha_threshold: f32,
    pad2: u32,
}

@group(0) @binding(0) var source_texture: texture_2d<f32>;
@group(0) @binding(1) var source_sampler: sampler;
@group(0) @binding(2) var mask_texture: texture_2d<f32>;
@group(0) @binding(3) var<uniform> u: Uniforms;

struct VsOut {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
    @location(1) @interpolate(flat) uv_bounds: vec4f,
}

@vertex
fn vs(@location(0) pos: vec2f, @location(1) uv: vec2f, @location(2) bounds: vec4f) -> VsOut {
    var out: VsOut;
    out.position = vec4f(pos, 0.0, 1.0);
    out.uv = uv;
    out.uv_bounds = bounds;
    return out;
}

// Match TVPSoftwareRenderBackend::LayerBlendPixel, including signed floor
// for negative interpolation deltas and the 256 denominator.
fn layer(in: VsOut) -> vec4f {
    let extent = vec2f(textureDimensions(source_texture)) - 1.0;
    let xy = vec2i(floor(clamp(in.uv, vec2f(0), vec2f(1)) * extent + 0.5));
    let src = textureLoad(source_texture, xy, 0);
    switch u.layer_code {
        case 100u: { return src; }
        case 107u: { return u.uniform_color; }
        case 109u: { return vec4f(src.rgb, 1.0); }
        default: {}
    }
    let dst = textureLoad(mask_texture, vec2i(in.position.xy), 0);
    let s = round(src * 255.0);
    let d = round(dst * 255.0);
    let op = floor(clamp(u.opacity, 0.0, 1.0) * 255.0 + 0.5);
    let scaled = 255.0 - floor((255.0 - s.rgb) * op / 256.0);
    switch u.layer_code {
        case 101u, 102u: {
            let a = select(op, floor(s.a * op / 256.0), u.layer_code == 101u);
            return (d + floor((s - d) * a / 256.0)) / 255.0;
        }
        case 103u: { return vec4f(d.rgb + floor(s.rgb * op / 256.0), d.a) / 255.0; }
        case 104u: { return (d - vec4f(scaled, s.a)) / 255.0; }
        case 105u, 106u: {
            return vec4f(floor(d.rgb * scaled / 256.0), select(0.0, d.a, u.layer_code == 106u)) / 255.0;
        }
        case 108u: { return vec4f(src.rgb, dst.a); }
        default: { return vec4f(dst.rgb, src.a); }
    }
}

@fragment
fn fs(in: VsOut) -> @location(0) vec4f {
    if (u.layer_code >= 100u && u.layer_code <= 110u) { return layer(in); }
    // Clamp after interpolation to preserve subpixel placement and interior gradients.
    let uv = clamp(in.uv, in.uv_bounds.xy, in.uv_bounds.zw);
    var color: vec4f;
    if ((u.flags & 64u) != 0u) {
        let dimensions = vec2i(textureDimensions(source_texture));
        let max_texel = dimensions - vec2i(1);
        let texel = clamp(vec2i(floor(uv * vec2f(max_texel) + 0.5)),
                          vec2i(0), max_texel);
        color = textureLoad(source_texture, texel, 0);
    } else {
        color = textureSampleLevel(source_texture, source_sampler, uv, 0.0);
    }
    // Reference alpha test uses texel.a * modulation.a * opacity only (mask
    // coverage multiplies the source color and uniform_color is not part of the
    // threshold input).
    let source_alpha = color.a;
    if ((u.flags & 1u) != 0u) {
        // Layer targets and GPU-drawn masks share the same top-down row order;
        // normalize by target size so differently-sized masks still scale.
        let mask_uv = in.position.xy / u.target_size;
        var mask_value = textureSampleLevel(mask_texture, source_sampler, mask_uv, 0.0).a;
        if (u.mask_inverted != 0u) {
            mask_value = 1.0 - mask_value;
        }
        color = color * mask_value;
    }
    if ((u.flags & 2u) != 0u) {
        color = vec4f(u.uniform_color.rgb, u.uniform_color.a * color.a);
    }
    color = color * u.modulation;
    // Alpha test follows the modulated source alpha (including opacity), before
    // constant-alpha / force-opaque blend flags rewrite color.a.
    let test_alpha = source_alpha * u.modulation.a * u.opacity;
    if ((u.flags & 8u) != 0u) {
        color.a = 1.0;
    }
    if ((u.flags & 16u) != 0u) {
        color = vec4f(color.rgb * u.opacity, color.a);
    }
    color.a = color.a * u.opacity;
    if ((u.flags & 32u) != 0u) {
        color.a = 1.0;
    }
    if ((u.flags & 4u) != 0u) {
        color = vec4f(color.rgb * color.a, color.a);
    }
    if (u.alpha_threshold > 0.0 && test_alpha < u.alpha_threshold) {
        discard;
    }
    // Motion PsAdd/PsSub read the destination snapshot through mask_texture
    // (the C++ side rejects mask + PsAdd/PsSub combinations).
    if (u.layer_code == 200u || u.layer_code == 201u) {
        let d = textureLoad(mask_texture, vec2i(in.position.xy), 0);
        var blended = clamp(color.rgb + d.rgb, vec3f(0.0), vec3f(1.0));
        if (u.layer_code == 201u) {
            blended = clamp(d.rgb + color.rgb - vec3f(1.0), vec3f(0.0), vec3f(1.0));
        }
        return vec4f(mix(d.rgb, blended, color.a), d.a);
    }
    if (u.layer_code == 202u) {
        // PsMulBlend_color: s.rgb *= s.a; s.rgb += 1.0 - s.a;
        color = vec4f(color.rgb * color.a + vec3f(1.0 - color.a), color.a);
    } else if (u.layer_code == 203u) {
        // PsScreenBlend_color: s.rgb *= s.a;
        color = vec4f(color.rgb * color.a, color.a);
    }
    if (u.layer_code == 204u || u.layer_code == 205u) {
        // AlphaBlend_d / ConstAlphaBlend_d: straight-alpha over on dst snapshot.
        let d = textureLoad(mask_texture, vec2i(in.position.xy), 0);
        let sa = color.a;
        let oa = sa + d.a * (1.0 - sa);
        let rgb = select(
            color.rgb,
            (color.rgb * sa + d.rgb * d.a * (1.0 - sa)) / oa,
            oa > 0.0,
        );
        return vec4f(rgb, oa);
    }
    return color;
}
