#include "render/renderer.h"

#include "core/log.h"

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_timer.h>
#include <stb_image_write.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wold-style-cast"
#pragma clang diagnostic ignored "-Wconversion"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#pragma clang diagnostic ignored "-Wshadow"
#include <stb_easy_font.h>
#pragma clang diagnostic pop

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace gamic {
namespace {

constexpr uint32_t kMaxQuads = 65536;
constexpr uint32_t kShadowSize = 2048;
constexpr SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUTextureFormat kDepthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

uint32_t pack_color(GamicColor c) {
    auto to8 = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return to8(c.r) | (to8(c.g) << 8) | (to8(c.b) << 16) | (to8(c.a) << 24);
}

// Inverse-transpose of the upper 3x3 (up to scale; the shader renormalizes).
Mat4 normal_matrix(const Mat4& m) {
    float a = m.at(0, 0), b = m.at(0, 1), c = m.at(0, 2);
    float d = m.at(1, 0), e = m.at(1, 1), f = m.at(1, 2);
    float g = m.at(2, 0), h = m.at(2, 1), i = m.at(2, 2);
    Mat4 r;
    r.at(0, 0) = e * i - f * h; r.at(0, 1) = -(d * i - f * g); r.at(0, 2) = d * h - e * g;
    r.at(1, 0) = -(b * i - c * h); r.at(1, 1) = a * i - c * g; r.at(1, 2) = -(a * h - b * g);
    r.at(2, 0) = b * f - c * e; r.at(2, 1) = -(a * f - c * d); r.at(2, 2) = a * e - b * d;
    return r;
}

struct FrameVS {
    Mat4 view_proj;
    Mat4 light_view_proj;
};
struct ObjectVS {
    Mat4 model;
    Mat4 normal_mat;
};
struct FrameFS {
    float light_dir[4], light_color[4], ambient[4], camera_pos[4], fog[4], params[4];
};
struct ObjectFS {
    float color[4], extra[4];
};

// Shaders are authored in HLSL (engine/shaders/*.hlsl) and compiled by SDL_shadercross to
// <name>.vert.msl/.frag.msl (Metal) and .spv (Vulkan) — see cmake/Shaders.cmake.
struct ShaderSpec {
    const char* name;
    uint32_t vs_uniforms, fs_uniforms, fs_samplers;
};
constexpr ShaderSpec kSprite{"sprite", 1, 0, 1};
constexpr ShaderSpec kLine{"line", 1, 0, 0};
constexpr ShaderSpec kMesh{"mesh", 2, 2, 2};
constexpr ShaderSpec kMeshSkinned{"mesh_skinned", 3, 2, 2};
constexpr ShaderSpec kShadow{"shadow", 2, 0, 0};
constexpr ShaderSpec kShadowSkinned{"shadow_skinned", 3, 0, 0};
constexpr ShaderSpec kAllShaders[] = {kSprite, kLine, kMesh, kMeshSkinned, kShadow, kShadowSkinned};

} // namespace

// ---- Init / resources -------------------------------------------------------------------------
bool Renderer::init(const RendererDesc& desc, std::string* error) {
    width_ = desc.width;
    height_ = desc.height;
    window_ = desc.window;
    shader_dir_ = desc.shader_dir;
    if (!desc.use_gpu) {
        GAMIC_INFO("render", "null renderer (no GPU): draw calls are discarded");
        return true;
    }
    device_ = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_SPIRV, desc.debug_gpu, nullptr);
    if (!device_) {
        if (error) *error = std::string("SDL_CreateGPUDevice failed: ") + SDL_GetError();
        return false;
    }
    shader_format_ = (SDL_GetGPUShaderFormats(device_) & SDL_GPU_SHADERFORMAT_MSL) ? SDL_GPU_SHADERFORMAT_MSL
                                                                                    : SDL_GPU_SHADERFORMAT_SPIRV;
    GAMIC_INFO("render", "GPU device: %s (%s shaders), virtual resolution %dx%d", SDL_GetGPUDeviceDriver(device_),
              shader_format_ == SDL_GPU_SHADERFORMAT_MSL ? "MSL" : "SPIR-V", width_, height_);
    if (window_) {
        if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
            if (error) *error = std::string("SDL_ClaimWindowForGPUDevice failed: ") + SDL_GetError();
            return false;
        }
        SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);
    }
    return create_static_resources(error) && build_pipelines(error);
}

unsigned Renderer::swapchain_format() const {
    return device_ && window_ ? static_cast<unsigned>(SDL_GetGPUSwapchainTextureFormat(device_, window_)) : 0u;
}

SDL_GPUBuffer* Renderer::create_static_buffer(uint32_t usage, const void* data, uint32_t bytes) {
    SDL_GPUBufferCreateInfo binfo{};
    binfo.usage = usage;
    binfo.size = bytes;
    SDL_GPUBuffer* buf = SDL_CreateGPUBuffer(device_, &binfo);
    if (!buf) return nullptr;
    SDL_GPUTransferBufferCreateInfo tinfo{};
    tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tinfo.size = bytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tinfo);
    std::memcpy(SDL_MapGPUTransferBuffer(device_, tb, false), data, bytes);
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{tb, 0};
    SDL_GPUBufferRegion dst{buf, 0, bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return buf;
}

