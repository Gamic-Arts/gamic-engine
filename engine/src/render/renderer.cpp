#include "render/renderer.h"

#include "core/log.h"
#include "render/shaders_metal.h"

#include <SDL3/SDL_gpu.h>
#include <stb_image.h>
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
#include <filesystem>

namespace vibe {
namespace {

constexpr uint32_t kMaxQuads = 65536;
constexpr SDL_GPUTextureFormat kTargetFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

uint32_t pack_color(VibeColor c) {
    auto to8 = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    // UBYTE4_NORM reads bytes in memory order r,g,b,a; little-endian -> r in the low byte.
    return to8(c.r) | (to8(c.g) << 8) | (to8(c.b) << 16) | (to8(c.a) << 24);
}

struct Mat4 {
    float m[16];
};

// Column-major orthographic projection mapping [l,r]x[b,t] to clip space, z passthrough.
Mat4 ortho(float l, float r, float b, float t) {
    Mat4 o{};
    o.m[0] = 2.0f / (r - l);
    o.m[5] = 2.0f / (t - b);
    o.m[10] = 1.0f;
    o.m[12] = -(r + l) / (r - l);
    o.m[13] = -(t + b) / (t - b);
    o.m[15] = 1.0f;
    return o;
}

} // namespace

bool Renderer::init(const RendererDesc& desc, std::string* error) {
    width_ = desc.width;
    height_ = desc.height;
    window_ = desc.window;
    textures_.clear();
    texture_cache_.clear();
    textures_.push_back({}); // handle 0 = white

    if (!desc.use_gpu) {
        VIBE_INFO("render", "null renderer (no GPU): draw calls are discarded");
        return true;
    }

    device_ = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL, desc.debug_gpu, nullptr);
    if (!device_) {
        if (error) *error = std::string("SDL_CreateGPUDevice failed: ") + SDL_GetError();
        return false;
    }
    VIBE_INFO("render", "GPU device: %s, virtual resolution %dx%d", SDL_GetGPUDeviceDriver(device_), width_,
              height_);

    if (window_) {
        if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
            if (error) *error = std::string("SDL_ClaimWindowForGPUDevice failed: ") + SDL_GetError();
            return false;
        }
        SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                      SDL_GPU_PRESENTMODE_VSYNC);
    }
    return create_gpu_resources(error);
}

