// Lit meshes: directional light + hemispheric ambient + 3x3 PCF shadow map + exp^2 distance fog.
// Define SKINNED before including to get the GPU-skinned variant (see mesh_skinned.hlsl).
// Vertex uniforms (space1): b0 frame, b1 object, b2 joints (skinned).
// Fragment (space2/space3): t0/s0 albedo, t1/s1 shadow map (comparison), b0 frame, b1 object.
cbuffer FrameVS : register(b0, space1) { float4x4 view_proj; float4x4 light_view_proj; };
cbuffer ObjectVS : register(b1, space1) { float4x4 model; float4x4 normal_matrix; };
#ifdef SKINNED
cbuffer Joints : register(b2, space1) { float4x4 joints[64]; };
#endif

struct VSIn {
    float3 pos    : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv     : TEXCOORD2;
#ifdef SKINNED
    uint4  joint_ids : TEXCOORD3;
    float4 weights   : TEXCOORD4;
#endif
};
struct VSOut {
    float4 pos       : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal    : TEXCOORD1;
    float2 uv        : TEXCOORD2;
    float4 light_pos : TEXCOORD3;
};

VSOut vs_main(VSIn i) {
    float4 p = float4(i.pos, 1.0);
    float4 n = float4(i.normal, 0.0);
#ifdef SKINNED
    float4x4 skin = joints[i.joint_ids.x] * i.weights.x + joints[i.joint_ids.y] * i.weights.y +
                    joints[i.joint_ids.z] * i.weights.z + joints[i.joint_ids.w] * i.weights.w;
    p = mul(skin, p);
    n = mul(skin, n);
#endif
    VSOut o;
    float4 world = mul(model, p);
    o.world_pos = world.xyz;
    o.pos = mul(view_proj, world);
    o.normal = normalize(mul(normal_matrix, n).xyz);
    o.uv = i.uv;
    o.light_pos = mul(light_view_proj, world);
    return o;
}

cbuffer FrameFS : register(b0, space3) {
    float4 light_dir;   // xyz: direction the light travels
    float4 light_color; // rgb * intensity
    float4 ambient;
    float4 camera_pos;
    float4 fog_color;   // rgb, a = density
    float4 params;      // x: shadows enabled, y: shadow texel size
};
cbuffer ObjectFS : register(b1, space3) { float4 color; float4 extra; }; // extra.x = emissive

Texture2D<float4> Albedo : register(t0, space2);
SamplerState AlbedoSmp : register(s0, space2);
Texture2D<float> ShadowMap : register(t1, space2);
SamplerComparisonState ShadowSmp : register(s1, space2);

float shadow_factor(float4 light_pos, float texel, float ndl) {
    float3 p = light_pos.xyz / light_pos.w;
    float2 uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || p.z > 1.0) return 1.0;
    float bias = max(0.0025 * (1.0 - ndl), 0.0006);
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            sum += ShadowMap.SampleCmpLevelZero(ShadowSmp, uv + float2(x, y) * texel, p.z - bias);
    return sum / 9.0;
}

float4 fs_main(VSOut i) : SV_Target0 {
    float4 base = Albedo.Sample(AlbedoSmp, i.uv) * color;
    float3 n = normalize(i.normal);
    float3 l = normalize(-light_dir.xyz);
    float ndl = max(dot(n, l), 0.0);
    float lit = params.x > 0.5 ? shadow_factor(i.light_pos, params.y, ndl) : 1.0;

    float3 v = normalize(camera_pos.xyz - i.world_pos);
    float3 h = normalize(l + v);
    float spec = pow(max(dot(n, h), 0.0), 32.0) * 0.15 * ndl;

    float3 amb = ambient.rgb * (0.65 + 0.35 * n.y);
    float3 c = base.rgb * (amb + light_color.rgb * ndl * lit) + light_color.rgb * spec * lit;
    c = lerp(c, base.rgb, saturate(extra.x));

    float dist = length(camera_pos.xyz - i.world_pos);
    float fog = 1.0 - exp(-fog_color.a * dist * fog_color.a * dist);
    c = lerp(c, fog_color.rgb, saturate(fog));
    return float4(c, base.a);
}
