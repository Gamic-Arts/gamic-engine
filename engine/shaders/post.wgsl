// Post-processing: bloom (threshold prefilter, 13-tap downsample chain, tent upsample) and the
// composite that writes the display image (scene + bloom, optional linear -> sRGB encoding).
struct Post {
    texel: vec2f,      // 1 / source size
    threshold: f32,
    knee: f32,
    strength: f32,
    radius: f32,
    srgb: f32,
    snap: f32,  // 1: snap to the palette through lut
};

@group(0) @binding(0) var src: texture_2d<f32>;
@group(0) @binding(1) var bloom: texture_2d<f32>;
@group(0) @binding(2) var smp: sampler;
@group(0) @binding(3) var<uniform> post: Post;
// the palette's nearest colours: 32 slices of 32 x 32 (red across, green down, blue the slice)
@group(0) @binding(4) var lut: texture_2d<f32>;

fn snap_to_palette(c: vec3f) -> vec3f {
    let q = vec3i(round(clamp(c, vec3f(0.0), vec3f(1.0)) * 31.0));
    return textureLoad(lut, vec2i(q.r + q.b * 32, q.g), 0).rgb;
}

struct VSOut {
    @builtin(position) pos: vec4f,
    @location(0) uv: vec2f,
};

@vertex
fn vs_main(@builtin(vertex_index) i: u32) -> VSOut {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VSOut;
    o.pos = vec4f(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2f(p.x, 1.0 - p.y);
    return o;
}

fn tap(uv: vec2f) -> vec3f { return textureSampleLevel(src, smp, uv, 0.0).rgb; }

// 13-tap "Call of Duty" downsample (box-filtered quads, weighted).
fn down13(uv: vec2f) -> vec3f {
    let t = post.texel;
    let a = tap(uv + t * vec2f(-2.0, -2.0)); let b = tap(uv + t * vec2f(0.0, -2.0)); let c = tap(uv + t * vec2f(2.0, -2.0));
    let d = tap(uv + t * vec2f(-2.0, 0.0));  let e = tap(uv);                         let f = tap(uv + t * vec2f(2.0, 0.0));
    let g = tap(uv + t * vec2f(-2.0, 2.0));  let h = tap(uv + t * vec2f(0.0, 2.0));  let i = tap(uv + t * vec2f(2.0, 2.0));
    let j = tap(uv + t * vec2f(-1.0, -1.0)); let k = tap(uv + t * vec2f(1.0, -1.0));
    let l = tap(uv + t * vec2f(-1.0, 1.0));  let m = tap(uv + t * vec2f(1.0, 1.0));
    return e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 + (j + k + l + m) * 0.125;
}

@fragment
fn fs_prefilter(i: VSOut) -> @location(0) vec4f {
    let c = down13(i.uv);
    let br = dot(c, vec3f(0.2126, 0.7152, 0.0722)); // luminance, like three.js UnrealBloomPass
    let soft = clamp(br - post.threshold + post.knee, 0.0, 2.0 * post.knee);
    let contrib = max(soft * soft / (4.0 * post.knee + 1e-5), br - post.threshold) / max(br, 1e-5);
    return vec4f(c * max(contrib, 0.0), 1.0);
}

@fragment
fn fs_downsample(i: VSOut) -> @location(0) vec4f {
    return vec4f(down13(i.uv), 1.0);
}

// 3x3 tent upsample of the smaller mip, added onto the bigger one (additive blend).
@fragment
fn fs_upsample(i: VSOut) -> @location(0) vec4f {
    let t = post.texel * post.radius;
    var c = tap(i.uv) * 4.0;
    c += (tap(i.uv + vec2f(-t.x, 0.0)) + tap(i.uv + vec2f(t.x, 0.0)) + tap(i.uv + vec2f(0.0, -t.y)) + tap(i.uv + vec2f(0.0, t.y))) * 2.0;
    c += tap(i.uv + vec2f(-t.x, -t.y)) + tap(i.uv + vec2f(t.x, -t.y)) + tap(i.uv + vec2f(-t.x, t.y)) + tap(i.uv + vec2f(t.x, t.y));
    return vec4f(c / 16.0, 1.0);
}

fn to_srgb(c: vec3f) -> vec3f {
    let x = clamp(c, vec3f(0.0), vec3f(1.0));
    return select(1.055 * pow(x, vec3f(1.0 / 2.4)) - 0.055, x * 12.92, x <= vec3f(0.0031308));
}

@fragment
fn fs_composite(i: VSOut) -> @location(0) vec4f {
    var c = textureSampleLevel(src, smp, i.uv, 0.0).rgb;
    if (post.strength > 0.0) {
        // The mip chain sums 5 levels; 0.6 scales it so `strength` matches UnrealBloomPass (radius 0.25).
        c += textureSampleLevel(bloom, smp, i.uv, 0.0).rgb * (post.strength * 0.6);
    }
    if (post.srgb > 0.5) {
        c = to_srgb(c);
    }
    if (post.snap > 0.5) {
        c = snap_to_palette(c);
    }
    return vec4f(c, 1.0);
}
