// Renderer on WebGPU (Dawn): Metal on Apple, Vulkan/D3D12 elsewhere, the browser's WebGPU on the web.
//
// Frame: shadow map -> scene pass into an HDR target (meshes, world sprites, effects, debug lines)
// -> post (optional bloom, composite with optional sRGB encoding, optional game post shader) into the
// display image -> screen-space UI on top. The display image is what screenshots read and what is
// letterboxed into the window, so headless and windowed runs produce identical pixels. The scene and its
// post chain may render smaller than the display image (set_scene_fraction: a settings menu's resolution);
// the composite scales it up and the UI still draws at the display image's full size, so text stays sharp.
//
// Meshes are batched: draws with the same material, mesh, texture and draw order become one instanced
// call (per-instance data in a storage buffer). Materials are game WGSL shaders (MaterialDesc) behind a
// standard prelude (engine/shaders/material.wgsl). Shaders hot-reload; errors keep the old pipelines.
//
// With no GPU (`--no-gpu`) the renderer runs in "null" mode: all calls are accepted and dropped.
#pragma once

#include "assets/skeleton.h"

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <webgpu/webgpu_cpp.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

struct SDL_Window;

namespace gamic {

struct MeshVertex
{
    float px;
    float py;
    float pz;
    float nx;
    float ny;
    float nz;
    float u;
    float v;
    uint8_t rgba[4] = {255, 255, 255, 255}; // vertex color (glTF COLOR_0), multiplied into the lit color
};

struct MeshData
{
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
};

struct RendererDesc
{
    int width = 1280;
    int height = 720;
    bool use_gpu = true;
    bool debug_gpu = false;
    SDL_Window* window = nullptr;
    std::string shader_dir;
};

// Per-frame scene parameters (filled by the app from Camera/DirectionalLight components).
struct FrameParams
{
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
    float time = 0.0f; // seconds the frame shows (materials: time())
};

enum class BlendMode : uint8_t
{
    Opaque,
    Alpha,
    Additive,
    Premultiplied
};
enum class CullMode : uint8_t
{
    None,
    Back,
    Front
};

// A game material: a WGSL file + render state (from materials/*.json).
struct MaterialDesc
{
    std::string name;        // asset path, for messages
    std::string shader_path; // full path of the game's WGSL file
    bool post = false;       // PostProcess material (defines `fn post(uv) -> vec4f`) vs mesh material
    BlendMode blend = BlendMode::Opaque;
    bool depth_test = true;
    bool depth_write = true;
    CullMode cull = CullMode::None;
};

struct MeshDraw
{
    uint32_t mesh = 0;
    Mat4 model;
    GamicColor color{1, 1, 1, 1};
    uint32_t texture = 0;
    float emissive = 0;
    bool cast_shadows = true;
    uint32_t material = 0; // 0 = built-in lit
    int32_t order = 0;     // draw order (low first); equal-order draws are batched
    float params[8] = {};
    float morph[8] = {};                       // morph target weights (skinned meshes with targets)
    const std::vector<Mat4>* joints = nullptr; // skinning matrices (skinned meshes)
};

struct PostSettings
{
    float bloom_strength = 0; // 0 = no bloom
    float bloom_threshold = 1;
    float bloom_radius = 1;
    bool output_srgb = false; // encode linear scene colors to sRGB for display
    uint32_t material = 0;    // game post shader (MaterialDesc::post), 0 = none
    float params[16] = {};
};

// Retained UI vertex (RmlUi layout: position, premultiplied RGBA8, uv).
struct UiVertex
{
    float x;
    float y;
    uint32_t rgba;
    float u;
    float v;
};

// World-space effect vertex (particles, trails): HDR color.
struct FxVertex
{
    float x;
    float y;
    float z;
    float u;
    float v;
    float r;
    float g;
    float b;
    float a;
};

class Renderer
{
public:
    bool init(const RendererDesc& desc, std::string* error);
    void shutdown();

