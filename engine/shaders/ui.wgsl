// Retained UI geometry (RmlUi documents): premultiplied-alpha vertex colors, per-draw transform.
struct Draw {
    transform: mat4x4f, // screen ortho * element transform
    translation: vec2f,
    pad: vec2f,
};
@group(0) @binding(0) var<uniform> draw: Draw;
@group(1) @binding(0) var tex: texture_2d<f32>;
@group(1) @binding(1) var smp: sampler;

struct VSOut {
    @builtin(position) pos: vec4f,
    @location(0) uv: vec2f,
    @location(1) color: vec4f,
};

@vertex
fn vs_main(@location(0) pos: vec2f, @location(1) color: vec4f, @location(2) uv: vec2f) -> VSOut {
    var o: VSOut;
    o.pos = draw.transform * vec4f(pos + draw.translation, 0.0, 1.0);
    o.uv = uv;
    o.color = color;
    return o;
}

@fragment
fn fs_main(i: VSOut) -> @location(0) vec4f {
    return textureSample(tex, smp, i.uv) * i.color;
}