bool Renderer::create_static_resources(std::string* error) {
    auto make_sampler = [&](SDL_GPUFilter filter, bool compare) {
        SDL_GPUSamplerCreateInfo s{};
        s.min_filter = s.mag_filter = filter;
        s.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        s.address_mode_u = s.address_mode_v = s.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        if (compare) {
            s.enable_compare = true;
            s.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        }
        return SDL_CreateGPUSampler(device_, &s);
    };
    sampler_nearest_ = make_sampler(SDL_GPU_FILTER_NEAREST, false);
    sampler_linear_ = make_sampler(SDL_GPU_FILTER_LINEAR, false);
    sampler_shadow_ = make_sampler(SDL_GPU_FILTER_LINEAR, true);

    auto make_target = [&](SDL_GPUTextureFormat fmt, uint32_t usage, int w, int h) {
        SDL_GPUTextureCreateInfo t{};
        t.type = SDL_GPU_TEXTURETYPE_2D;
        t.format = fmt;
        t.usage = usage;
        t.width = static_cast<uint32_t>(w);
        t.height = static_cast<uint32_t>(h);
        t.layer_count_or_depth = 1;
        t.num_levels = 1;
        return SDL_CreateGPUTexture(device_, &t);
    };
    color_target_ = make_target(kColorFormat, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, width_, height_);
    depth_target_ = make_target(kDepthFormat, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, width_, height_);
    shadow_map_ = make_target(kDepthFormat, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                              kShadowSize, kShadowSize);

    const uint8_t white[4] = {255, 255, 255, 255};
    textures_.assign(1, create_texture_rgba(white, 1, 1));
    meshes_.assign(1, GpuMesh{});

    std::vector<uint32_t> indices(kMaxQuads * 6);
    for (uint32_t q = 0; q < kMaxQuads; ++q) {
        uint32_t b = q * 4, *i = &indices[q * 6];
        i[0] = b; i[1] = b + 1; i[2] = b + 2; i[3] = b; i[4] = b + 2; i[5] = b + 3;
    }
    quad_index_buffer_ = create_static_buffer(SDL_GPU_BUFFERUSAGE_INDEX, indices.data(),
                                              static_cast<uint32_t>(indices.size() * sizeof(uint32_t)));

    if (!sampler_nearest_ || !sampler_linear_ || !sampler_shadow_ || !color_target_ || !depth_target_ ||
        !shadow_map_ || !textures_[0] || !quad_index_buffer_) {
        if (error) *error = std::string("GPU resource creation failed: ") + SDL_GetError();
        return false;
    }
    return ensure_dynamic_capacity(256 * 1024);
}