    bool has_gpu() const { return device_ != nullptr; }
    int width() const { return width_; }
    // Change the virtual resolution (render targets are recreated; no-op when unchanged).
    void set_resolution(int w, int h);
    // Pixels per virtual pixel of the render targets (the window's pixels over the virtual resolution, so a
    // Retina window is sharp); screen-space drawing stays in virtual pixels. 1 headless.
    static constexpr float kMinRenderScale = 0.5f; // set_render_scale clamps to these
    static constexpr float kMaxRenderScale = 3.0f;
    void set_render_scale(float s);
    float render_scale() const { return scale_; }
    // The share of the display image's pixels the 3D scene renders at (0.5..1; post scales it up). The UI is
    // unaffected: it always draws at the render scale.
    void set_scene_fraction(float f);
    float scene_fraction() const { return scene_frac_; }
    // Graphics quality: multisample anti-aliasing of the scene pass (1 = off, 4 = 4x MSAA; WebGPU allows only
    // these) and the shadow map (0 = no shadows, 1 = 1024, 2 = 2048, 3 = 4096 px). Rebuilds what depends on
    // them.
    void set_graphics(int msaa, int shadow_quality);
    int msaa() const { return msaa_; }
    int shadow_quality() const { return shadow_quality_; }
    // Pixel art ("fit": "integer"): the display image is shown at the largest whole-number zoom that fits
    // the window, nearest-filtered (a window smaller than the image falls back to a fractional fit).
    void set_pixel_perfect(bool on) { pixel_perfect_ = on; }
    // UI documents sample their images nearest (pixel-art icons stay hard-edged when scaled; display.json
    // "pixel_ui")
    void set_ui_nearest(bool on) { ui_nearest_ = on; }
    bool pixel_perfect() const { return pixel_perfect_; }
    struct Rect
    {
        float x;
        float y;
        float w;
        float h;
    };
    // Where the display image lands in a w x h window (pixels).
    Rect display_rect(uint32_t w, uint32_t h) const;
    int pixel_width() const { return pw_; }
    int pixel_height() const { return ph_; }
    int height() const { return height_; }
    const wgpu::Device& device() const { return device_; }
    SDL_Window* window() const { return window_; }

    // Resource registration by asset id (ids are assigned by Assets; 0 = white / none).
    void set_texture(uint32_t id, const uint8_t* rgba, int w, int h);
    void release_texture(uint32_t id); // frees the GPU texture; the id then draws as white
    // Re-uploads a rectangle of an existing texture (rgba points at its first pixel; row_bytes = source
    // stride).
    void update_texture(uint32_t id, int x, int y, int w, int h, const uint8_t* rgba, uint32_t row_bytes);
    void set_mesh(uint32_t id, const MeshData& mesh);
    void set_skinned_mesh(uint32_t id, const SkinnedMeshData& mesh);
    // Compiles a material. On failure it logs/returns the error; draws with it fall back to magenta.
    bool set_material(uint32_t id, const MaterialDesc& desc, std::string* error);

    // Checks shader files (engine + materials) for changes and rebuilds (keeps old ones on error).
    void poll_shader_reload();

    // ---- frame building
    void begin_frame(const FrameParams& params);
    void set_clear_color(GamicColor c) { clear_color_ = c; }
    void set_globals(const float* values, uint32_t count); // shader globals: up to 64 floats (16 vec4)
    void set_post(const PostSettings& post) { post_ = post; }
    void draw_mesh(const MeshDraw& draw);
    void draw_sprite(const Mat4& model, Vec2 size, GamicColor color, uint32_t texture, Vec2 uv_min,
                     Vec2 uv_max, int order);
    void debug_line(Vec3 a, Vec3 b, GamicColor color);
    void draw_fx_quads(const FxVertex* vertices, uint32_t quads, uint32_t texture,
                       BlendMode blend);                                     // 4 verts per quad
    void draw_rect(Vec2 pos, Vec2 size, GamicColor color, uint32_t texture); // screen px, top-left
    void draw_screen_quad(const Vec2 corners[4], const Vec2 uvs[4], GamicColor color, uint32_t texture,
                          BlendMode blend,
                          bool linear = true); // linear = false: nearest sampling (pixel art)
    void draw_text(Vec2 pos, float scale, GamicColor color, const char* text);
    // Retained UI geometry (RmlUi): drawn after screen quads, premultiplied alpha, optional
    // transform/scissor.
    uint32_t ui_create_geometry(const UiVertex* vertices, uint32_t vertex_count, const int* indices,
                                uint32_t index_count);
    void ui_release_geometry(uint32_t geometry);
    void ui_draw(uint32_t geometry, Vec2 translation, uint32_t texture, const Mat4* transform,
                 const int* scissor_xywh);
    Vec2 measure_text(const char* text, float scale) const;

