// Glowing fresnel shell. Per instance: color, params[0].x brightness, params[0].y pulse phase.
// globals[0].x = time (set by the testbed's render).
struct Out {
    @builtin(position) pos: vec4f,
    @location(0) color: vec3f,
    @location(1) normal: vec3f,
    @location(2) world: vec3f,
};

@vertex
fn vs_main(v: VertexIn) -> Out {
    let inst = instances[v.instance];
    let w = world_position(v);
    let pulse = 0.6 + 0.4 * sin(globals[0].x * 4.0 + inst.params[0].y);
    var o: Out;
    o.pos = clip_position(w);
    o.color = inst.color.rgb * inst.params[0].x * pulse;
    o.normal = world_normal(v);
    o.world = w.xyz;
    return o;
}

@fragment
fn fs_main(i: Out) -> @location(0) vec4f {
    let view = normalize(camera_position() - i.world);
    let fres = pow(1.0 - abs(dot(normalize(i.normal), view)), 2.0);
    return vec4f(i.color * (0.35 + 1.8 * fres), 1.0);
}
