// GPU 2D layer composition shader (R6C) for top-down RGBA8 targets.
// Fast-path modes use hardware blending with zero destination snapshot copy;
// complex modes read the dirty-rect destination snapshot bound at binding 2.

struct LayerOpUniforms {
    // Normalized device coords of destination rectangle: (x0, y0, x1, y1).
    dst_rect_norm: vec4<f32>,
    // Primary source rectangle in pixels: (x, y, w, h).
    src_rect_px: vec4<f32>,
    // Primary source texture dimensions in pixels.
    src_size: vec2<f32>,
    // Destination rectangle top-left in pixels (for indexing dirty-rect dst_tex).
    dst_origin: vec2<f32>,
    // Constant color in RGBA [0, 1].
    fill_color: vec4<f32>,
    mode: u32,
    // bit0: linear filtering (stretch)
    flags: u32,
    opacity: f32,
    pad: u32,
    // Secondary source origin and texture dimensions (for 2-source SD modes).
    src2_origin: vec2<f32>,
    src2_size: vec2<f32>,
    // Universal transition rule rect (x, y, w, h), rule texture size, phase/vague.
    src3_rect_px: vec4<f32>,
    src3_size: vec2<f32>,
    phase: f32,
    vague: f32,
}

@group(0) @binding(0) var src_tex: texture_2d<f32>;
@group(0) @binding(1) var src2_tex: texture_2d<f32>;
@group(0) @binding(2) var dst_tex: texture_2d<f32>;
@group(0) @binding(3) var lin_sampler: sampler;
@group(0) @binding(4) var<uniform> u: LayerOpUniforms;
@group(0) @binding(5) var rule_tex: texture_2d<f32>;

struct VsOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs(@builtin(vertex_index) vid: u32) -> VsOut {
    let corners = array<vec2<f32>, 4>(
        vec2<f32>(0.0, 0.0),
        vec2<f32>(1.0, 0.0),
        vec2<f32>(0.0, 1.0),
        vec2<f32>(1.0, 1.0),
    );
    let uv = corners[vid];
    let pos = vec2<f32>(
        mix(u.dst_rect_norm.x, u.dst_rect_norm.z, uv.x),
        mix(u.dst_rect_norm.y, u.dst_rect_norm.w, uv.y),
    );
    var out: VsOut;
    out.position = vec4<f32>(pos, 0.0, 1.0);
    out.uv = uv;
    return out;
}

fn sample_tex(
    tex: texture_2d<f32>,
    rect_origin: vec2<f32>,
    rect_size: vec2<f32>,
    tex_size: vec2<f32>,
    uv: vec2<f32>,
) -> vec4<f32> {
    if ((u.flags & 1u) != 0u) {
        let min_px = rect_origin + vec2<f32>(0.5, 0.5);
        let max_px = rect_origin + rect_size - vec2<f32>(0.5, 0.5);
        let clamped_px = clamp(rect_origin + uv * rect_size, min_px, max(min_px, max_px));
        let tex_uv = clamped_px / tex_size;
        return textureSampleLevel(tex, lin_sampler, tex_uv, 0.0);
    }
    let min_xy = max(vec2<i32>(0, 0), vec2<i32>(rect_origin));
    let tex_max = vec2<i32>(textureDimensions(tex)) - vec2<i32>(1, 1);
    let rect_max = vec2<i32>(rect_origin + rect_size) - vec2<i32>(1, 1);
    let max_xy = max(min_xy, min(tex_max, rect_max));
    let px_f = floor(rect_origin + uv * rect_size);
    let xy = clamp(vec2<i32>(px_f), min_xy, max_xy);
    return textureLoad(tex, xy, 0);
}

fn load_dst(pos: vec2<f32>) -> vec4<f32> {
    let max_xy = vec2<i32>(textureDimensions(dst_tex)) - vec2<i32>(1, 1);
    let xy = clamp(vec2<i32>(floor(pos)) - vec2<i32>(u.dst_origin), vec2<i32>(0, 0), max_xy);
    return textureLoad(dst_tex, xy, 0);
}

