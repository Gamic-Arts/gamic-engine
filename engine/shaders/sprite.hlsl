// Sprites, screen-space rects and debug text.
// SDL GPU HLSL bindings: vertex uniforms b[n],space1 | fragment textures/samplers t/s[n],space2.
cbuffer ViewProj : register(b0, space1) { float4x4 view_proj; };

struct VSIn {
    float3 pos   : TEXCOORD0;
    float2 uv    : TEXCOORD1;
    float4 color : TEXCOORD2;
};
struct VSOut {
    float4 pos   : SV_Position;
    float2 uv    : TEXCOORD0;
    float4 color : TEXCOORD1;
};

VSOut vs_main(VSIn i) {
    VSOut o;
    o.pos = mul(view_proj, float4(i.pos, 1.0));
    o.uv = i.uv;
    o.color = i.color;
    return o;
}

Texture2D<float4> Tex : register(t0, space2);
SamplerState Smp : register(s0, space2);

float4 fs_main(VSOut i) : SV_Target0 {
    float4 c = Tex.Sample(Smp, i.uv) * i.color;
    if (c.a < 0.004) discard;
    return c;
}
