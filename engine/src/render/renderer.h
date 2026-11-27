// Renderer on SDL3's GPU API (Metal on macOS).
//
// Everything renders into an offscreen color+depth target at a fixed virtual resolution. That
// image is (a) blitted letterboxed to the window if there is one and/or (b) read back to a PNG.
// Headless and windowed runs therefore produce identical pixels.
//
// Passes per frame: shadow map (meshes) -> main: meshes, world sprites, debug lines, screen UI.
// Shaders live in engine/shaders/*.metal and hot-reload when the files change.
//
// With no GPU (`--no-gpu`) the renderer runs in "null" mode: all calls are accepted and dropped.
#pragma once

#include "assets/skeleton.h"

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

struct SDL_GPUDevice;
struct SDL_GPUTexture;
struct SDL_GPUGraphicsPipeline;
struct SDL_GPUSampler;
struct SDL_GPUBuffer;
struct SDL_GPUTransferBuffer;
struct SDL_GPUCommandBuffer;
struct SDL_GPURenderPass;
struct SDL_Window;

namespace gamic {

struct MeshVertex {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

struct MeshData {
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
};

struct RendererDesc {
    int width = 1280;
    int height = 720;
    bool use_gpu = true;
    bool debug_gpu = false;
    SDL_Window* window = nullptr;
    std::string shader_dir;
};

// Per-frame scene parameters (filled by the app from Camera/DirectionalLight components).
struct FrameParams {
    Mat4 view;
    Mat4 proj;
    Vec3 camera_pos;
    Vec3 camera_forward{0, 0, -1};
    bool has_light = false;
    Vec3 light_dir{-0.35f, -1.0f, -0.45f};
    GamicColor light_color{1, 1, 1, 1};
    float light_intensity = 1.0f;
    GamicColor ambient{0.3f, 0.3f, 0.35f, 1};
    float shadow_extent = 25.0f;
    float fog_density = 0.0f;
};

class Renderer {
public:
    bool init(const RendererDesc& desc, std::string* error);
    void shutdown();

    bool has_gpu() const { return device_ != nullptr; }
    int width() const { return width_; }
    int height() const { return height_; }
    SDL_GPUDevice* device() const { return device_; }
    SDL_Window* window() const { return window_; }

    // Resource registration by asset id (ids are assigned by Assets; 0 = white / none).
    void set_texture(uint32_t id, const uint8_t* rgba, int w, int h);
    void set_mesh(uint32_t id, const MeshData& mesh);
    void set_skinned_mesh(uint32_t id, const SkinnedMeshData& mesh);

    // Checks shader files for changes and rebuilds pipelines (keeps old ones on compile error).
    void poll_shader_reload();

    // ---- frame building
    void begin_frame(const FrameParams& params);
    void set_clear_color(GamicColor c) { clear_color_ = c; }
    // `joints` (skinning matrices) is required for skinned meshes; null draws the bind pose.
    void draw_mesh(uint32_t mesh, const Mat4& model, GamicColor color, uint32_t texture, float emissive, bool cast_shadows,
                   const std::vector<Mat4>* joints = nullptr);
    void draw_sprite(const Mat4& model, Vec2 size, GamicColor color, uint32_t texture, Vec2 uv_min, Vec2 uv_max, int order);
    void debug_line(Vec3 a, Vec3 b, GamicColor color);
    void draw_rect(Vec2 pos, Vec2 size, GamicColor color, uint32_t texture); // screen px, top-left
    void draw_text(Vec2 pos, float scale, GamicColor color, const char* text);
    Vec2 measure_text(const char* text, float scale) const;

    // Optional hook to draw extra UI (e.g. ImGui) directly onto the swapchain after the blit.
    using OverlayFn = std::function<void(SDL_GPUCommandBuffer*, SDL_GPUTexture* swapchain)>;
    void set_overlay(OverlayFn fn) { overlay_ = std::move(fn); }
    unsigned swapchain_format() const;
    // Next end_frame also writes what the WINDOW shows (letterboxed game + overlay/inspector) to a PNG.
    void capture_window_next(const std::string& path) { window_capture_path_ = path; }

    // Submits the frame, presents (if windowed) and optionally writes a PNG screenshot.
    // Returns false only if a requested screenshot failed.
    bool end_frame(const std::string& screenshot_path = {});

