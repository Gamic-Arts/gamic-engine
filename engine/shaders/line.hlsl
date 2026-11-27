// World-space debug lines.
cbuffer ViewProj : register(b0, space1) { float4x4 view_proj; };

struct VSIn {
    float3 pos   : TEXCOORD0;
    float4 color : TEXCOORD1;
};
struct VSOut {
    float4 pos   : SV_Position;
    float4 color : TEXCOORD0;
};

VSOut vs_main(VSIn i) {
    VSOut o;
    o.pos = mul(view_proj, float4(i.pos, 1.0));
    o.color = i.color;
    return o;
}

float4 fs_main(VSOut i) : SV_Target0 { return i.color; }
