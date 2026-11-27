// 2D batched renderer on SDL3's GPU API (Metal on macOS).
//
// Everything renders into an offscreen target at a fixed virtual resolution. That single image is
// then (a) blitted letterboxed to the window if there is one, and/or (b) read back to a PNG for
// screenshots. Headless and windowed runs therefore produce identical pixels.
//
// With no GPU (`--no-gpu`, or device creation failed in headless mode) the renderer runs in
// "null" mode: draw calls are accepted and discarded, texture handles are still assigned the same
// way, so simulation results are identical.
#pragma once

#include <engine/game_api.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_GPUDevice;
struct SDL_GPUTexture;
struct SDL_GPUGraphicsPipeline;
struct SDL_GPUSampler;
struct SDL_GPUBuffer;
struct SDL_GPUTransferBuffer;
struct SDL_Window;

namespace vibe {

struct RendererDesc {
    int width = 1280;
    int height = 720;
    bool use_gpu = true;
    bool debug_gpu = false;
    SDL_Window* window = nullptr; // optional
};

class Renderer {
public:
    bool init(const RendererDesc& desc, std::string* error);
    void shutdown();

    bool has_gpu() const { return device_ != nullptr; }
    int width() const { return width_; }
    int height() const { return height_; }

    // `key` identifies the texture in the cache (the asset-relative path).
    VibeTexture load_texture(const std::string& full_path, const std::string& key);

    void set_camera(const VibeCamera2D& camera) { camera_ = camera; }
    void set_clear_color(VibeColor c) { clear_color_ = c; }
    void draw_sprite(const VibeSprite& sprite);
    void draw_text(VibeVec2 position, float scale, VibeColor color, const char* text);

    // Submits everything queued this frame, presents to the window (if any) and optionally writes a
    // PNG screenshot. Clears the queues. Returns false only if a requested screenshot failed.
    bool end_frame(const std::string& screenshot_path = {});

private:
    struct Vertex {
        float x, y, u, v;
        uint32_t rgba;
    };
    struct Batch {
        VibeTexture texture;
        uint32_t first_quad;
        uint32_t quad_count;
    };
    struct Layer {
        std::vector<Vertex> vertices;
        std::vector<Batch> batches;
    };
    struct TextureEntry {
        SDL_GPUTexture* gpu = nullptr;
        int width = 1, height = 1;
    };

    void push_quad(VibeLayer layer, VibeTexture texture, const Vertex quad[4]);
    bool create_gpu_resources(std::string* error);
    SDL_GPUTexture* create_texture_rgba(const uint8_t* pixels, int w, int h);
    bool ensure_vertex_capacity(uint32_t bytes);
    bool write_png(const std::string& path, SDL_GPUTransferBuffer* download);

    int width_ = 1280, height_ = 720;
    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_ = nullptr;
    SDL_GPUSampler* sampler_ = nullptr;
    SDL_GPUTexture* target_ = nullptr;
    SDL_GPUBuffer* index_buffer_ = nullptr;
    SDL_GPUBuffer* vertex_buffer_ = nullptr;
    SDL_GPUTransferBuffer* vertex_transfer_ = nullptr;
    uint32_t vertex_capacity_ = 0;
    bool warned_quad_limit_ = false;

    VibeCamera2D camera_{{0, 0}, 20.0f};
    VibeColor clear_color_{0.08f, 0.08f, 0.1f, 1.0f};
    Layer layers_[2];
    std::vector<TextureEntry> textures_; // index == VibeTexture handle; 0 = white
    std::unordered_map<std::string, VibeTexture> texture_cache_;
};

} // namespace vibe