    struct Stats {
        uint32_t meshes = 0, sprites = 0, lines = 0, draw_calls = 0;
    };
    const Stats& last_stats() const { return stats_; }

private:
    struct SpriteVertex {
        float x, y, z, u, v;
        uint32_t rgba;
    };
    struct LineVertex {
        float x, y, z;
        uint32_t rgba;
    };
    struct Batch {
        uint32_t texture;
        uint32_t first_quad;
        uint32_t quad_count;
    };
    struct SpriteCmd {
        int order;
        uint32_t seq;
        uint32_t texture;
        SpriteVertex v[4];
    };
    struct MeshCmd {
        uint32_t mesh;
        Mat4 model;
        GamicColor color;
        uint32_t texture;
        float emissive;
        bool cast_shadows;
        int32_t joint_slot; // index into joint_data_ (in units of kMaxJoints), -1 = none
    };
    struct GpuMesh {
        SDL_GPUBuffer* vb = nullptr;
        SDL_GPUBuffer* ib = nullptr;
        uint32_t index_count = 0;
        bool skinned = false;
    };
    void draw_mesh_list(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, bool shadow_pass, bool skinned,
                        const Mat4& light_vp);
    struct ShaderFile {
        std::string name;
        std::filesystem::file_time_type mtime{};
    };

    bool create_static_resources(std::string* error);
    bool build_pipelines(std::string* error);
    void release_pipelines();
    SDL_GPUTexture* create_texture_rgba(const uint8_t* pixels, int w, int h);
    SDL_GPUBuffer* create_static_buffer(uint32_t usage, const void* data, uint32_t bytes);
    bool ensure_dynamic_capacity(uint32_t bytes);
    bool write_png(const std::string& path, SDL_GPUTransferBuffer* download);
    void push_screen_quad(uint32_t texture, const SpriteVertex q[4]);
    SDL_GPUTexture* texture_or_white(uint32_t id) const;

    int width_ = 1280, height_ = 720;
    std::string shader_dir_;
    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;

    SDL_GPUGraphicsPipeline* pipe_mesh_ = nullptr;
    SDL_GPUGraphicsPipeline* pipe_shadow_ = nullptr;
    SDL_GPUGraphicsPipeline* pipe_sprite_world_ = nullptr;
    SDL_GPUGraphicsPipeline* pipe_sprite_screen_ = nullptr;
    SDL_GPUGraphicsPipeline* pipe_line_ = nullptr;
    SDL_GPUGraphicsPipeline* pipe_mesh_skinned_ = nullptr;
    SDL_GPUGraphicsPipeline* pipe_shadow_skinned_ = nullptr;
    unsigned shader_format_ = 0; // SDL_GPUShaderFormat chosen at init (MSL on Metal, SPIR-V on Vulkan)
    std::vector<ShaderFile> shader_files_;
    double next_shader_poll_ = 0;

    SDL_GPUSampler* sampler_nearest_ = nullptr;
    SDL_GPUSampler* sampler_linear_ = nullptr;
    SDL_GPUSampler* sampler_shadow_ = nullptr;
    SDL_GPUTexture* color_target_ = nullptr;
    SDL_GPUTexture* depth_target_ = nullptr;
    SDL_GPUTexture* shadow_map_ = nullptr;
    SDL_GPUBuffer* quad_index_buffer_ = nullptr;
    SDL_GPUBuffer* dynamic_buffer_ = nullptr;
    SDL_GPUTransferBuffer* dynamic_transfer_ = nullptr;
    uint32_t dynamic_capacity_ = 0;
    bool warned_limit_ = false;

    std::vector<SDL_GPUTexture*> textures_; // by asset id; [0] = white
    std::vector<GpuMesh> meshes_;           // by asset id; [0] = none

    FrameParams frame_;
    GamicColor clear_color_{0.08f, 0.08f, 0.1f, 1.0f};
    std::vector<MeshCmd> mesh_cmds_;
    std::vector<Mat4> joint_data_; // kMaxJoints matrices per skinned draw
    std::vector<SpriteCmd> sprite_cmds_;
    std::vector<LineVertex> lines_;
    std::vector<SpriteVertex> screen_vertices_;
    std::vector<Batch> screen_batches_;
    uint32_t sprite_seq_ = 0;
    Stats stats_;
    OverlayFn overlay_;
    std::string window_capture_path_;
};

} // namespace gamic
