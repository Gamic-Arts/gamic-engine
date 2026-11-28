// Gradient sky on a big sphere around the camera (draw first: MeshRenderer.order = -10).
// globals[1] = zenith color, globals[2] = horizon color.
struct Out {
    @builtin(position) pos: vec4f,
    @location(0) dir: vec3f,
};

@vertex
fn vs_main(v: VertexIn) -> Out {
    let w = world_position(v);
    var o: Out;
    o.pos = clip_position(w);
    o.dir = w.xyz - camera_position();
    return o;
}

@fragment
fn fs_main(i: Out) -> @location(0) vec4f {
    let d = normalize(i.dir);
    let horizon = exp(-abs(d.y) * 3.0);
    return vec4f(mix(globals[1].rgb, globals[2].rgb, horizon), 1.0);
}