    // Optional hook to draw extra UI (e.g. ImGui) onto the window after the game image.
    using OverlayFn = std::function<void(const wgpu::RenderPassEncoder& pass)>;
    void set_overlay(OverlayFn fn) { overlay_ = std::move(fn); }
    wgpu::TextureFormat swapchain_format() const { return surface_format_; }
    // Next end_frame also writes what the WINDOW shows (letterboxed game + overlay/inspector) to a PNG.
    void capture_window_next(const std::string& path) { window_capture_path_ = path; }

    // Submits the frame, presents (if windowed) and optionally writes a PNG screenshot.
    // Returns false only if a requested screenshot failed.
    bool end_frame(const std::string& screenshot_path = {});

    struct Stats
    {
        uint32_t meshes = 0;
        uint32_t sprites = 0;
        uint32_t lines = 0;
        uint32_t fx_quads = 0;
        uint32_t draw_calls = 0;
        uint32_t mesh_batches = 0;
    };
    const Stats& last_stats() const { return stats_; }

private:
    struct SpriteVertex
    {
        float x;
        float y;
        float z;
        float u;
        float v;
        uint32_t rgba;
    };
    struct LineVertex
    {
        float x;
        float y;
        float z;
        uint32_t rgba;
    };
    struct QuadBatch
    {
        uint32_t texture;
        BlendMode blend;
        bool linear;
        uint32_t first_quad;
        uint32_t quad_count;
    };
    struct SpriteCmd
    {
        int order;
        uint32_t seq;
        uint32_t texture;
        SpriteVertex v[4];
    };
    struct MeshCmd
    {
        MeshDraw d;         // d.joints is not used after draw_mesh
        int32_t joint_slot; // index into joint_data_ (in units of kMaxJoints), -1 = none
        uint32_t seq;
    };
    struct MeshBatch
    {
        uint32_t mesh;
        uint32_t material;
        uint32_t texture;
        bool skinned;
        bool cast_shadows;
        int32_t joint_slot;
        uint32_t first_instance;
        uint32_t instance_count;
    };
    struct GpuMesh
    {
        wgpu::Buffer vb;
        wgpu::Buffer ib;
        uint32_t index_count = 0;
        bool skinned = false;
        uint32_t morph_base = 0; // into morph_data_ (vec4s)
        uint32_t morph_vertices = 0;
        uint32_t morph_targets = 0;
    };
    struct GpuTexture
    {
        wgpu::Texture texture;
        wgpu::BindGroup nearest_group;  // texture + nearest sampler (sprites, UI rects)
        wgpu::BindGroup linear_group;   // texture + linear sampler (effects, fonts)
        wgpu::BindGroup material_group; // texture + linear sampler + shadow map (meshes)
        wgpu::BindGroup ui_group; // texture + linear repeating sampler (RmlUi; `repeat` image decorators)
        wgpu::BindGroup ui_nearest_group; // the same, nearest-filtered ("pixel_ui": pixel-art UI images)
    };
    struct GpuMaterial
    {
        MaterialDesc desc;
        wgpu::RenderPipeline pipeline;
        wgpu::RenderPipeline pipeline_skinned; // the same shader over material_skinned.wgsl (skinned meshes)
        std::filesystem::file_time_type mtime{};
        bool ok = false;
        bool skinned_ok = false;
    };
    struct Pipelines
    {
        wgpu::RenderPipeline mesh;
        wgpu::RenderPipeline mesh_skinned;
        wgpu::RenderPipeline shadow;
        wgpu::RenderPipeline shadow_skinned;
        wgpu::RenderPipeline sprite_world;
        wgpu::RenderPipeline line;
        wgpu::RenderPipeline fx_alpha;
        wgpu::RenderPipeline fx_add;
        wgpu::RenderPipeline screen_alpha;
        wgpu::RenderPipeline screen_add;
        wgpu::RenderPipeline blit;
        wgpu::RenderPipeline ui;
        wgpu::RenderPipeline prefilter;
        wgpu::RenderPipeline downsample;
        wgpu::RenderPipeline upsample;
        wgpu::RenderPipeline composite;
    };
    struct UiGeometry
    {
        wgpu::Buffer vb;
        wgpu::Buffer ib;
        uint32_t index_count = 0;
    };
    struct UiDraw
    {
        uint32_t geometry;
        Vec2 translation;
        uint32_t texture;
        Mat4 transform;
        bool scissor;
        int sx;
        int sy;
        int sw;
        int sh;
    };
    struct ShaderFile
    {
        std::string name;
        std::filesystem::file_time_type mtime{};
    };
    static constexpr int kBloomLevels = 5;

