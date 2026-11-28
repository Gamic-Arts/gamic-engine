// World-space effect quads (particles, trails): HDR vertex colors, textured, alpha or additive blend.
@group(0) @binding(0) var<uniform> view_proj: mat4x4f;
@group(1) @binding(0) var tex: texture_2d<f32>;
@group(1) @binding(1) var smp: sampler;

struct VSOut {
    @builtin(position) pos: vec4f,
    @location(0) uv: vec2f,
    @location(1) color: vec4f,
};

@vertex
fn vs_main(@location(0) pos: vec3f, @location(1) uv: vec2f, @location(2) color: vec4f) -> VSOut {
    var o: VSOut;
    o.pos = view_proj * vec4f(pos, 1.0);
    o.uv = uv;
    o.color = color;
    return o;
}

@fragment
fn fs_main(i: VSOut) -> @location(0) vec4f {
    return textureSample(tex, smp, i.uv) * i.color;
}