bool Renderer::build_pipelines(std::string* error) {
    const bool msl = shader_format_ == SDL_GPU_SHADERFORMAT_MSL;
    const char* ext = msl ? "msl" : "spv";
    auto path_of = [&](const char* name, const char* stage) {
        return std::filesystem::path(shader_dir_) / (std::string(name) + "." + stage + "." + ext);
    };
    struct Stage {
        SDL_GPUShader* vs = nullptr;
        SDL_GPUShader* fs = nullptr;
    };
    auto compile = [&](const ShaderSpec& spec, Stage* st, std::string* err) {
        auto make = [&](const char* stage_name, SDL_GPUShaderStage stage, uint32_t uniforms, uint32_t samplers) -> SDL_GPUShader* {
            std::ifstream in(path_of(spec.name, stage_name), std::ios::binary);
            if (!in) {
                *err = "cannot read compiled shader " + path_of(spec.name, stage_name).string() +
                       " (build the 'shaders' target)";
                return nullptr;
            }
            std::string code((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            SDL_GPUShaderCreateInfo info{};
            info.code = reinterpret_cast<const uint8_t*>(code.c_str());
            info.code_size = code.size();
            info.entrypoint = stage == SDL_GPU_SHADERSTAGE_VERTEX ? "vs_main" : "fs_main";
            info.format = shader_format_;
            info.stage = stage;
            info.num_uniform_buffers = uniforms;
            info.num_samplers = samplers;
            SDL_GPUShader* sh = SDL_CreateGPUShader(device_, &info);
            if (!sh) *err = path_of(spec.name, stage_name).string() + ": " + SDL_GetError();
            return sh;
        };
        st->vs = make("vert", SDL_GPU_SHADERSTAGE_VERTEX, spec.vs_uniforms, 0);
        if (!st->vs) return false;
        st->fs = make("frag", SDL_GPU_SHADERSTAGE_FRAGMENT, spec.fs_uniforms, spec.fs_samplers);
        return st->fs != nullptr;
    };

    Stage sprite, line, mesh, mesh_sk, shadow, shadow_sk;
    std::string err;
    bool ok = compile(kSprite, &sprite, &err) && compile(kLine, &line, &err) && compile(kMesh, &mesh, &err) &&
              compile(kMeshSkinned, &mesh_sk, &err) && compile(kShadow, &shadow, &err) &&
              compile(kShadowSkinned, &shadow_sk, &err);

    SDL_GPUGraphicsPipeline *p_mesh = nullptr, *p_shadow = nullptr, *p_sw = nullptr, *p_ss = nullptr, *p_line = nullptr,
                            *p_mesh_sk = nullptr, *p_shadow_sk = nullptr;
    if (ok) {
        SDL_GPUColorTargetDescription opaque{};
        opaque.format = kColorFormat;
        SDL_GPUColorTargetDescription blended = opaque;
        blended.blend_state.enable_blend = true;
        blended.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blended.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blended.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        blended.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blended.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blended.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

        auto make = [&](Stage& st, const SDL_GPUVertexAttribute* attrs, uint32_t nattrs, uint32_t pitch,
                        SDL_GPUPrimitiveType prim, const SDL_GPUColorTargetDescription* color, bool depth_test,
                        bool depth_write) {
            SDL_GPUVertexBufferDescription vb{};
            vb.slot = 0;
            vb.pitch = pitch;
            vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
            SDL_GPUGraphicsPipelineCreateInfo p{};
            p.vertex_shader = st.vs;
            p.fragment_shader = st.fs;
            p.vertex_input_state.vertex_buffer_descriptions = &vb;
            p.vertex_input_state.num_vertex_buffers = 1;
            p.vertex_input_state.vertex_attributes = attrs;
            p.vertex_input_state.num_vertex_attributes = nattrs;
            p.primitive_type = prim;
            p.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            p.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            p.depth_stencil_state.enable_depth_test = depth_test;
            p.depth_stencil_state.enable_depth_write = depth_write;
            p.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
            p.target_info.color_target_descriptions = color;
            p.target_info.num_color_targets = color ? 1 : 0;
            p.target_info.depth_stencil_format = kDepthFormat;
            p.target_info.has_depth_stencil_target = true;
            return SDL_CreateGPUGraphicsPipeline(device_, &p);
        };

        const SDL_GPUVertexAttribute sprite_attrs[] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(SpriteVertex, x)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(SpriteVertex, u)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(SpriteVertex, rgba)}};
        const SDL_GPUVertexAttribute line_attrs[] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(LineVertex, x)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(LineVertex, rgba)}};
        const SDL_GPUVertexAttribute mesh_attrs[] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(MeshVertex, px)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(MeshVertex, nx)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(MeshVertex, u)}};
        const SDL_GPUVertexAttribute skin_attrs[] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(SkinnedVertex, px)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(SkinnedVertex, nx)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(SkinnedVertex, u)},
            {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, offsetof(SkinnedVertex, joints)},
            {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(SkinnedVertex, weights)}};
        // Shader input locations follow declaration order in the HLSL (pos, joints, weights).
        const SDL_GPUVertexAttribute skin_shadow_attrs[] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(SkinnedVertex, px)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, offsetof(SkinnedVertex, joints)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(SkinnedVertex, weights)}};

        const auto tri = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        p_mesh = make(mesh, mesh_attrs, 3, sizeof(MeshVertex), tri, &opaque, true, true);
        p_shadow = make(shadow, mesh_attrs, 1, sizeof(MeshVertex), tri, nullptr, true, true);
        p_mesh_sk = make(mesh_sk, skin_attrs, 5, sizeof(SkinnedVertex), tri, &opaque, true, true);
        p_shadow_sk = make(shadow_sk, skin_shadow_attrs, 3, sizeof(SkinnedVertex), tri, nullptr, true, true);
        p_sw = make(sprite, sprite_attrs, 3, sizeof(SpriteVertex), tri, &blended, true, false);
        p_ss = make(sprite, sprite_attrs, 3, sizeof(SpriteVertex), tri, &blended, false, false);
        p_line = make(line, line_attrs, 2, sizeof(LineVertex), SDL_GPU_PRIMITIVETYPE_LINELIST, &blended, true, false);
        if (!p_mesh || !p_shadow || !p_sw || !p_ss || !p_line || !p_mesh_sk || !p_shadow_sk) {
            ok = false;
            err = std::string("pipeline creation failed: ") + SDL_GetError();
        }
    }
    for (Stage* st : {&sprite, &line, &mesh, &mesh_sk, &shadow, &shadow_sk}) {
        if (st->vs) SDL_ReleaseGPUShader(device_, st->vs);
        if (st->fs) SDL_ReleaseGPUShader(device_, st->fs);
    }
    if (!ok) {
        for (auto* p : {p_mesh, p_shadow, p_sw, p_ss, p_line, p_mesh_sk, p_shadow_sk})
            if (p) SDL_ReleaseGPUGraphicsPipeline(device_, p);
        if (error) *error = err;
        return false;
    }
    release_pipelines();
    pipe_mesh_ = p_mesh;
    pipe_shadow_ = p_shadow;
    pipe_mesh_skinned_ = p_mesh_sk;
    pipe_shadow_skinned_ = p_shadow_sk;
    pipe_sprite_world_ = p_sw;
    pipe_sprite_screen_ = p_ss;
    pipe_line_ = p_line;

    shader_files_.clear();
    for (const ShaderSpec& spec : kAllShaders)
        for (const char* stage : {"vert", "frag"}) {
            std::error_code ec;
            auto f = path_of(spec.name, stage);
            shader_files_.push_back({f.filename().string(), std::filesystem::last_write_time(f, ec)});
        }
    return true;
}

void Renderer::release_pipelines() {
    if (!device_) return;
    for (auto** p : {&pipe_mesh_, &pipe_shadow_, &pipe_sprite_world_, &pipe_sprite_screen_, &pipe_line_,
                     &pipe_mesh_skinned_, &pipe_shadow_skinned_}) {
        if (*p) SDL_ReleaseGPUGraphicsPipeline(device_, *p);
        *p = nullptr;
    }
}