    // renderer_device.cpp: device, surface, resources, readback
    bool create_device(const RendererDesc& desc, std::string* error);
    bool create_static_resources(std::string* error);
    void create_size_targets();
    wgpu::Texture make_target(wgpu::TextureFormat fmt, wgpu::TextureUsage usage, uint32_t w, uint32_t h,
                              const char* label, int samples = 1);
    void create_texture(uint32_t id, const uint8_t* pixels, int w, int h);
    wgpu::Buffer create_buffer(wgpu::BufferUsage usage, const void* data, uint64_t bytes, const char* label);
    void ensure_buffer(wgpu::Buffer& buf, uint64_t& capacity, uint64_t bytes, wgpu::BufferUsage usage,
                       const char* label);
    wgpu::BindGroup make_group(const wgpu::BindGroupLayout& layout,
                               std::initializer_list<wgpu::BindGroupEntry> entries);
    bool wait(const wgpu::Future& f);
    bool read_texture(const wgpu::Texture& tex, uint32_t w, uint32_t h, std::vector<uint8_t>& rgba);
    void configure_surface();
    bool create_surface(); // from the window (init, and recreate_surface)
public:
    // Android destroys the window's surface while the app is in the background: release ours before, make a
    // new one from the new native window after (other platforms keep theirs, so these do nothing there)
    void drop_surface();
    void recreate_surface();

private:
    bool surface_lost_ = false; // present saw a lost surface: recreate before the next frame (Android)

    // renderer_pipelines.cpp: shader loading, built-in pipelines, materials
    bool build_pipelines(std::string* error);
    bool build_material(GpuMaterial& m, std::string* error);
    void build_material_skinned(GpuMaterial& m, const std::string& body, const wgpu::PipelineLayout& pl);
    std::string load_shader_source(const std::string& name, std::string* error) const;
    wgpu::ShaderModule compile(const std::string& source, const std::string& label, int prelude_lines,
                               std::string* error);

    // renderer.cpp / renderer_submit.cpp: frame building and submission
    void push_screen_quad(uint32_t texture, BlendMode blend, bool linear, const SpriteVertex q[4]);
    const GpuTexture& texture_or_white(uint32_t id) const;
    void build_mesh_batches(std::vector<uint8_t>& instances);
    void draw_mesh_batches(const wgpu::RenderPassEncoder& pass, bool shadow_pass);
    void run_post(const wgpu::CommandEncoder& enc);
    void present(const wgpu::CommandEncoder& enc, const wgpu::TextureView& target, uint32_t w, uint32_t h);

    int width_ = 1280;
    int height_ = 720;
    float scale_ = 1;
    int msaa_ = 1;
    int shadow_quality_ = 2;
    uint32_t shadow_size_ = 2048;
    void create_shadow_map();
    int pw_ = 1280; // display image size: the virtual size times scale_
    int ph_ = 720;
    float scene_frac_ = 1;
    int sw_ = 1280; // scene target size: the display image times scene_frac_
    int sh_ = 720;
    std::string shader_dir_;
    SDL_Window* window_ = nullptr;

    wgpu::Instance instance_;
    wgpu::Adapter adapter_;
    wgpu::Device device_;
    wgpu::Queue queue_;
    wgpu::Surface surface_;
    wgpu::TextureFormat surface_format_ = wgpu::TextureFormat::Undefined;
    uint32_t surface_w_ = 0;
    uint32_t surface_h_ = 0;
    void* metal_view_ = nullptr; // SDL_MetalView backing the surface (Apple)

