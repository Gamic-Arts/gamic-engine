// MSL source for the sprite pipeline. macOS-only for now; when Windows/Linux land, author shaders
// in HLSL and cross-compile with SDL_shadercross at build time (see docs/ARCHITECTURE.md).
//
// SDL GPU Metal binding rules: vertex uniform slot N -> [[buffer(N)]]; fragment sampler slot N
// -> [[texture(N)]] + [[sampler(N)]]; vertex attributes come in via [[stage_in]].
#pragma once

namespace vibe::shaders {

inline constexpr const char kSpriteMsl[] = R"msl(
#include <metal_stdlib>
using namespace metal;

struct VertexIn {
    float2 pos   [[attribute(0)]];
    float2 uv    [[attribute(1)]];
    float4 color [[attribute(2)]];
};

struct VertexOut {
    float4 pos [[position]];
    float2 uv;
    float4 color;
};

struct Uniforms {
    float4x4 view_proj;
};

vertex VertexOut sprite_vs(VertexIn in [[stage_in]], constant Uniforms& u [[buffer(0)]]) {
    VertexOut out;
    out.pos = u.view_proj * float4(in.pos, 0.0, 1.0);
    out.uv = in.uv;
    out.color = in.color;
    return out;
}

fragment float4 sprite_fs(VertexOut in [[stage_in]],
                          texture2d<float> tex [[texture(0)]],
                          sampler smp [[sampler(0)]]) {
    return tex.sample(smp, in.uv) * in.color;
}
)msl";

} // namespace vibe::shaders