void Renderer::poll_shader_reload() {
    if (!device_) return;
    double now = static_cast<double>(SDL_GetTicksNS()) * 1e-9;
    if (now < next_shader_poll_) return;
    next_shader_poll_ = now + 0.5;
    bool changed = false;
    for (const auto& f : shader_files_) {
        std::error_code ec;
        auto t = std::filesystem::last_write_time(std::filesystem::path(shader_dir_) / f.name, ec);
        if (!ec && t != f.mtime) changed = true;
    }
    if (!changed) return;
    SDL_WaitForGPUIdle(device_);
    std::string err;
    if (build_pipelines(&err)) {
        GAMIC_INFO("render", "shaders reloaded");
    } else {
        GAMIC_ERROR("render", "shader reload failed (keeping previous shaders): %s", err.c_str());
        for (auto& f : shader_files_) { // don't retry until the files change again
            std::error_code ec;
            f.mtime = std::filesystem::last_write_time(std::filesystem::path(shader_dir_) / f.name, ec);
        }
    }
}

void Renderer::shutdown() {
    if (!device_) return;
    SDL_WaitForGPUIdle(device_);
    for (auto* t : textures_)
        if (t) SDL_ReleaseGPUTexture(device_, t);
    textures_.clear();
    for (auto& m : meshes_) {
        if (m.vb) SDL_ReleaseGPUBuffer(device_, m.vb);
        if (m.ib) SDL_ReleaseGPUBuffer(device_, m.ib);
    }
    meshes_.clear();
    release_pipelines();
    for (auto* t : {color_target_, depth_target_, shadow_map_})
        if (t) SDL_ReleaseGPUTexture(device_, t);
    for (auto* s : {sampler_nearest_, sampler_linear_, sampler_shadow_})
        if (s) SDL_ReleaseGPUSampler(device_, s);
    if (quad_index_buffer_) SDL_ReleaseGPUBuffer(device_, quad_index_buffer_);
    if (dynamic_buffer_) SDL_ReleaseGPUBuffer(device_, dynamic_buffer_);
    if (dynamic_transfer_) SDL_ReleaseGPUTransferBuffer(device_, dynamic_transfer_);
    if (window_) SDL_ReleaseWindowFromGPUDevice(device_, window_);
    SDL_DestroyGPUDevice(device_);
    device_ = nullptr;
}

SDL_GPUTexture* Renderer::create_texture_rgba(const uint8_t* pixels, int w, int h) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = static_cast<uint32_t>(w);
    info.height = static_cast<uint32_t>(h);
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(device_, &info);
    if (!tex) return nullptr;
    auto bytes = static_cast<uint32_t>(w * h * 4);
    SDL_GPUTransferBufferCreateInfo tbinfo{};
    tbinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbinfo.size = bytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tbinfo);
    std::memcpy(SDL_MapGPUTransferBuffer(device_, tb, false), pixels, bytes);
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    SDL_GPUTextureRegion dst{};
    dst.texture = tex;
    dst.w = static_cast<uint32_t>(w);
    dst.h = static_cast<uint32_t>(h);
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return tex;
}

void Renderer::set_texture(uint32_t id, const uint8_t* rgba, int w, int h) {
    if (!device_ || id == 0) return;
    if (textures_.size() <= id) textures_.resize(id + 1, nullptr);
    if (textures_[id]) SDL_ReleaseGPUTexture(device_, textures_[id]);
    textures_[id] = create_texture_rgba(rgba, w, h);
}

void Renderer::set_mesh(uint32_t id, const MeshData& mesh) {
    if (!device_ || id == 0 || mesh.vertices.empty() || mesh.indices.empty()) return;
    if (meshes_.size() <= id) meshes_.resize(id + 1);
    GpuMesh& g = meshes_[id];
    if (g.vb) SDL_ReleaseGPUBuffer(device_, g.vb);
    if (g.ib) SDL_ReleaseGPUBuffer(device_, g.ib);
    g.vb = create_static_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, mesh.vertices.data(),
                                static_cast<uint32_t>(mesh.vertices.size() * sizeof(MeshVertex)));
    g.ib = create_static_buffer(SDL_GPU_BUFFERUSAGE_INDEX, mesh.indices.data(),
                                static_cast<uint32_t>(mesh.indices.size() * sizeof(uint32_t)));
    g.index_count = static_cast<uint32_t>(mesh.indices.size());
}

SDL_GPUTexture* Renderer::texture_or_white(uint32_t id) const {
    return id < textures_.size() && textures_[id] ? textures_[id] : textures_[0];
}

bool Renderer::ensure_dynamic_capacity(uint32_t bytes) {
    if (bytes <= dynamic_capacity_) return true;
    uint32_t cap = std::max(bytes, dynamic_capacity_ * 2);
    if (dynamic_buffer_) SDL_ReleaseGPUBuffer(device_, dynamic_buffer_);
    if (dynamic_transfer_) SDL_ReleaseGPUTransferBuffer(device_, dynamic_transfer_);
    SDL_GPUBufferCreateInfo binfo{};
    binfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    binfo.size = cap;
    dynamic_buffer_ = SDL_CreateGPUBuffer(device_, &binfo);
    SDL_GPUTransferBufferCreateInfo tinfo{};
    tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tinfo.size = cap;
    dynamic_transfer_ = SDL_CreateGPUTransferBuffer(device_, &tinfo);
    dynamic_capacity_ = cap;
    return dynamic_buffer_ && dynamic_transfer_;
}

// ---- Frame building ---------------------------------------------------------------------------
void Renderer::begin_frame(const FrameParams& params) {
    frame_ = params;
    mesh_cmds_.clear();
    joint_data_.clear();
    sprite_cmds_.clear();
    lines_.clear();
    screen_vertices_.clear();
    screen_batches_.clear();
    sprite_seq_ = 0;
}