bool Renderer::create_gpu_resources(std::string* error) {
    auto make_shader = [&](const char* entry, SDL_GPUShaderStage stage, uint32_t samplers,
                           uint32_t uniforms) -> SDL_GPUShader* {
        SDL_GPUShaderCreateInfo info{};
        info.code = reinterpret_cast<const uint8_t*>(shaders::kSpriteMsl);
        info.code_size = sizeof(shaders::kSpriteMsl) - 1;
        info.entrypoint = entry;
        info.format = SDL_GPU_SHADERFORMAT_MSL;
        info.stage = stage;
        info.num_samplers = samplers;
        info.num_uniform_buffers = uniforms;
        return SDL_CreateGPUShader(device_, &info);
    };
    SDL_GPUShader* vs = make_shader("sprite_vs", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    SDL_GPUShader* fs = make_shader("sprite_fs", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0);
    if (!vs || !fs) {
        if (error) *error = std::string("shader compile failed: ") + SDL_GetError();
        return false;
    }

    SDL_GPUVertexBufferDescription vb{};
    vb.slot = 0;
    vb.pitch = sizeof(Vertex);
    vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attrs[3]{};
    attrs[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, x)};
    attrs[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, u)};
    attrs[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(Vertex, rgba)};

    SDL_GPUColorTargetDescription color{};
    color.format = kTargetFormat;
    color.blend_state.enable_blend = true;
    color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

    SDL_GPUGraphicsPipelineCreateInfo pinfo{};
    pinfo.vertex_shader = vs;
    pinfo.fragment_shader = fs;
    pinfo.vertex_input_state.vertex_buffer_descriptions = &vb;
    pinfo.vertex_input_state.num_vertex_buffers = 1;
    pinfo.vertex_input_state.vertex_attributes = attrs;
    pinfo.vertex_input_state.num_vertex_attributes = 3;
    pinfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pinfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pinfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pinfo.target_info.color_target_descriptions = &color;
    pinfo.target_info.num_color_targets = 1;
    pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &pinfo);
    SDL_ReleaseGPUShader(device_, vs);
    SDL_ReleaseGPUShader(device_, fs);
    if (!pipeline_) {
        if (error) *error = std::string("pipeline creation failed: ") + SDL_GetError();
        return false;
    }

    SDL_GPUSamplerCreateInfo sinfo{};
    sinfo.min_filter = SDL_GPU_FILTER_NEAREST; // pixel-art friendly default
    sinfo.mag_filter = SDL_GPU_FILTER_NEAREST;
    sinfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sinfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sinfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sinfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_ = SDL_CreateGPUSampler(device_, &sinfo);

    SDL_GPUTextureCreateInfo tinfo{};
    tinfo.type = SDL_GPU_TEXTURETYPE_2D;
    tinfo.format = kTargetFormat;
    tinfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    tinfo.width = static_cast<uint32_t>(width_);
    tinfo.height = static_cast<uint32_t>(height_);
    tinfo.layer_count_or_depth = 1;
    tinfo.num_levels = 1;
    target_ = SDL_CreateGPUTexture(device_, &tinfo);

    const uint8_t white[4] = {255, 255, 255, 255};
    textures_[0].gpu = create_texture_rgba(white, 1, 1);

    // Static index buffer: every quad is two triangles (0,1,2) (0,2,3).
    std::vector<uint32_t> indices(kMaxQuads * 6);
    for (uint32_t q = 0; q < kMaxQuads; ++q) {
        uint32_t b = q * 4;
        uint32_t* i = &indices[q * 6];
        i[0] = b; i[1] = b + 1; i[2] = b + 2; i[3] = b; i[4] = b + 2; i[5] = b + 3;
    }
    auto ibytes = static_cast<uint32_t>(indices.size() * sizeof(uint32_t));
    SDL_GPUBufferCreateInfo binfo{};
    binfo.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    binfo.size = ibytes;
    index_buffer_ = SDL_CreateGPUBuffer(device_, &binfo);

    SDL_GPUTransferBufferCreateInfo tbinfo{};
    tbinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbinfo.size = ibytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tbinfo);
    std::memcpy(SDL_MapGPUTransferBuffer(device_, tb, false), indices.data(), ibytes);
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{tb, 0};
    SDL_GPUBufferRegion dst{index_buffer_, 0, ibytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);

    if (!sampler_ || !target_ || !textures_[0].gpu || !index_buffer_) {
        if (error) *error = std::string("GPU resource creation failed: ") + SDL_GetError();
        return false;
    }
    return ensure_vertex_capacity(64 * 1024);
}

void Renderer::shutdown() {
    if (!device_) return;
    SDL_WaitForGPUIdle(device_);
    for (auto& t : textures_)
        if (t.gpu) SDL_ReleaseGPUTexture(device_, t.gpu);
    textures_.clear();
    if (target_) SDL_ReleaseGPUTexture(device_, target_);
    if (vertex_buffer_) SDL_ReleaseGPUBuffer(device_, vertex_buffer_);
    if (vertex_transfer_) SDL_ReleaseGPUTransferBuffer(device_, vertex_transfer_);
    if (index_buffer_) SDL_ReleaseGPUBuffer(device_, index_buffer_);
    if (sampler_) SDL_ReleaseGPUSampler(device_, sampler_);
    if (pipeline_) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_);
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

