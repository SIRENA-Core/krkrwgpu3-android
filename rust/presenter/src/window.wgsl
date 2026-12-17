struct Vertex {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
    @location(1) @interpolate(flat) mode: u32,
}
@vertex fn vs(@builtin(vertex_index) i: u32, @location(0) rect: vec4f,
              @location(1) mode: u32) -> Vertex {
    let uv = array(vec2f(0,0),vec2f(1,0),vec2f(0,1),vec2f(1,1))[i];
    let pos = rect.xy + uv * rect.zw;
    return Vertex(vec4f(pos * vec2f(2,-2) + vec2f(-1,1), 0, 1), uv, mode);
}
@group(0) @binding(0) var image: texture_2d<f32>;
@group(0) @binding(1) var linear: sampler;
@fragment fn fs(in: Vertex) -> @location(0) vec4f {
    let c = textureSample(image, linear, in.uv);
    switch in.mode {
        case 0u: { return vec4f(c.rgb * c.a, c.a); }
        case 1u: { return c; }
        case 2u: { return vec4f(c.rgb, 1); }
        default: { return vec4f(c.rgb, max(c.r, max(c.g, c.b))); }
    }
}