void Renderer::set_skinned_mesh(uint32_t id, const SkinnedMeshData& mesh) {
    if (!device_ || id == 0 || mesh.vertices.empty() || mesh.indices.empty()) return;
    if (meshes_.size() <= id) meshes_.resize(id + 1);
    GpuMesh& g = meshes_[id];
    if (g.vb) SDL_ReleaseGPUBuffer(device_, g.vb);
    if (g.ib) SDL_ReleaseGPUBuffer(device_, g.ib);
    g.vb = create_static_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, mesh.vertices.data(),
                                static_cast<uint32_t>(mesh.vertices.size() * sizeof(SkinnedVertex)));
    g.ib = create_static_buffer(SDL_GPU_BUFFERUSAGE_INDEX, mesh.indices.data(),
                                static_cast<uint32_t>(mesh.indices.size() * sizeof(uint32_t)));
    g.index_count = static_cast<uint32_t>(mesh.indices.size());
    g.skinned = true;
}

void Renderer::draw_mesh(uint32_t mesh, const Mat4& model, GamicColor color, uint32_t texture, float emissive,
                         bool cast_shadows, const std::vector<Mat4>* joints) {
    if (mesh == 0) return;
    int32_t slot = -1;
    if (mesh < meshes_.size() && meshes_[mesh].skinned) {
        slot = static_cast<int32_t>(joint_data_.size() / kMaxJoints);
        joint_data_.resize(joint_data_.size() + kMaxJoints, Mat4{});
        if (joints)
            std::copy_n(joints->begin(), std::min<size_t>(joints->size(), kMaxJoints), joint_data_.begin() + slot * kMaxJoints);
    }
    mesh_cmds_.push_back({mesh, model, color, texture, emissive, cast_shadows, slot});
}