VibeTexture Renderer::load_texture(const std::string& full_path, const std::string& key) {
    if (auto it = texture_cache_.find(key); it != texture_cache_.end()) return it->second;

    int w = 0, h = 0, n = 0;
    stbi_uc* pixels = stbi_load(full_path.c_str(), &w, &h, &n, 4);
    if (!pixels) {
        VIBE_ERROR("render", "load_texture(\"%s\") failed: %s (looked at %s)", key.c_str(), stbi_failure_reason(),
                   full_path.c_str());
        texture_cache_[key] = 0; // cache the failure so we log once
        return 0;
    }
    TextureEntry entry;
    entry.width = w;
    entry.height = h;
    if (device_) entry.gpu = create_texture_rgba(pixels, w, h);
    stbi_image_free(pixels);

    auto handle = static_cast<VibeTexture>(textures_.size());
    textures_.push_back(entry);
    texture_cache_[key] = handle;
    VIBE_DEBUG("render", "texture %u = \"%s\" (%dx%d)", handle, key.c_str(), w, h);
    return handle;
}

void Renderer::push_quad(VibeLayer layer, VibeTexture texture, const Vertex quad[4]) {
    Layer& L = layers_[layer == VIBE_LAYER_SCREEN ? 1 : 0];
    uint32_t total = static_cast<uint32_t>((layers_[0].vertices.size() + layers_[1].vertices.size()) / 4);
    if (total >= kMaxQuads) {
        if (!warned_quad_limit_) VIBE_WARN("render", "quad limit (%u) reached; extra quads dropped", kMaxQuads);
        warned_quad_limit_ = true;
        return;
    }
    if (texture >= textures_.size()) texture = 0;
    auto quad_index = static_cast<uint32_t>(L.vertices.size() / 4);
    if (L.batches.empty() || L.batches.back().texture != texture)
        L.batches.push_back({texture, quad_index, 0});
    L.batches.back().quad_count++;
    L.vertices.insert(L.vertices.end(), quad, quad + 4);
}

void Renderer::draw_sprite(const VibeSprite& s) {
    float hw = s.size.x * 0.5f, hh = s.size.y * 0.5f;
    // In the world layer "up" is +y; in the screen layer it is -y. Either way corner 0 is top-left.
    float up = s.layer == VIBE_LAYER_SCREEN ? -1.0f : 1.0f;
    float c = std::cos(s.rotation), sn = std::sin(s.rotation);
    float lx[4] = {-hw, hw, hw, -hw};
    float ly[4] = {hh * up, hh * up, -hh * up, -hh * up};

    VibeVec2 uv0 = s.uv_min, uv1 = s.uv_max;
    if (uv0.x == uv1.x && uv0.y == uv1.y) uv0 = {0, 0}, uv1 = {1, 1};
    float us[4] = {uv0.x, uv1.x, uv1.x, uv0.x};
    float vs[4] = {uv0.y, uv0.y, uv1.y, uv1.y};

    uint32_t rgba = pack_color(s.color);
    Vertex q[4];
    for (int i = 0; i < 4; ++i)
        q[i] = {s.position.x + lx[i] * c - ly[i] * sn, s.position.y + lx[i] * sn + ly[i] * c, us[i], vs[i], rgba};
    push_quad(s.layer, s.texture, q);
}

void Renderer::draw_text(VibeVec2 pos, float scale, VibeColor color, const char* text) {
    if (!text || !*text) return;
    // stb_easy_font emits quads: 4 vertices of {float x, y, z; uint8 rgba[4]} = 16 bytes.
    static char buffer[64 * 1024];
    unsigned char col[4] = {255, 255, 255, 255};
    int quads = stb_easy_font_print(0, 0, const_cast<char*>(text), col, buffer, sizeof(buffer));
    uint32_t rgba = pack_color(color);
    for (int qi = 0; qi < quads; ++qi) {
        Vertex q[4];
        for (int v = 0; v < 4; ++v) {
            float* f = reinterpret_cast<float*>(buffer + (qi * 4 + v) * 16);
            q[v] = {pos.x + f[0] * scale, pos.y + f[1] * scale, 0.5f, 0.5f, rgba};
        }
        push_quad(VIBE_LAYER_SCREEN, 0, q);
    }
}

