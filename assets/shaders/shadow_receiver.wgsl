// A game material that receives the sun's shadows (shadow_at from the material prelude): testbed_material_shadows.
struct Out { @builtin(position) pos: vec4f, @location(0) world: vec3f, @location(1) normal: vec3f, @location(2) @interpolate(flat) instance: u32 };

@vertex fn vs_main(v: VertexIn) -> Out {
    var o: Out;
    let w = world_position(v);
    o.pos = clip_position(w);
    o.world = w.xyz;
    o.normal = world_normal(v);
    o.instance = v.instance;
    return o;
}
@fragment fn fs_main(i: Out) -> @location(0) vec4f {
    let lit = shadow_at(i.world, i.normal);
    return vec4f(instances[i.instance].color.rgb * mix(0.3, 1.0, lit), 1.0);
}
