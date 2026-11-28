// Copies the game image to the window (letterboxing is done with the viewport).
@group(0) @binding(0) var tex: texture_2d<f32>;
@group(0) @binding(1) var smp: sampler;

struct VSOut {
    @builtin(position) pos: vec4f,
    @location(0) uv: vec2f,
};

@vertex
fn vs_main(@builtin(vertex_index) i: u32) -> VSOut {
    // One triangle that covers the viewport.
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VSOut;
    o.pos = vec4f(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2f(p.x, 1.0 - p.y);
    return o;
}

@fragment
fn fs_main(i: VSOut) -> @location(0) vec4f {
    return textureSample(tex, smp, i.uv);
}
