// Prelude the engine puts in front of a game POST material shader (PostProcess.material).
// The shader defines:  fn post(uv: vec2f) -> vec4f   using input(uv) (the composited image, after
// bloom and sRGB encoding), params[0..4) (PostProcess.params) and globals[0..16).
struct PostParams {
    texel: vec2f,
    pad: vec2f,
    params: array<vec4f, 4>,
};
@group(0) @binding(0) var input_tex: texture_2d<f32>;
@group(0) @binding(1) var input_smp: sampler;
@group(0) @binding(2) var<uniform> pp: PostParams;
@group(1) @binding(0) var<uniform> globals: array<vec4f, 16>;

fn input(uv: vec2f) -> vec4f { return textureSampleLevel(input_tex, input_smp, uv, 0.0); }
fn texel() -> vec2f { return pp.texel; }
fn param(i: u32) -> vec4f { return pp.params[i]; }
