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

// A static mesh vertex: position, normal, uv and color.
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

// A static mesh's CPU data (triangles: three indices each).
struct MeshData
{
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
};

// How to start the renderer.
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

// How a draw combines with what is behind it.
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

// One mesh draw (MeshRenderer): what to draw, where and how.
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

// The post-processing chain for the frame (PostProcess component).
struct PostSettings
{
    float bloom_strength = 0; // 0 = no bloom
    float bloom_threshold = 1;
    float bloom_radius = 1;
    bool output_srgb = false; // encode linear scene colors to sRGB for display
    uint32_t material = 0;    // game post shader (MaterialDesc::post), 0 = none
    float params[16] = {};
};

// A point light for lit 2D (screen space, virtual px).
struct PointLight2D
{
    Vec2 position;
    float height = 24; // above the picture plane, px: low lights graze, high ones fall straight on
    float radius = 120;
    GamicColor color{1, 1, 1, 1}; // rgb times a (intensity)
};

// The light lit 2D quads are shaded with (end_lit_2d). Directions are in screen space: +x right, +y down,
// +z out of the screen toward the viewer.
struct Light2D
{
    Vec3 sun_toward{-0.35f, -0.6f, 0.72f};   // toward the sun (normalised by the renderer)
    GamicColor sun{0.55f, 0.5f, 0.42f, 1};   // rgb times a
    GamicColor sky{0.6f, 0.62f, 0.62f, 1};   // ambient on surfaces facing up
    GamicColor ground{0.42f, 0.4f, 0.4f, 1}; // ambient on surfaces facing down
    GamicColor haze{0, 0, 0, 0};             // rgb: the air's colour; a: its share at plane 1
    float emissive_gain = 1.5f;              // glow maps' brightness (over 1 blooms)
    float bloom_strength = 0;                // 0: the frame's PostProcess bloom stands
    float bloom_threshold = 1;
    std::vector<PointLight2D> points;   // up to kMaxPointLights2D are used
    std::vector<uint32_t> palette;      // 0xRRGGBB; not empty: the lit frame is snapped to these colours
    GamicColor far_ambient{1, 1, 1, 0}; // rgb: the ambient's tint at plane 1 (a 0: none)
    GamicColor rim{0, 0, 0, 0};         // rgb times a: light on the silhouette edges that face the sun
    float rim_width = 0;                // px
    float shadow = 0;       // 0..1: the share of the sun a nearer surface of the play plane blocks
    float shadow_reach = 0; // px a shadow is thrown per unit of depth between caster and receiver
    float glow_spill = 0;   // how much glow lights what is near it
    float spill_radius = 0; // px
    float dapple = 0;       // 0..1: how much the sun is broken into patches (leaves overhead)
    float dapple_scale = 0; // px across a patch
    Vec2 world_origin;      // the world position of the screen's top-left: the patches stay on the world
    float time = 0;         // seconds: the patches' drift and the wind
    float dither = 0;       // ordered dither's amplitude per art pixel, before the palette snap
    int view = 0;           // GamicLitView: 0 = the lit frame; else one input of the light, unsnapped
};
constexpr uint32_t kMaxPointLights2D = 32;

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
    // Creates the device (or the null renderer when desc.use_gpu is false) and every built-in resource.
    // False with error set when no GPU device or shader could be created.
    bool init(const RendererDesc& desc, std::string* error);
    void shutdown();

    bool has_gpu() const { return device_ != nullptr; }
    int width() const { return width_; }
    // Change the virtual resolution (render targets are recreated; no-op when unchanged).
    void set_resolution(int width, int height);
    // Pixels per virtual pixel of the render targets (the window's pixels over the virtual resolution, so a
    // Retina window is sharp); screen-space drawing stays in virtual pixels. 1 headless.
    static constexpr float kMinRenderScale = 0.5f; // set_render_scale clamps to these
    static constexpr float kMaxRenderScale = 3.0f;
    void set_render_scale(float scale);
    float render_scale() const { return scale_; }
    // The share of the display image's pixels the 3D scene renders at (0.5..1; post scales it up). The UI is
    // unaffected: it always draws at the render scale.
    void set_scene_fraction(float fraction);
    float scene_fraction() const { return scene_fraction_; }
    // Graphics quality: multisample anti-aliasing of the scene pass (1 = off, 4 = 4x MSAA; WebGPU allows only
    // these) and the shadow map (0 = no shadows, 1 = 1024, 2 = 2048, 3 = 4096 px). Rebuilds what depends on
    // them.
    void set_graphics(int msaa, int shadow_quality);
    int msaa() const { return msaa_; }
    int shadow_quality() const { return shadow_quality_; }
    // Pixel art ("fit": "integer"): the display image is shown at the largest whole-number zoom that fits
    // the window, nearest-filtered (a window smaller than the image falls back to a fractional fit).
    void set_pixel_perfect(bool enabled) { pixel_perfect_ = enabled; }
    // Pixel art that fills the window ("fit": "pixel_fill"): the zoom may be a fraction, still
    // nearest-filtered
    void set_pixel_fill(bool enabled) { pixel_fill_ = enabled; }
    // UI documents sample their images nearest (pixel-art icons stay hard-edged when scaled; display.json
    // "pixel_ui").
    void set_ui_nearest(bool enabled) { ui_nearest_ = enabled; }
    bool pixel_perfect() const { return pixel_perfect_; }
    struct Rect
    {
        float x;
        float y;
        float w;
        float h;
    };
    // Where the display image lands in a window of this size (pixels).
    Rect display_rect(uint32_t window_width, uint32_t window_height) const;
    int pixel_width() const { return output_width_; }
    int pixel_height() const { return output_height_; }
    int height() const { return height_; }
    const wgpu::Device& device() const { return device_; }
    SDL_Window* window() const { return window_; }

    // Resource registration by asset id (ids are assigned by Assets; 0 = white / none).
    // Uploads (or replaces) a texture from RGBA8 pixels.
    void set_texture(uint32_t id, const uint8_t* rgba, int width, int height);
    void release_texture(uint32_t id); // frees the GPU texture; the id then draws as white
    // Re-uploads a rectangle of an existing texture (rgba points at its first pixel; row_bytes = source
    // stride).
    void update_texture(uint32_t id, int x, int y, int width, int height, const uint8_t* rgba,
                        uint32_t row_bytes);
    // Uploads (or replaces) a mesh's vertex and index buffers.
    void set_mesh(uint32_t id, const MeshData& mesh);
    // The same for a skinned mesh (with its morph target deltas).
    void set_skinned_mesh(uint32_t id, const SkinnedMeshData& mesh);
    // Compiles a material. On failure it logs/returns the error; draws with it fall back to magenta.
    bool set_material(uint32_t id, const MaterialDesc& desc, std::string* error);

    // Checks shader files (engine + materials) for changes and rebuilds (keeps old ones on error).
    void poll_shader_reload();

    // ---- frame building (between begin_frame and end_frame; everything is queued and drawn at end_frame)

    // Starts a frame with the camera and light; clears what the last frame queued.
    void begin_frame(const FrameParams& params);
    void set_clear_color(GamicColor color) { clear_color_ = color; }
    // Shader globals every material can read: up to 64 floats (16 vec4s).
    void set_globals(const float* values, uint32_t count);
    void set_post(const PostSettings& post) { post_ = post; }
    // Queues a mesh; draws with the same material, mesh, texture and order are batched into one call.
    void draw_mesh(const MeshDraw& draw);
    // Queues a world-space sprite: a size.x by size.y quad in the model's XY plane, uv_min..uv_max of the
    // texture (equal: the whole texture). order: low draws first.
    void draw_sprite(const Mat4& model, Vec2 size, GamicColor color, uint32_t texture, Vec2 uv_min,
                     Vec2 uv_max, int order);
    // Queues a debug line in world space (drawn over the scene, unlit).
    void debug_line(Vec3 a, Vec3 b, GamicColor color);
    // Queues effect quads (4 vertices each) in world space with HDR colors.
    void draw_fx_quads(const FxVertex* vertices, uint32_t quads, uint32_t texture, BlendMode blend);
    // Queues a screen rectangle: pos is its top-left in virtual px.
    void draw_rect(Vec2 pos, Vec2 size, GamicColor color, uint32_t texture);
    // Queues a screen quad by its corners (virtual px). linear = false samples nearest (pixel art).
    void draw_screen_quad(const Vec2 corners[4], const Vec2 uvs[4], GamicColor color, uint32_t texture,
                          BlendMode blend, bool linear = true);
    // Queues text in the built-in bitmap font; scale 1 is 8 px per character.
    void draw_text(Vec2 pos, float scale, GamicColor color, const char* text);
    // ---- lit 2D: screen quads queued between begin_lit_2d and end_lit_2d are drawn into a G-buffer (colour,
    // normal + occlusion, glow, plane) at the virtual resolution and lit in one pass into the HDR scene, so
    // bloom and the composite (with the palette snap) see them; screen quads after end_lit_2d and the UI
    // draw on top, unlit.
    // Starts the lit section of this frame's screen quads.
    void begin_lit_2d();
    // The plane (0 = the play plane, 1 = the farthest; the haze share and how little point lights reach),
    // how much light the next quads take (1 = lit, 0 = their colour as it is), their depth in the play plane
    // (0 = nearest; a nearer surface throws a shadow on a farther one) and how far, px, their swaying pixels
    // move in the wind.
    void set_lit_layer(float plane, float lit, float depth, float sway);
    // Ends the lit section and sets the light it is shaded with.
    void end_lit_2d(const Light2D& light);
    // The normal map (rg: x, y of the normal, 0.5 = 0, +y down; b: occlusion, 1 = none) and glow map (rgb)
    // drawn with a texture in lit 2D; 0 = flat and facing the viewer / no glow.
    void set_texture_maps(uint32_t texture, uint32_t normal, uint32_t emissive);
    // Retained UI geometry (RmlUi): drawn after screen quads, premultiplied alpha, optional
    // transform/scissor.
    // Uploads geometry RmlUi will draw many times; returns its handle.
    uint32_t ui_create_geometry(const UiVertex* vertices, uint32_t vertex_count, const int* indices,
                                uint32_t index_count);
    void ui_release_geometry(uint32_t geometry);
    // Queues retained geometry at translation (px). transform: optional; scissor: optional clip rect {x, y,
    // width, height}.
    void ui_draw(uint32_t geometry, Vec2 translation, uint32_t texture, const Mat4* transform,
                 const int* scissor);
    // The size draw_text would give this text.
    Vec2 measure_text(const char* text, float scale) const;

    // Optional hook to draw extra UI (e.g. ImGui) onto the window after the game image.
    using OverlayFn = std::function<void(const wgpu::RenderPassEncoder& pass)>;
    void set_overlay(OverlayFn draw) { overlay_ = std::move(draw); }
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
    // A lit 2D quad corner: screen position, uv, colour, and its layer (plane, lit, mirrored x, mirrored y)
    struct LitVertex
    {
        float x;
        float y;
        float u;
        float v;
        uint32_t rgba;
        float plane;
        float lit;
        float flip_x; // -1 when the texture is drawn mirrored: its normals' x turn over
        float flip_y;
        float depth; // in the play plane, 0 = nearest
        float sway;  // px the swaying pixels move
        float time;  // seconds (the wind), set when the frame is drawn
        float unused;
    };
    struct LitBatch
    {
        uint32_t texture;
        bool additive;
        uint32_t first_quad;
        uint32_t quad_count;
    };
    struct TextureMaps
    {
        uint32_t normal = 0;
        uint32_t emissive = 0;
    };
    struct SpriteCmd
    {
        int order;
        uint32_t sequence;
        uint32_t texture;
        SpriteVertex vertices[4];
    };
    struct MeshCmd
    {
        MeshDraw draw;      // draw.joints is not used after draw_mesh
        int32_t joint_slot; // index into joint_data_ (in units of kMaxJoints), -1 = none
        uint32_t sequence;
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
        wgpu::RenderPipeline lit_alpha; // lit 2D quads into the G-buffer
        wgpu::RenderPipeline lit_add;   // additive lit 2D quads: glow only
        wgpu::RenderPipeline lit_resolve;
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
        bool clipped; // drawn only inside the scissor rect below (render pixels)
        int scissor_x;
        int scissor_y;
        int scissor_width;
        int scissor_height;
    };
    struct ShaderFile
    {
        std::string name;
        std::filesystem::file_time_type mtime{};
    };
    static constexpr int kBloomLevels = 5;

    // renderer_device.cpp: device, surface, readback. renderer_resources.cpp: buffers, layouts, targets,
    // textures.
    bool create_device(const RendererDesc& desc, std::string* error);
    bool create_static_resources(std::string* error);
    bool request_adapter(std::string& message); // false: message says why
    bool request_device(std::string& message);  // false: message says why
    void log_gpu(const RendererDesc& desc);
    bool choose_surface_format(); // false when the surface offers none
    void create_samplers();
    void create_group_layouts();
    void create_uniforms();
    void create_defaults();
    void create_size_targets();
    wgpu::Texture make_target(wgpu::TextureFormat format, wgpu::TextureUsage usage, uint32_t width,
                              uint32_t height, const char* label, int samples = 1);
    void create_texture(uint32_t id, const uint8_t* pixels, int width, int height);
    wgpu::Buffer create_buffer(wgpu::BufferUsage usage, const void* data, uint64_t bytes, const char* label);
    void ensure_buffer(wgpu::Buffer& buffer, uint64_t& capacity, uint64_t bytes, wgpu::BufferUsage usage,
                       const char* label);
    wgpu::BindGroup make_group(const wgpu::BindGroupLayout& layout,
                               std::initializer_list<wgpu::BindGroupEntry> entries);
    bool wait(const wgpu::Future& future);
    bool read_texture(const wgpu::Texture& texture, uint32_t width, uint32_t height,
                      std::vector<uint8_t>& rgba);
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
    bool build_material(GpuMaterial& material, std::string* error);
    void build_material_skinned(GpuMaterial& material, const std::string& body,
                                const wgpu::PipelineLayout& layout);
    std::string load_shader_source(const std::string& name, std::string* error) const;
    wgpu::ShaderModule compile(const std::string& source, const std::string& label, int prelude_lines,
                               std::string* error);
    // The engine's own shader modules (engine/shaders), one per file.
    struct EngineShaders
    {
        wgpu::ShaderModule mesh;
        wgpu::ShaderModule shadow;
        wgpu::ShaderModule sprite;
        wgpu::ShaderModule line;
        wgpu::ShaderModule fx;
        wgpu::ShaderModule blit;
        wgpu::ShaderModule post;
        wgpu::ShaderModule ui;
        wgpu::ShaderModule lit2d;
    };
    bool compile_engine_shaders(EngineShaders& shaders, std::string& message);
    void create_scene_pipelines(const EngineShaders& shaders, Pipelines& pipelines);
    void create_screen_pipelines(const EngineShaders& shaders, Pipelines& pipelines);
    wgpu::PipelineLayout pipeline_layout(std::initializer_list<wgpu::BindGroupLayout> groups);
    // Ends the validation error scope pushed before creating something. False (message says why) when
    // anything in it failed.
    bool pop_errors(std::string& message);
    static wgpu::VertexBufferLayout sprite_vertices();
    static wgpu::VertexBufferLayout line_vertices();

    // renderer.cpp / renderer_submit.cpp: frame building and submission
    void push_screen_quad(uint32_t texture, BlendMode blend, bool linear, const SpriteVertex corners[4]);
    const GpuTexture& texture_or_white(uint32_t id) const;
    void build_mesh_batches(std::vector<uint8_t>& instances);
    void draw_mesh_batches(const wgpu::RenderPassEncoder& pass, bool shadow_pass);
    // end_frame's steps (renderer_submit.cpp), in order.
    // Where each kind of vertex sits in vertex_buffer_ this frame (byte offsets and sizes).
    struct FrameVertices
    {
        std::vector<QuadBatch> world_batches; // world sprites, sorted and batched by texture
        uint64_t world_bytes = 0;             // at offset 0
        uint64_t screen_offset = 0;
        uint64_t screen_bytes = 0;
        uint64_t line_offset = 0;
        uint64_t line_bytes = 0;
        uint64_t fx_offset = 0;
        uint64_t fx_bytes = 0;
    };
    // An offscreen copy of what the window shows, for a requested window capture.
    struct WindowCapture
    {
        wgpu::Texture texture;
        uint32_t width = 0;
        uint32_t height = 0;
    };
    // One fullscreen pass of the post chain: reads source (and second), draws into target.
    struct PostPass
    {
        const wgpu::RenderPipeline* pipeline;
        wgpu::TextureView target;
        wgpu::TextureView source;
        wgpu::TextureView second;
        uint32_t uniform_offset;
        bool clear;
    };
    FrameVertices upload_vertices();
    Mat4 light_view_proj() const;
    bool upload_frame_uniforms(const Mat4& view_proj); // returns whether the shadow pass runs
    void upload_instances();
    void upload_ui_uniforms();
    void draw_shadow_pass(const wgpu::CommandEncoder& encoder);
    void draw_scene_pass(const wgpu::CommandEncoder& encoder, const FrameVertices& vertices);
    void draw_screen_pass(const wgpu::CommandEncoder& encoder, const FrameVertices& vertices);
    void draw_quads(const wgpu::RenderPassEncoder& pass, const std::vector<QuadBatch>& batches,
                    uint64_t offset, uint64_t bytes, uint32_t camera_offset,
                    const wgpu::RenderPipeline& alpha, const wgpu::RenderPipeline& additive);
    void draw_ui(const wgpu::RenderPassEncoder& pass);
    // renderer_lit2d.cpp: lit 2D's targets, layouts, pipelines, passes and the palette's lookup table
    void create_lit_layouts();
    void create_lit_targets();
    void create_lit_defaults();
    void create_lit_pipelines(const EngineShaders& shaders, Pipelines& pipelines);
    void push_lit_quad(uint32_t texture, BlendMode blend, const SpriteVertex corners[4]);
    void draw_lit_pass(const wgpu::CommandEncoder& encoder); // G-buffer, then light into the scene target
    void update_palette_lut();                               // rebuilds lut_ when the palette changed
    const wgpu::BindGroup& lit_group(uint32_t texture);
    void run_post(const wgpu::CommandEncoder& encoder);
    std::vector<PostPass> post_passes(bool post_material, std::vector<uint8_t>& uniforms);
    void run_post_material(const wgpu::CommandEncoder& encoder);
    bool present_window(const wgpu::CommandEncoder& encoder, WindowCapture& capture);
    void present(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& target, uint32_t width,
                 uint32_t height);
    bool write_screenshot(const std::string& path);
    bool write_window_capture(const WindowCapture& capture);

    bool lit_open_ = false;  // between begin_lit_2d and end_lit_2d
    bool lit_frame_ = false; // end_lit_2d was called this frame
    float lit_plane_ = 0;
    float lit_amount_ = 1;
    float lit_depth_ = 0.5f;
    float lit_sway_ = 0;
    Light2D light2d_;
    std::vector<LitVertex> lit_vertices_;
    std::vector<LitBatch> lit_batches_;
    std::vector<TextureMaps> texture_maps_;   // by texture id
    std::vector<wgpu::BindGroup> lit_groups_; // by texture id: colour + its maps (rebuilt when they change)
    wgpu::Buffer lit_vertex_buffer_;
    uint64_t lit_vertex_capacity_ = 0;
    wgpu::Buffer lit_uniforms_;
    wgpu::BindGroupLayout bgl_lit_tex_, bgl_lit_resolve_;
    wgpu::Texture g_albedo_, g_normal_, g_emissive_, g_params_;
    wgpu::TextureView g_albedo_view_, g_normal_view_, g_emissive_view_, g_params_view_;
    wgpu::Texture flat_normal_, no_glow_; // what a texture without maps is drawn with
    wgpu::TextureView flat_normal_view_, no_glow_view_;
    wgpu::Texture lut_; // the palette's nearest colours: 32 x 32 x 32 laid out as 1024 x 32
    wgpu::TextureView lut_view_;
    std::vector<uint32_t> lut_palette_; // the palette lut_ was built from
    bool snap_ = false;                 // this frame's composite snaps to the palette

    int width_ = 1280;
    int height_ = 720;
    float scale_ = 1;
    int msaa_ = 1;
    int shadow_quality_ = 2;
    uint32_t shadow_size_ = 2048;
    void create_shadow_map();
    int output_width_ = 1280; // display image size: the virtual size times scale_
    int output_height_ = 720;
    float scene_fraction_ = 1;
    int scene_width_ = 1280; // scene target size: the display image times scene_fraction_
    int scene_height_ = 720;
    std::string shader_dir_;
    SDL_Window* window_ = nullptr;

    wgpu::Instance instance_;
    wgpu::Adapter adapter_;
    wgpu::Device device_;
    wgpu::Queue queue_;
    wgpu::Surface surface_;
    wgpu::TextureFormat surface_format_ = wgpu::TextureFormat::Undefined;
    uint32_t surface_width_ = 0;
    uint32_t surface_height_ = 0;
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
    uint32_t bloom_width_[kBloomLevels] = {};
    uint32_t bloom_height_[kBloomLevels] = {};
    wgpu::BindGroup output_blit_group_;
    wgpu::BindGroup output_blit_nearest_group_;
    bool pixel_perfect_ = false;
    bool pixel_fill_ = false;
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