    wgpu::BindGroupLayout bgl_frame_, bgl_object_, bgl_material_, bgl_camera_, bgl_texture_, bgl_post_,
        bgl_post_mat_, bgl_globals_, bgl_ui_;
    Pipelines pipes_;
    std::vector<GpuMaterial> materials_; // by asset id; [0] unused
    std::vector<ShaderFile> shader_files_;
    double next_shader_poll_ = 0;

    wgpu::Sampler sampler_nearest_, sampler_linear_, sampler_shadow_, sampler_repeat_,
        sampler_repeat_nearest_;
    wgpu::Texture scene_msaa_;
    wgpu::Texture scene_target_;
    wgpu::Texture depth_target_;
    wgpu::Texture shadow_map_;
    wgpu::Texture output_;
    wgpu::Texture post_temp_;
    wgpu::TextureView scene_msaa_view_;
    wgpu::TextureView scene_view_;
    wgpu::TextureView depth_view_;
    wgpu::TextureView shadow_view_;
    wgpu::TextureView output_view_;
    wgpu::TextureView post_temp_view_;
    wgpu::Texture bloom_[kBloomLevels];
    wgpu::TextureView bloom_view_[kBloomLevels];
    uint32_t bloom_w_[kBloomLevels] = {};
    uint32_t bloom_h_[kBloomLevels] = {};
    wgpu::BindGroup output_blit_group_;
    wgpu::BindGroup output_blit_nearest_group_;
    bool pixel_perfect_ = false;
    bool ui_nearest_ = false;
    wgpu::Buffer quad_index_buffer_;
    wgpu::Buffer frame_uniforms_;
    wgpu::Buffer globals_uniforms_;
    wgpu::Buffer post_uniforms_;
    wgpu::Buffer post_mat_uniforms_;
    std::vector<float> morph_data_{0, 0, 0, 0}; // every skinned mesh's morph deltas (vec4s; one dummy)
    wgpu::Buffer morph_buffer_;                 // morph_data_ on the GPU (object group binding 2)
    bool morphs_dirty_ = true;
    wgpu::Buffer instance_buffer_;
    wgpu::Buffer joint_uniforms_;
    wgpu::Buffer camera_uniforms_;
    wgpu::Buffer vertex_buffer_;
    wgpu::Buffer ui_uniforms_;
    uint64_t instance_capacity_ = 0;
    uint64_t joint_capacity_ = 0;
    uint64_t vertex_capacity_ = 0;
    uint64_t ui_uniform_capacity_ = 0;
    wgpu::BindGroup ui_group_;
    std::vector<UiGeometry> ui_geometry_{1}; // [0] unused
    std::vector<uint32_t> ui_free_;
    std::vector<UiDraw> ui_draws_;
    wgpu::BindGroup frame_group_;
    wgpu::BindGroup object_group_;
    wgpu::BindGroup camera_group_;
    wgpu::BindGroup globals_group_;

    std::vector<GpuTexture> textures_; // by asset id; [0] = white
    std::vector<GpuMesh> meshes_;      // by asset id; [0] = none
    bool warned_limit_ = false;

    FrameParams frame_;
    GamicColor clear_color_{0.08f, 0.08f, 0.1f, 1.0f};
    float globals_[64] = {};
    PostSettings post_;
    std::vector<MeshCmd> mesh_cmds_;
    std::vector<MeshBatch> mesh_batches_;
    std::vector<Mat4> joint_data_; // kMaxJoints matrices per skinned draw
    std::vector<SpriteCmd> sprite_cmds_;
    std::vector<LineVertex> lines_;
    std::vector<FxVertex> fx_vertices_;
    std::vector<QuadBatch> fx_batches_;
    std::vector<SpriteVertex> screen_vertices_;
    std::vector<QuadBatch> screen_batches_;
    uint32_t sprite_seq_ = 0;
    uint32_t mesh_seq_ = 0;
    Stats stats_;
    OverlayFn overlay_;
    std::string window_capture_path_;
};

} // namespace gamic
