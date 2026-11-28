// Post shader: chromatic aberration + vignette. param(0).x = aberration strength, .y = vignette.
fn post(uv: vec2f) -> vec4f {
    let c = uv - 0.5;
    let off = c * param(0).x * (1.0 + dot(c, c) * 4.0);
    let rgb = vec3f(input(uv + off).r, input(uv).g, input(uv - off).b);
    return vec4f(rgb * (1.0 - dot(c, c) * param(0).y), 1.0);
}
