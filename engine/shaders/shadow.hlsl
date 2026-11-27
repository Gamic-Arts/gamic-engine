// Depth-only shadow pass. Vertex uniforms (space1): b0 light view_proj, b1 model, b2 joints (skinned).
cbuffer Light : register(b0, space1) { float4x4 light_view_proj; };
cbuffer Object : register(b1, space1) { float4x4 model; float4x4 unused_normal_matrix; };
#ifdef SKINNED
cbuffer Joints : register(b2, space1) { float4x4 joints[64]; };
#endif

struct VSIn {
    float3 pos : TEXCOORD0;
#ifdef SKINNED
    uint4  joint_ids : TEXCOORD1; // shadercross assigns input locations in declaration order
    float4 weights   : TEXCOORD2;
#endif
};
struct VSOut { float4 pos : SV_Position; };

VSOut vs_main(VSIn i) {
    float4 p = float4(i.pos, 1.0);
#ifdef SKINNED
    float4x4 skin = joints[i.joint_ids.x] * i.weights.x + joints[i.joint_ids.y] * i.weights.y +
                    joints[i.joint_ids.z] * i.weights.z + joints[i.joint_ids.w] * i.weights.w;
    p = mul(skin, p);
#endif
    VSOut o;
    o.pos = mul(light_view_proj, mul(model, p));
    return o;
}

void fs_main() {}
