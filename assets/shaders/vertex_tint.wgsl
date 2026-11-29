// Vertex color x MeshRenderer.color, half-Lambert lit: a mesh material that also runs on skinned meshes
// (the engine compiles it over material.wgsl and material_skinned.wgsl; testbed_skinned_material).
struct Out { @builtin(position) pos: vec4f, @location(0) color: vec3f, @location(1) normal: vec3f };

@vertex fn vs_main(v: VertexIn) -> Out {
    var o: Out;
    o.pos = clip_position(world_position(v));
    o.color = v.color.rgb * instances[v.instance].color.rgb;
    o.normal = world_normal(v);
    return o;
}
@fragment fn fs_main(i: Out) -> @location(0) vec4f {
    let l = 0.5 + 0.5 * dot(normalize(i.normal), normalize(vec3f(0.4, 1.0, 0.6)));
    return vec4f(i.color * (0.35 + 0.75 * l), 1.0);
}