fn color_dodge_ch(d: f32, s: f32) -> f32 {
    if (s >= 1.0 - (0.5 / 255.0)) {
        return 1.0;
    }
    return min(1.0, d / (1.0 - s));
}

fn color_burn_ch(d: f32, s: f32) -> f32 {
    if (s <= (0.5 / 255.0)) {
        return 0.0;
    }
    return 1.0 - min(1.0, (1.0 - d) / s);
}

fn soft_light_ch(d: f32, s: f32) -> f32 {
    if (d <= 0.0) {
        return 0.0;
    }
    if (s >= (128.0 / 255.0)) {
        return pow(d, (128.0 / 255.0) / s);
    }
    return pow(d, 2.0 * (1.0 - s));
}

fn univ_phase() -> i32 {
    return i32(clamp(floor(u.phase + 0.5), -100000.0, 100000.0));
}

fn univ_vague() -> i32 {
    return i32(clamp(floor(u.vague + 0.5), 0.0, 100000.0));
}

fn univ_opa(ri: i32) -> i32 {
    let phase = univ_phase();
    let vague = univ_vague();
    let low = phase - vague;
    if (ri < low) {
        return 255;
    }
    if (ri >= phase) {
        return 0;
    }
    if (vague <= 0) {
        return 0;
    }
    let tmp = 255 - ((ri - low) * 255) / vague;
    return clamp(tmp, 0, 255);
}

fn univ_blend(mode: u32, s1: vec4<f32>, s2: vec4<f32>, in: VsOut) -> vec4<f32> {
    let rule = clamp(sample_tex(rule_tex, u.src3_rect_px.xy, u.src3_rect_px.zw,
                                u.src3_size, in.uv).r, 0.0, 1.0);
    let ri = i32(clamp(floor(rule * 255.0 + 0.5), 0.0, 255.0));
    let phase = univ_phase();
    let vague = univ_vague();
    if (vague < 512) {
        if (ri >= phase) {
            return s1;
        }
        if (ri < phase - vague) {
            return s2;
        }
    }
    let opa = univ_opa(ri);
    let f = f32(opa) / 256.0;
    if (mode == 47u) {
        // TVPUnivTransBlend: blends RGB only; alpha bits are left zero.
        return vec4<f32>(s1.rgb + (s2.rgb - s1.rgb) * f, 0.0);
    }
    if (mode == 46u) {
        // TVPBlendARGB: per-channel (s2 - s1) * opa >> 8.
        return s1 + (s2 - s1) * f;
    }
    // 45u: TVPUnivTransBlend_d (alpha-aware mixing table).
    let a1 = i32(clamp(floor(s1.a * 255.0 + 0.5), 0.0, 255.0));
    let a2 = i32(clamp(floor(s2.a * 255.0 + 0.5), 0.0, 255.0));
    let bb = (a2 * opa) >> 8;
    let aa = (a1 * (256 - opa)) >> 8;
    var alpha = 255;
    if (aa != 0) {
        let at = f32(aa) / 255.0;
        let bt = f32(bb) / 255.0;
        var c = bt / at;
        c = c / (1.0 - bt + c);
        alpha = i32(clamp(floor(c * 255.0), 0.0, 255.0));
    }
    let rgb = s1.rgb + (s2.rgb - s1.rgb) * (f32(alpha) / 256.0);
    var out_a: f32;
    if (vague < 512) {
        // Switch path uses TVPNegativeMulTable for alpha.
        let neg = floor(f32(255 - aa) * f32(255 - bb) / 255.0);
        out_a = (255.0 - neg) / 255.0;
    } else {
        // Table path keeps a linear blend of the source alphas.
        let lin = floor((f32(a1) * f32(256 - opa) + f32(a2) * f32(opa)) / 256.0);
        out_a = lin / 255.0;
    }
    return vec4<f32>(rgb, out_a);
}