bool Renderer::ensure_vertex_capacity(uint32_t bytes) {
    if (bytes <= vertex_capacity_) return true;
    uint32_t cap = std::max(bytes, vertex_capacity_ * 2);
    if (vertex_buffer_) SDL_ReleaseGPUBuffer(device_, vertex_buffer_);
    if (vertex_transfer_) SDL_ReleaseGPUTransferBuffer(device_, vertex_transfer_);
    SDL_GPUBufferCreateInfo binfo{};
    binfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    binfo.size = cap;
    vertex_buffer_ = SDL_CreateGPUBuffer(device_, &binfo);
    SDL_GPUTransferBufferCreateInfo tinfo{};
    tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tinfo.size = cap;
    vertex_transfer_ = SDL_CreateGPUTransferBuffer(device_, &tinfo);
    vertex_capacity_ = cap;
    return vertex_buffer_ && vertex_transfer_;
}

bool Renderer::end_frame(const std::string& screenshot_path) {
    bool ok = true;
    auto clear_queues = [&] {
        for (auto& L : layers_) L.vertices.clear(), L.batches.clear();
    };
    if (!device_) {
        if (!screenshot_path.empty())
            VIBE_WARN("render", "screenshot \"%s\" skipped: no GPU (null renderer)", screenshot_path.c_str());
        clear_queues();
        return true;
    }

    const auto world_verts = static_cast<uint32_t>(layers_[0].vertices.size());
    const auto total_verts = world_verts + static_cast<uint32_t>(layers_[1].vertices.size());
    const uint32_t vbytes = total_verts * sizeof(Vertex);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        VIBE_ERROR("render", "SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
        clear_queues();
        return false;
    }

    if (vbytes > 0 && ensure_vertex_capacity(vbytes)) {
        auto* dst = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, vertex_transfer_, true));
        std::memcpy(dst, layers_[0].vertices.data(), world_verts * sizeof(Vertex));
        std::memcpy(dst + world_verts * sizeof(Vertex), layers_[1].vertices.data(),
                    (total_verts - world_verts) * sizeof(Vertex));
        SDL_UnmapGPUTransferBuffer(device_, vertex_transfer_);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{vertex_transfer_, 0};
        SDL_GPUBufferRegion region{vertex_buffer_, 0, vbytes};
        SDL_UploadToGPUBuffer(copy, &src, &region, true);
        SDL_EndGPUCopyPass(copy);
    }

    SDL_GPUColorTargetInfo target{};
    target.texture = target_;
    target.clear_color = {clear_color_.r, clear_color_.g, clear_color_.b, clear_color_.a};
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    if (vbytes > 0) {
        SDL_BindGPUGraphicsPipeline(pass, pipeline_);
        SDL_GPUBufferBinding vbind{vertex_buffer_, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &vbind, 1);
        SDL_GPUBufferBinding ibind{index_buffer_, 0};
        SDL_BindGPUIndexBuffer(pass, &ibind, SDL_GPU_INDEXELEMENTSIZE_32BIT);

        const float aspect = static_cast<float>(width_) / static_cast<float>(height_);
        const float hh = camera_.view_height * 0.5f, hw = hh * aspect;
        const Mat4 world = ortho(camera_.center.x - hw, camera_.center.x + hw, camera_.center.y - hh,
                                 camera_.center.y + hh);
        const Mat4 screen = ortho(0, static_cast<float>(width_), static_cast<float>(height_), 0);
        const Mat4* mats[2] = {&world, &screen};
        const uint32_t base_quad[2] = {0, world_verts / 4};

        for (int li = 0; li < 2; ++li) {
            if (layers_[li].batches.empty()) continue;
            SDL_PushGPUVertexUniformData(cmd, 0, mats[li], sizeof(Mat4));
            for (const Batch& b : layers_[li].batches) {
                SDL_GPUTextureSamplerBinding tsb{textures_[b.texture].gpu ? textures_[b.texture].gpu : textures_[0].gpu,
                                                 sampler_};
                SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
                SDL_DrawGPUIndexedPrimitives(pass, b.quad_count * 6, 1, (base_quad[li] + b.first_quad) * 6, 0, 0);
            }
        }
    }
    SDL_EndGPURenderPass(pass);

    SDL_GPUTransferBuffer* download = nullptr;
    if (!screenshot_path.empty()) {
        SDL_GPUTransferBufferCreateInfo tinfo{};
        tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        tinfo.size = static_cast<uint32_t>(width_ * height_ * 4);
        download = SDL_CreateGPUTransferBuffer(device_, &tinfo);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureRegion src{};
        src.texture = target_;
        src.w = static_cast<uint32_t>(width_);
        src.h = static_cast<uint32_t>(height_);
        src.d = 1;
        SDL_GPUTextureTransferInfo dst{};
        dst.transfer_buffer = download;
        SDL_DownloadFromGPUTexture(copy, &src, &dst);
        SDL_EndGPUCopyPass(copy);
    }

    if (window_) {
        SDL_GPUTexture* swap = nullptr;
        uint32_t sw = 0, sh = 0;
        if (SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window_, &swap, &sw, &sh) && swap) {
            // Letterbox: fit the virtual resolution inside the window, preserving aspect.
            float scale = std::min(static_cast<float>(sw) / static_cast<float>(width_),
                                   static_cast<float>(sh) / static_cast<float>(height_));
            auto dw = static_cast<uint32_t>(static_cast<float>(width_) * scale);
            auto dh = static_cast<uint32_t>(static_cast<float>(height_) * scale);
            SDL_GPUBlitInfo blit{};
            blit.source.texture = target_;
            blit.source.w = static_cast<uint32_t>(width_);
            blit.source.h = static_cast<uint32_t>(height_);
            blit.destination.texture = swap;
            blit.destination.x = (sw - dw) / 2;
            blit.destination.y = (sh - dh) / 2;
            blit.destination.w = dw;
            blit.destination.h = dh;
            blit.load_op = SDL_GPU_LOADOP_CLEAR;
            blit.clear_color = {0, 0, 0, 1};
            blit.filter = SDL_GPU_FILTER_LINEAR;
            SDL_BlitGPUTexture(cmd, &blit);
        }
    }

    if (download) {
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        if (fence) {
            SDL_WaitForGPUFences(device_, true, &fence, 1);
            SDL_ReleaseGPUFence(device_, fence);
            ok = write_png(screenshot_path, download);
        } else {
            VIBE_ERROR("render", "screenshot submit failed: %s", SDL_GetError());
            ok = false;
        }
        SDL_ReleaseGPUTransferBuffer(device_, download);
    } else {
        SDL_SubmitGPUCommandBuffer(cmd);
    }
    clear_queues();
    return ok;
}

bool Renderer::write_png(const std::string& path, SDL_GPUTransferBuffer* download) {
    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    const void* pixels = SDL_MapGPUTransferBuffer(device_, download, false);
    if (!pixels) {
        VIBE_ERROR("render", "screenshot map failed: %s", SDL_GetError());
        return false;
    }
    int ok = stbi_write_png(path.c_str(), width_, height_, 4, pixels, width_ * 4);
    SDL_UnmapGPUTransferBuffer(device_, download);
    if (!ok) {
        VIBE_ERROR("render", "failed to write screenshot %s", path.c_str());
        return false;
    }
    VIBE_INFO("render", "screenshot written: %s", path.c_str());
    return true;
}

} // namespace vibe