void Renderer::draw_mesh_list(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, bool shadow_pass, bool skinned,
                              const Mat4& light_vp) {
    bool bound = false;
    for (const MeshCmd& m : mesh_cmds_) {
        if (m.mesh >= meshes_.size() || !meshes_[m.mesh].vb || meshes_[m.mesh].skinned != skinned) continue;
        if (shadow_pass && !m.cast_shadows) continue;
        if (!bound) {
            SDL_BindGPUGraphicsPipeline(pass, shadow_pass ? (skinned ? pipe_shadow_skinned_ : pipe_shadow_)
                                                          : (skinned ? pipe_mesh_skinned_ : pipe_mesh_));
            if (shadow_pass) SDL_PushGPUVertexUniformData(cmd, 0, &light_vp, sizeof(Mat4));
            bound = true;
        }
        const GpuMesh& g = meshes_[m.mesh];
        ObjectVS o{m.model, shadow_pass ? Mat4{} : normal_matrix(m.model)};
        SDL_PushGPUVertexUniformData(cmd, 1, &o, sizeof(o));
        if (skinned)
            SDL_PushGPUVertexUniformData(cmd, 2, &joint_data_[static_cast<size_t>(m.joint_slot) * kMaxJoints],
                                         sizeof(Mat4) * kMaxJoints);
        if (!shadow_pass) {
            ObjectFS ofs{{m.color.r, m.color.g, m.color.b, m.color.a}, {m.emissive, 0, 0, 0}};
            SDL_PushGPUFragmentUniformData(cmd, 1, &ofs, sizeof(ofs));
            SDL_GPUTextureSamplerBinding tex[2] = {{texture_or_white(m.texture), sampler_linear_},
                                                   {shadow_map_, sampler_shadow_}};
            SDL_BindGPUFragmentSamplers(pass, 0, tex, 2);
        }
        SDL_GPUBufferBinding vb{g.vb, 0}, ib{g.ib, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_DrawGPUIndexedPrimitives(pass, g.index_count, 1, 0, 0, 0);
        stats_.draw_calls++;
    }
}

void Renderer::draw_sprite(const Mat4& model, Vec2 size, GamicColor color, uint32_t texture, Vec2 uv0, Vec2 uv1,
                           int order) {
    if (uv0.x == uv1.x && uv0.y == uv1.y) uv0 = {0, 0}, uv1 = {1, 1};
    const float hw = size.x * 0.5f, hh = size.y * 0.5f;
    const Vec3 local[4] = {{-hw, hh, 0}, {hw, hh, 0}, {hw, -hh, 0}, {-hw, -hh, 0}};
    const float us[4] = {uv0.x, uv1.x, uv1.x, uv0.x};
    const float vs[4] = {uv0.y, uv0.y, uv1.y, uv1.y};
    SpriteCmd cmd{order, sprite_seq_++, texture, {}};
    uint32_t rgba = pack_color(color);
    for (int i = 0; i < 4; ++i) {
        Vec3 p = transform_point(model, local[i]);
        cmd.v[i] = {p.x, p.y, p.z, us[i], vs[i], rgba};
    }
    sprite_cmds_.push_back(cmd);
}

void Renderer::debug_line(Vec3 a, Vec3 b, GamicColor color) {
    uint32_t rgba = pack_color(color);
    lines_.push_back({a.x, a.y, a.z, rgba});
    lines_.push_back({b.x, b.y, b.z, rgba});
}

void Renderer::push_screen_quad(uint32_t texture, const SpriteVertex q[4]) {
    if (screen_vertices_.size() / 4 >= kMaxQuads) {
        if (!warned_limit_) GAMIC_WARN("render", "screen quad limit (%u) reached; extra quads dropped", kMaxQuads);
        warned_limit_ = true;
        return;
    }
    auto quad = static_cast<uint32_t>(screen_vertices_.size() / 4);
    if (screen_batches_.empty() || screen_batches_.back().texture != texture) screen_batches_.push_back({texture, quad, 0});
    screen_batches_.back().quad_count++;
    screen_vertices_.insert(screen_vertices_.end(), q, q + 4);
}

void Renderer::draw_rect(Vec2 pos, Vec2 size, GamicColor color, uint32_t texture) {
    uint32_t c = pack_color(color);
    SpriteVertex q[4] = {{pos.x, pos.y, 0, 0, 0, c},
                         {pos.x + size.x, pos.y, 0, 1, 0, c},
                         {pos.x + size.x, pos.y + size.y, 0, 1, 1, c},
                         {pos.x, pos.y + size.y, 0, 0, 1, c}};
    push_screen_quad(texture, q);
}

void Renderer::draw_text(Vec2 pos, float scale, GamicColor color, const char* text) {
    if (!text || !*text) return;
    static char buffer[64 * 1024]; // stb_easy_font: 4 verts/quad of {float x,y,z; uint8 rgba[4]}
    unsigned char col[4] = {255, 255, 255, 255};
    int quads = stb_easy_font_print(0, 0, const_cast<char*>(text), col, buffer, sizeof(buffer));
    uint32_t rgba = pack_color(color);
    for (int qi = 0; qi < quads; ++qi) {
        SpriteVertex q[4];
        for (int v = 0; v < 4; ++v) {
            float f[2];
            std::memcpy(f, buffer + (qi * 4 + v) * 16, sizeof(f));
            q[v] = {pos.x + f[0] * scale, pos.y + f[1] * scale, 0, 0.5f, 0.5f, rgba};
        }
        push_screen_quad(0, q);
    }
}

Vec2 Renderer::measure_text(const char* text, float scale) const {
    if (!text || !*text) return {0, 0};
    char* t = const_cast<char*>(text);
    return {static_cast<float>(stb_easy_font_width(t)) * scale, static_cast<float>(stb_easy_font_height(t)) * scale};
}

// ---- Submission -------------------------------------------------------------------------------
bool Renderer::end_frame(const std::string& screenshot_path) {
    stats_ = {};
    stats_.meshes = static_cast<uint32_t>(mesh_cmds_.size());
    stats_.sprites = static_cast<uint32_t>(sprite_cmds_.size());
    stats_.lines = static_cast<uint32_t>(lines_.size() / 2);
    if (!device_) {
        if (!screenshot_path.empty())
            GAMIC_WARN("render", "screenshot \"%s\" skipped: no GPU (null renderer)", screenshot_path.c_str());
        return true;
    }

    // World sprites: sort by (order, submission), then batch by texture.
    std::stable_sort(sprite_cmds_.begin(), sprite_cmds_.end(),
                     [](const SpriteCmd& a, const SpriteCmd& b) { return a.order < b.order; });
    if (sprite_cmds_.size() > kMaxQuads) sprite_cmds_.resize(kMaxQuads);
    std::vector<SpriteVertex> world_vertices;
    std::vector<Batch> world_batches;
    world_vertices.reserve(sprite_cmds_.size() * 4);
    for (const SpriteCmd& c : sprite_cmds_) {
        auto quad = static_cast<uint32_t>(world_vertices.size() / 4);
        if (world_batches.empty() || world_batches.back().texture != c.texture) world_batches.push_back({c.texture, quad, 0});
        world_batches.back().quad_count++;
        world_vertices.insert(world_vertices.end(), c.v, c.v + 4);
    }

    const uint32_t world_bytes = static_cast<uint32_t>(world_vertices.size() * sizeof(SpriteVertex));
    const uint32_t screen_bytes = static_cast<uint32_t>(screen_vertices_.size() * sizeof(SpriteVertex));
    const uint32_t line_bytes = static_cast<uint32_t>(lines_.size() * sizeof(LineVertex));
    const uint32_t screen_off = world_bytes;
    const uint32_t line_off = world_bytes + screen_bytes;
    const uint32_t total = world_bytes + screen_bytes + line_bytes;

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        GAMIC_ERROR("render", "SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
        return false;
    }
    if (total > 0 && ensure_dynamic_capacity(total)) {
        auto* dst = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, dynamic_transfer_, true));
        std::memcpy(dst, world_vertices.data(), world_bytes);
        std::memcpy(dst + screen_off, screen_vertices_.data(), screen_bytes);
        std::memcpy(dst + line_off, lines_.data(), line_bytes);
        SDL_UnmapGPUTransferBuffer(device_, dynamic_transfer_);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{dynamic_transfer_, 0};
        SDL_GPUBufferRegion region{dynamic_buffer_, 0, total};
        SDL_UploadToGPUBuffer(copy, &src, &region, true);
        SDL_EndGPUCopyPass(copy);
    }

    const float aspect = static_cast<float>(width_) / static_cast<float>(height_);
    (void)aspect;
    const Mat4 view_proj = frame_.proj * frame_.view;

    // ---- shadow pass
    Mat4 light_vp;
    bool shadows = false;
    if (frame_.has_light) {
        const float E = std::max(frame_.shadow_extent, 1.0f);
        Vec3 dir = normalize_or_zero(frame_.light_dir);
        if (dot(dir, dir) < 1e-6f) dir = {0, -1, 0};
        Vec3 up = std::fabs(dir.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        Vec3 focus = frame_.camera_pos + frame_.camera_forward * (E * 0.5f);
        Mat4 light_view = mat4_look_at({0, 0, 0}, dir, up);
        Vec3 lp = transform_point(light_view, focus);
        const float texel = 2 * E / static_cast<float>(kShadowSize);
        lp.x = std::floor(lp.x / texel) * texel;
        lp.y = std::floor(lp.y / texel) * texel;
        Mat4 light_proj = mat4_ortho(lp.x - E, lp.x + E, lp.y - E, lp.y + E, -lp.z - 3 * E, -lp.z + 3 * E);
        light_vp = light_proj * light_view;
        for (const MeshCmd& m : mesh_cmds_) shadows = shadows || m.cast_shadows;
    }
    if (shadows) {
        SDL_GPUDepthStencilTargetInfo depth{};
        depth.texture = shadow_map_;
        depth.clear_depth = 1.0f;
        depth.load_op = SDL_GPU_LOADOP_CLEAR;
        depth.store_op = SDL_GPU_STOREOP_STORE;
        depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &depth);
        draw_mesh_list(pass, cmd, true, false, light_vp);
        draw_mesh_list(pass, cmd, true, true, light_vp);
        SDL_EndGPURenderPass(pass);
    }

    // ---- main pass
    SDL_GPUColorTargetInfo color{};
    color.texture = color_target_;
    color.clear_color = {clear_color_.r, clear_color_.g, clear_color_.b, clear_color_.a};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = depth_target_;
    depth.clear_depth = 1.0f;
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.cycle = true;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, &depth);

    if (!mesh_cmds_.empty()) {
        FrameVS fvs{view_proj, light_vp};
        SDL_PushGPUVertexUniformData(cmd, 0, &fvs, sizeof(fvs));
        Vec3 ld = normalize_or_zero(frame_.light_dir);
        const float li = frame_.light_intensity;
        FrameFS ffs{{ld.x, ld.y, ld.z, 0},
                    {frame_.light_color.r * li, frame_.light_color.g * li, frame_.light_color.b * li, 1},
                    {frame_.ambient.r, frame_.ambient.g, frame_.ambient.b, 1},
                    {frame_.camera_pos.x, frame_.camera_pos.y, frame_.camera_pos.z, 1},
                    {clear_color_.r, clear_color_.g, clear_color_.b, frame_.fog_density},
                    {shadows ? 1.0f : 0.0f, 1.0f / static_cast<float>(kShadowSize), 0, 0}};
        SDL_PushGPUFragmentUniformData(cmd, 0, &ffs, sizeof(ffs));
        draw_mesh_list(pass, cmd, false, false, light_vp);
        draw_mesh_list(pass, cmd, false, true, light_vp);
    }

    auto draw_quads = [&](SDL_GPUGraphicsPipeline* pipe, uint32_t offset, const std::vector<Batch>& batches,
                          const Mat4& vp) {
        if (batches.empty()) return;
        SDL_BindGPUGraphicsPipeline(pass, pipe);
        SDL_GPUBufferBinding vb{dynamic_buffer_, offset}, ib{quad_index_buffer_, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_PushGPUVertexUniformData(cmd, 0, &vp, sizeof(Mat4));
        for (const Batch& b : batches) {
            SDL_GPUTextureSamplerBinding tsb{texture_or_white(b.texture), sampler_nearest_};
            SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
            SDL_DrawGPUIndexedPrimitives(pass, b.quad_count * 6, 1, b.first_quad * 6, 0, 0);
            stats_.draw_calls++;
        }
    };
    draw_quads(pipe_sprite_world_, 0, world_batches, view_proj);

    if (!lines_.empty()) {
        SDL_BindGPUGraphicsPipeline(pass, pipe_line_);
        SDL_GPUBufferBinding vb{dynamic_buffer_, line_off};
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, &view_proj, sizeof(Mat4));
        SDL_DrawGPUPrimitives(pass, static_cast<uint32_t>(lines_.size()), 1, 0, 0);
        stats_.draw_calls++;
    }

    const Mat4 screen = mat4_ortho(0, static_cast<float>(width_), static_cast<float>(height_), 0, -1, 1);
    draw_quads(pipe_sprite_screen_, screen_off, screen_batches_, screen);
    SDL_EndGPURenderPass(pass);

    SDL_GPUTransferBuffer* download = nullptr;
    if (!screenshot_path.empty()) {
        SDL_GPUTransferBufferCreateInfo tinfo{};
        tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        tinfo.size = static_cast<uint32_t>(width_ * height_ * 4);
        download = SDL_CreateGPUTransferBuffer(device_, &tinfo);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureRegion src{};
        src.texture = color_target_;
        src.w = static_cast<uint32_t>(width_);
        src.h = static_cast<uint32_t>(height_);
        src.d = 1;
        SDL_GPUTextureTransferInfo dst{};
        dst.transfer_buffer = download;
        SDL_DownloadFromGPUTexture(copy, &src, &dst);
        SDL_EndGPUCopyPass(copy);
    }

    SDL_GPUTexture* capture = nullptr;
    SDL_GPUTransferBuffer* capture_dl = nullptr;
    uint32_t cap_w = 0, cap_h = 0;
    SDL_GPUTextureFormat cap_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    if (window_) {
        SDL_GPUTexture* swap = nullptr;
        uint32_t sw = 0, sh = 0;
        if (SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window_, &swap, &sw, &sh) && swap) {
            float scale = std::min(static_cast<float>(sw) / static_cast<float>(width_),
                                   static_cast<float>(sh) / static_cast<float>(height_));
            auto dw = static_cast<uint32_t>(static_cast<float>(width_) * scale);
            auto dh = static_cast<uint32_t>(static_cast<float>(height_) * scale);
            auto present = [&](SDL_GPUTexture* dst) {
                SDL_GPUBlitInfo blit{};
                blit.source.texture = color_target_;
                blit.source.w = static_cast<uint32_t>(width_);
                blit.source.h = static_cast<uint32_t>(height_);
                blit.destination.texture = dst;
                blit.destination.x = (sw - dw) / 2;
                blit.destination.y = (sh - dh) / 2;
                blit.destination.w = dw;
                blit.destination.h = dh;
                blit.load_op = SDL_GPU_LOADOP_CLEAR;
                blit.clear_color = {0, 0, 0, 1};
                blit.filter = SDL_GPU_FILTER_LINEAR;
                SDL_BlitGPUTexture(cmd, &blit);
                if (overlay_) overlay_(cmd, dst);
            };
            present(swap);
            // Window capture: same blit + overlay (inspector) into a readable texture of the swapchain's format.
            if (!window_capture_path_.empty()) {
                cap_fmt = SDL_GetGPUSwapchainTextureFormat(device_, window_);
                SDL_GPUTextureCreateInfo t{};
                t.type = SDL_GPU_TEXTURETYPE_2D;
                t.format = cap_fmt;
                t.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
                t.width = sw;
                t.height = sh;
                t.layer_count_or_depth = 1;
                t.num_levels = 1;
                capture = SDL_CreateGPUTexture(device_, &t);
                if (capture) {
                    present(capture);
                    cap_w = sw, cap_h = sh;
                    SDL_GPUTransferBufferCreateInfo tinfo{};
                    tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
                    tinfo.size = sw * sh * 4;
                    capture_dl = SDL_CreateGPUTransferBuffer(device_, &tinfo);
                    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
                    SDL_GPUTextureRegion src{};
                    src.texture = capture;
                    src.w = sw;
                    src.h = sh;
                    src.d = 1;
                    SDL_GPUTextureTransferInfo dst{};
                    dst.transfer_buffer = capture_dl;
                    SDL_DownloadFromGPUTexture(copy, &src, &dst);
                    SDL_EndGPUCopyPass(copy);
                }
            }
        }
    }
    std::string window_capture_path;
    window_capture_path.swap(window_capture_path_);

    bool ok = true;
    if (download || capture_dl) {
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        if (fence) {
            SDL_WaitForGPUFences(device_, true, &fence, 1);
            SDL_ReleaseGPUFence(device_, fence);
            if (download) ok = write_png(screenshot_path, download);
            if (capture_dl) {
                auto* px = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, capture_dl, false));
                std::vector<uint8_t> rgba(px, px + static_cast<size_t>(cap_w) * cap_h * 4);
                SDL_UnmapGPUTransferBuffer(device_, capture_dl);
                if (cap_fmt == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM || cap_fmt == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB)
                    for (size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]);
                std::error_code ec;
                auto parent = std::filesystem::path(window_capture_path).parent_path();
                if (!parent.empty()) std::filesystem::create_directories(parent, ec);
                bool wrote = stbi_write_png(window_capture_path.c_str(), static_cast<int>(cap_w), static_cast<int>(cap_h),
                                            4, rgba.data(), static_cast<int>(cap_w) * 4) != 0;
                if (wrote) GAMIC_INFO("render", "window capture written: %s (%ux%u)", window_capture_path.c_str(), cap_w, cap_h);
                else GAMIC_ERROR("render", "failed to write window capture %s", window_capture_path.c_str());
                ok = ok && wrote;
            }
        } else {
            GAMIC_ERROR("render", "screenshot submit failed: %s", SDL_GetError());
            ok = false;
        }
        if (download) SDL_ReleaseGPUTransferBuffer(device_, download);
    } else {
        SDL_SubmitGPUCommandBuffer(cmd);
    }
    if (capture_dl) SDL_ReleaseGPUTransferBuffer(device_, capture_dl);
    if (capture) SDL_ReleaseGPUTexture(device_, capture);
    if (!window_capture_path.empty() && !capture_dl) {
        GAMIC_ERROR("render", "window capture %s failed (no window/swapchain this frame)", window_capture_path.c_str());
        ok = false;
    }
    return ok;
}

bool Renderer::write_png(const std::string& path, SDL_GPUTransferBuffer* download) {
    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    const void* pixels = SDL_MapGPUTransferBuffer(device_, download, false);
    if (!pixels) {
        GAMIC_ERROR("render", "screenshot map failed: %s", SDL_GetError());
        return false;
    }
    int ok = stbi_write_png(path.c_str(), width_, height_, 4, pixels, width_ * 4);
    SDL_UnmapGPUTransferBuffer(device_, download);
    if (!ok) {
        GAMIC_ERROR("render", "failed to write screenshot %s", path.c_str());
        return false;
    }
    GAMIC_INFO("render", "screenshot written: %s", path.c_str());
    return true;
}

} // namespace gamic