@fragment
fn fs(in: VsOut) -> @location(0) vec4<f32> {
    let o = clamp(u.opacity, 0.0, 1.0);
    // Fill / opacity-only modes (no source sample needed)
    switch u.mode {
        case 4u: { return u.fill_color; } // FillARGB
        case 5u: { return vec4<f32>(u.fill_color.rgb, 1.0); } // FillColor (ColorWrites::COLOR)
        case 6u: { return vec4<f32>(0.0, 0.0, 0.0, u.fill_color.a); } // FillMask (ColorWrites::ALPHA)
        case 7u: { return vec4<f32>(0.0, 0.0, 0.0, 1.0 - o); } // RemoveConstOpacity (dst.a * (1 - o))
        case 10u: { return vec4<f32>(u.fill_color.rgb, o); } // ConstColorAlphaBlend (hw alpha blend, COLOR)
        case 15u: { return vec4<f32>(u.fill_color.rgb * o, o); } // ConstColorAlphaBlend_a (hw premul, ALL)
        case 22u: { // ConstColorAlphaBlend_d (Porter-Duff over with opaque fill color)
            let d = load_dst(in.position.xy);
            let oa = o + d.a * (1.0 - o);
            let rgb = select(u.fill_color.rgb, (u.fill_color.rgb * o + d.rgb * d.a * (1.0 - o)) / oa, oa > 0.0);
            return vec4<f32>(rgb, oa);
        }
        default: {}
    }

    let s = sample_tex(src_tex, u.src_rect_px.xy, u.src_rect_px.zw, u.src_size, in.uv);
    if (u.mode >= 45u && u.mode <= 47u) {
        let s2 = sample_tex(src2_tex, u.src2_origin, u.src_rect_px.zw, u.src2_size, in.uv);
        return univ_blend(u.mode, s, s2, in);
    }

    // Hardware-blended fast paths (zero dst snapshot copy)
    switch u.mode {
        case 0u: { return s; } // Copy
        case 1u: { return vec4<f32>(s.rgb, 1.0); } // CopyOpaqueImage
        case 2u: { return vec4<f32>(s.rgb, 1.0); } // CopyColor (ColorWrites::COLOR)
        case 3u: { return vec4<f32>(0.0, 0.0, 0.0, s.a); } // CopyMask (ColorWrites::ALPHA)
        case 8u: { return vec4<f32>(s.rgb, s.a * o); } // AlphaBlend / PsAlphaBlend (hw SrcAlpha/1-SrcAlpha, COLOR)
        case 9u: { return s * o; } // AdditiveAlphaBlend HDA (hw One/1-SrcAlpha, COLOR)
        case 11u: { return vec4<f32>(s.rgb, o); } // ConstAlphaBlend_HDA (hw SrcAlpha/1-SrcAlpha, COLOR)
        case 12u: { // ConstAlphaBlend_SD (2-source mix, no dst read)
            let s2 = sample_tex(src2_tex, u.src2_origin, u.src_rect_px.zw, u.src2_size, in.uv);
            return vec4<f32>(mix(s.rgb, s2.rgb, o), 0.0);
        }
        case 13u: { return vec4<f32>(s.rgb, o); } // AddBlend (hw SrcAlpha/One, COLOR -> d + s*o)
        case 16u: { return vec4<f32>(s.rgb, o); } // ConstAlphaBlend non-HDA (hw SrcAlpha/1-SrcAlpha, alpha->0)
        case 17u: { // AlphaBlend_a (straight src -> premul over dst, hw One/1-SrcAlpha, ALL)
            let a = s.a * o;
            return vec4<f32>(s.rgb * a, a);
        }
        case 18u: { return s * o; } // AdditiveAlphaBlend_a (hw One/1-SrcAlpha, ALL)
        case 19u: { return vec4<f32>(s.rgb, o); } // ConstAlphaBlend_a (matches const_alpha_blend_a_functor)
        case 28u: { // ConstAlphaBlend_SD_a (2-source RGBA linear mix)
            let s2 = sample_tex(src2_tex, u.src2_origin, u.src_rect_px.zw, u.src2_size, in.uv);
            return mix(s, s2, o);
        }
        case 29u: { // ConstAlphaBlend_SD_d (matches TVPConstAlphaBlend_SD_d_c / TVPOpacityOnOpacityTable)
            let s2 = sample_tex(src2_tex, u.src2_origin, u.src_rect_px.zw, u.src2_size, in.uv);
            let opa_i = floor(o * 255.0 + 0.5);
            let opa_adj = select(opa_i, opa_i + 1.0, opa_i > 127.0);
            let iopa = 256.0 - opa_adj;
            let a1 = floor(floor(s.a * 255.0 + 0.5) * iopa / 256.0) / 255.0;
            let a2 = floor(floor(s2.a * 255.0 + 0.5) * opa_adj / 256.0) / 255.0;
            let denom = a1 * (1.0 - a2) + a2;
            let alpha = select(1.0, a2 / denom, a1 > 0.0);
            let rgb = mix(s.rgb, s2.rgb, alpha);
            let oa = mix(s.a, s2.a, o);
            return vec4<f32>(rgb, oa);
        }
        case 40u: { // MulBlend (hw Zero/Src, COLOR -> d * (1 - o + o*s))
            return vec4<f32>(vec3<f32>(1.0 - o) + s.rgb * o, 1.0);
        }
        case 41u: { // PsMulBlend (hw Zero/Src, COLOR -> d * (1 - a + a*s))
            let a = s.a * o;
            return vec4<f32>(vec3<f32>(1.0 - a) + s.rgb * a, 1.0);
        }
        case 42u: { // ScreenBlend (hw OneMinusDst/One, COLOR -> d + (s*o)*(1-d))
            return vec4<f32>(s.rgb * o, 1.0);
        }
        case 43u: { // PsScreenBlend (hw OneMinusDst/One, COLOR -> d + (s*s.a*o)*(1-d))
            return vec4<f32>(s.rgb * (s.a * o), 1.0);
        }
        default: {}
    }

    // Dst-snapshot modes (dirty-rect snapshot bound at dst_tex)
    let d = load_dst(in.position.xy);
    let sa = s.a * o;
    switch u.mode {
        case 14u: { // PsAddBlend (saturate before opacity mix)
            let b = min(vec3<f32>(1.0), d.rgb + s.rgb);
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        case 20u: { // AlphaBlend_d (matches TVPOpacityOnOpacityTable with (s.a * opa) >> 8)
            let opa_i = floor(o * 255.0 + 0.5);
            let sa_i = floor(s.a * 255.0 + 0.5);
            let sa_eff = select(floor(sa_i * opa_i / 256.0) / 255.0, s.a, opa_i >= 255.0);
            let oa = sa_eff + d.a * (1.0 - sa_eff);
            let rgb = select(s.rgb, (s.rgb * sa_eff + d.rgb * d.a * (1.0 - sa_eff)) / oa, oa > 0.0);
            return vec4<f32>(rgb, oa);
        }
        case 21u: { // ConstAlphaBlend_d (opaque src with opacity o over dst)
            let oa = o + d.a * (1.0 - o);
            let rgb = select(s.rgb, (s.rgb * o + d.rgb * d.a * (1.0 - o)) / oa, oa > 0.0);
            return vec4<f32>(rgb, oa);
        }
        case 23u: { // SubBlend (d - (1 - s) * o)
            return vec4<f32>(max(vec3<f32>(0.0), d.rgb - (vec3<f32>(1.0) - s.rgb) * o), d.a);
        }
        case 24u: { // PsSubBlend
            let b = max(vec3<f32>(0.0), d.rgb + s.rgb - vec3<f32>(1.0));
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        case 25u: { // ColorDodgeBlend (matches TVPColorDodgeBlend / TVPRecipTable256)
            let opa_i = floor(o * 255.0 + 0.5);
            let sc = select(
                floor(floor(s.rgb * 255.0 + 0.5) * opa_i / 256.0) / 255.0,
                s.rgb,
                opa_i >= 255.0,
            );
            let b = vec3<f32>(
                select(color_dodge_ch(d.r, sc.r), 0.0, d.r <= (0.5 / 255.0)),
                select(color_dodge_ch(d.g, sc.g), 0.0, d.g <= (0.5 / 255.0)),
                select(color_dodge_ch(d.b, sc.b), 0.0, d.b <= (0.5 / 255.0)),
            );
            return vec4<f32>(b, d.a);
        }
        case 26u: { // PsColorDodgeBlend (dodge, then mix by sa)
            let b = vec3<f32>(
                color_dodge_ch(d.r, s.r),
                color_dodge_ch(d.g, s.g),
                color_dodge_ch(d.b, s.b),
            );
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        case 27u: { // PsColorDodge5Blend (matches ps_color_dodge5_blend_func >> 8 fade)
            let opa_i = floor(o * 255.0 + 0.5);
            let sa_i = floor(s.a * 255.0 + 0.5);
            let a_i = select(floor(sa_i * opa_i / 256.0), sa_i, opa_i >= 255.0);
            let sc = floor(floor(s.rgb * 255.0 + 0.5) * a_i / 256.0) / 255.0;
            let b = vec3<f32>(
                color_dodge_ch(d.r, sc.r),
                color_dodge_ch(d.g, sc.g),
                color_dodge_ch(d.b, sc.b),
            );
            return vec4<f32>(b, d.a);
        }
        case 30u: { // DarkenBlend
            return vec4<f32>(mix(d.rgb, min(d.rgb, s.rgb), o), d.a);
        }
        case 31u: { // PsDarkenBlend
            return vec4<f32>(mix(d.rgb, min(d.rgb, s.rgb), sa), d.a);
        }
        case 32u: { // LightenBlend
            return vec4<f32>(mix(d.rgb, max(d.rgb, s.rgb), o), d.a);
        }
        case 33u: { // PsLightenBlend
            return vec4<f32>(mix(d.rgb, max(d.rgb, s.rgb), sa), d.a);
        }
        case 34u: { // PsOverlayBlend
            let b = mix(
                2.0 * d.rgb * s.rgb,
                vec3<f32>(1.0) - 2.0 * (vec3<f32>(1.0) - d.rgb) * (vec3<f32>(1.0) - s.rgb),
                step(vec3<f32>(0.5), d.rgb),
            );
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        case 35u: { // PsHardLightBlend
            let b = mix(
                2.0 * d.rgb * s.rgb,
                vec3<f32>(1.0) - 2.0 * (vec3<f32>(1.0) - d.rgb) * (vec3<f32>(1.0) - s.rgb),
                step(vec3<f32>(0.5), s.rgb),
            );
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        case 36u: { // PsSoftLightBlend (Kirikiri ps_soft_light_table power curve)
            let b = vec3<f32>(
                soft_light_ch(d.r, s.r),
                soft_light_ch(d.g, s.g),
                soft_light_ch(d.b, s.b),
            );
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        case 37u: { // PsColorBurnBlend
            let b = vec3<f32>(
                color_burn_ch(d.r, s.r),
                color_burn_ch(d.g, s.g),
                color_burn_ch(d.b, s.b),
            );
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        case 38u: { // PsDiffBlend
            let b = abs(d.rgb - s.rgb);
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        case 39u: { // PsDiff5Blend (fade s by sa, then abs diff without outer mix)
            return vec4<f32>(abs(d.rgb - s.rgb * sa), d.a);
        }
        case 44u: { // PsExclusionBlend
            let b = d.rgb + s.rgb - 2.0 * d.rgb * s.rgb;
            return vec4<f32>(mix(d.rgb, b, sa), d.a);
        }
        default: { return d; }
    }
}
