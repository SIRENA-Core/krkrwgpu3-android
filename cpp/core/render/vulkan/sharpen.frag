#version 450
layout(location=0) in vec4 tint;
layout(location=1) in vec2 uv;
layout(set=2,binding=0) uniform sampler2D scene;
layout(location=0) out vec4 pixel;

void main() {
    vec2 d = 1.0 / vec2(textureSize(scene, 0));
    vec3 c = texture(scene, uv).rgb;
    vec3 n = texture(scene, uv - vec2(0,d.y)).rgb;
    vec3 s = texture(scene, uv + vec2(0,d.y)).rgb;
    vec3 w = texture(scene, uv - vec2(d.x,0)).rgb;
    vec3 e = texture(scene, uv + vec2(d.x,0)).rgb;
    vec3 lo = min(c, min(min(n,s), min(w,e)));
    vec3 hi = max(c, max(max(n,s), max(w,e)));
    vec3 amp = sqrt(clamp(min(lo, 1.0-hi) / max(hi, vec3(0.0001)), 0.0, 1.0));
    vec3 weight = -amp / 6.5;
    pixel = vec4(clamp((c + weight * (n+s+w+e)) / (1.0 + 4.0 * weight), 0.0, 1.0), 1.0);
}
