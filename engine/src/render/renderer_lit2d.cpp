// Renderer: lit 2D (see renderer.h and engine/shaders/lit2d.wgsl). Screen quads queued between begin_lit_2d
// and end_lit_2d go to a G-buffer at the virtual resolution instead of the display image; one pass lights it
// into the HDR scene target. The palette's lookup table, used by the composite's snap, is built here too.
#include "render/renderer.h"
#include "render/renderer_internal.h"

#include <algorithm>
#include <cstring>

namespace gamic {
namespace {

constexpr wgpu::TextureFormat kLitColourFormat = wgpu::TextureFormat::RGBA8Unorm;
constexpr wgpu::TextureFormat kLitNormalFormat = wgpu::TextureFormat::RGBA8Unorm;
constexpr wgpu::TextureFormat kLitGlowFormat = wgpu::TextureFormat::RGBA16Float;
constexpr wgpu::TextureFormat kLitParamsFormat = wgpu::TextureFormat::RGBA8Unorm;
constexpr uint32_t kLitTargets = 4;

wgpu::BindGroupEntry view_binding(uint32_t binding, const wgpu::TextureView& view)
{
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.textureView = view;
    return entry;
}

wgpu::BindGroupEntry sampler_binding(uint32_t binding, const wgpu::Sampler& sampler)
{
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.sampler = sampler;
    return entry;
}

wgpu::BindGroupLayoutEntry texture_entry(uint32_t binding, wgpu::TextureSampleType type)
{
    wgpu::BindGroupLayoutEntry entry;
    entry.binding = binding;
    entry.visibility = wgpu::ShaderStage::Fragment;
    entry.texture.sampleType = type;
    entry.texture.viewDimension = wgpu::TextureViewDimension::e2D;
    return entry;
}

// A 1 x 1 texture of one colour (what a texture without its own maps is drawn with).
wgpu::Texture solid_texture(const wgpu::Device& device, const wgpu::Queue& queue, const uint8_t rgba[4],
                            const char* label)
{
    wgpu::TextureDescriptor desc;
    desc.label = label;
    desc.size = {1, 1, 1};
    desc.format = wgpu::TextureFormat::RGBA8Unorm;
    desc.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
    wgpu::Texture texture = device.CreateTexture(&desc);
    wgpu::TexelCopyTextureInfo dst;
    dst.texture = texture;
    wgpu::TexelCopyBufferLayout src;
    src.bytesPerRow = 4;
    src.rowsPerImage = 1;
    queue.WriteTexture(&dst, rgba, 4, &src, &desc.size);
    return texture;
}

float channel(uint32_t rgb, int shift)
{
    return static_cast<float>((rgb >> shift) & 0xffu);
}

} // namespace

void Renderer::create_lit_layouts()
{
    auto layout = [&](std::initializer_list<wgpu::BindGroupLayoutEntry> entries, const char* label)
    {
        std::vector<wgpu::BindGroupLayoutEntry> list(entries);
        wgpu::BindGroupLayoutDescriptor layout_desc;
        layout_desc.label = label;
        layout_desc.entryCount = list.size();
        layout_desc.entries = list.data();
        return device_.CreateBindGroupLayout(&layout_desc);
    };
    using Sample = wgpu::TextureSampleType;
    wgpu::BindGroupLayoutEntry sampler;
    sampler.binding = 3;
    sampler.visibility = wgpu::ShaderStage::Fragment;
    sampler.sampler.type = wgpu::SamplerBindingType::Filtering;
    bgl_lit_tex_ = layout({texture_entry(0, Sample::Float), texture_entry(1, Sample::Float),
                           texture_entry(2, Sample::Float), sampler},
                          "lit 2D quad");
    wgpu::BindGroupLayoutEntry uniforms;
    uniforms.binding = 4;
    uniforms.visibility = wgpu::ShaderStage::Fragment;
    uniforms.buffer.type = wgpu::BufferBindingType::Uniform;
    uniforms.buffer.minBindingSize = sizeof(Lit2DUniforms);
    bgl_lit_resolve_ = layout(
        {texture_entry(0, Sample::UnfilterableFloat), texture_entry(1, Sample::UnfilterableFloat),
         texture_entry(2, Sample::UnfilterableFloat), texture_entry(3, Sample::UnfilterableFloat), uniforms},
        "lit 2D light");
    lit_uniforms_ = create_buffer(wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst, nullptr,
                                  sizeof(Lit2DUniforms), "lit 2D light");
}

// The G-buffer, at the virtual resolution: one texel per art pixel.
void Renderer::create_lit_targets()
{
    using Usage = wgpu::TextureUsage;
    const auto width = static_cast<uint32_t>(width_);
    const auto height = static_cast<uint32_t>(height_);
    const auto usage = Usage::RenderAttachment | Usage::TextureBinding;
    g_albedo_ = make_target(kLitColourFormat, usage, width, height, "lit 2D colour");
    g_normal_ = make_target(kLitNormalFormat, usage, width, height, "lit 2D normal");
    g_emissive_ = make_target(kLitGlowFormat, usage, width, height, "lit 2D glow");
    g_params_ = make_target(kLitParamsFormat, usage, width, height, "lit 2D layer");
    g_albedo_view_ = g_albedo_.CreateView();
    g_normal_view_ = g_normal_.CreateView();
    g_emissive_view_ = g_emissive_.CreateView();
    g_params_view_ = g_params_.CreateView();
}

void Renderer::create_lit_defaults()
{
    const uint8_t flat[4] = {128, 128, 255, 255}; // facing the viewer, no occlusion
    const uint8_t dark[4] = {0, 0, 0, 255};
    flat_normal_ = solid_texture(device_, queue_, flat, "flat normal");
    no_glow_ = solid_texture(device_, queue_, dark, "no glow");
    flat_normal_view_ = flat_normal_.CreateView();
    no_glow_view_ = no_glow_.CreateView();
    const uint8_t white[4] = {255, 255, 255, 255};
    lut_ = solid_texture(device_, queue_, white, "palette lookup (none)");
    lut_view_ = lut_.CreateView();
    lut_palette_.clear();
}

void Renderer::create_lit_pipelines(const EngineShaders& shaders, Pipelines& pipelines)
{
    static const wgpu::VertexAttribute kAttributes[] = {
        {nullptr, wgpu::VertexFormat::Float32x2, offsetof(LitVertex, x), 0},
        {nullptr, wgpu::VertexFormat::Float32x2, offsetof(LitVertex, u), 1},
        {nullptr, wgpu::VertexFormat::Unorm8x4, offsetof(LitVertex, rgba), 2},
        {nullptr, wgpu::VertexFormat::Float32x4, offsetof(LitVertex, plane), 3},
        {nullptr, wgpu::VertexFormat::Float32x4, offsetof(LitVertex, depth), 4}};
    wgpu::VertexBufferLayout vertices;
    vertices.arrayStride = sizeof(LitVertex);
    vertices.attributeCount = 5;
    vertices.attributes = kAttributes;
    const wgpu::PipelineLayout quad_layout = pipeline_layout({bgl_camera_, bgl_lit_tex_});
    const wgpu::PipelineLayout resolve_layout = pipeline_layout({bgl_lit_resolve_});

    wgpu::BlendState over;
    over.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::SrcAlpha,
                  wgpu::BlendFactor::OneMinusSrcAlpha};
    over.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One, wgpu::BlendFactor::OneMinusSrcAlpha};
    wgpu::BlendState add;
    add.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One, wgpu::BlendFactor::One};
    add.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::Zero, wgpu::BlendFactor::One};
    wgpu::BlendState premultiplied;
    premultiplied.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One,
                           wgpu::BlendFactor::OneMinusSrcAlpha};
    premultiplied.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One,
                           wgpu::BlendFactor::OneMinusSrcAlpha};
    const wgpu::TextureFormat formats[kLitTargets] = {kLitColourFormat, kLitNormalFormat, kLitGlowFormat,
                                                      kLitParamsFormat};

    auto quad_pipeline = [&](const char* label, const char* entry, bool additive)
    {
        wgpu::ColorTargetState targets[kLitTargets];
        for (uint32_t target = 0; target < kLitTargets; ++target)
        {
            targets[target].format = formats[target];
            targets[target].blend = &over;
            if (additive)
            {
                // an additive quad touches the glow target only
                targets[target].blend = target == 2 ? &add : nullptr;
                targets[target].writeMask =
                    target == 2 ? wgpu::ColorWriteMask::All : wgpu::ColorWriteMask::None;
            }
        }
        wgpu::FragmentState fragment;
        fragment.module = shaders.lit2d;
        fragment.entryPoint = entry;
        fragment.targetCount = kLitTargets;
        fragment.targets = targets;
        wgpu::RenderPipelineDescriptor desc;
        desc.label = label;
        desc.layout = quad_layout;
        desc.vertex.module = shaders.lit2d;
        desc.vertex.entryPoint = "vs_quad";
        desc.vertex.bufferCount = 1;
        desc.vertex.buffers = &vertices;
        desc.primitive.topology = wgpu::PrimitiveTopology::TriangleList;
        desc.fragment = &fragment;
        return device_.CreateRenderPipeline(&desc);
    };
    pipelines.lit_alpha = quad_pipeline("lit 2D quads", "fs_quad", false);
    pipelines.lit_add = quad_pipeline("lit 2D additive quads", "fs_quad_add", true);

    wgpu::ColorTargetState scene;
    scene.format = kSceneFormat;
    scene.blend = &premultiplied;
    wgpu::FragmentState fragment;
    fragment.module = shaders.lit2d;
    fragment.entryPoint = "fs_resolve";
    fragment.targetCount = 1;
    fragment.targets = &scene;
    wgpu::RenderPipelineDescriptor desc;
    desc.label = "lit 2D light";
    desc.layout = resolve_layout;
    desc.vertex.module = shaders.lit2d;
    desc.vertex.entryPoint = "vs_full";
    desc.primitive.topology = wgpu::PrimitiveTopology::TriangleList;
    desc.fragment = &fragment;
    pipelines.lit_resolve = device_.CreateRenderPipeline(&desc);
}

void Renderer::begin_lit_2d()
{
    lit_open_ = true;
    lit_plane_ = 0;
    lit_amount_ = 1;
    lit_depth_ = 0.5f;
    lit_sway_ = 0;
}

void Renderer::set_lit_layer(float plane, float lit, float depth, float sway)
{
    lit_plane_ = std::clamp(plane, 0.0f, 1.0f);
    lit_amount_ = std::clamp(lit, 0.0f, 1.0f);
    lit_depth_ = std::clamp(depth, 0.0f, 1.0f);
    lit_sway_ = std::max(sway, 0.0f);
}

void Renderer::end_lit_2d(const Light2D& light)
{
    if (!lit_open_)
    {
        return;
    }
    lit_open_ = false;
    lit_frame_ = true;
    light2d_ = light;
}

void Renderer::set_texture_maps(uint32_t texture, uint32_t normal, uint32_t emissive)
{
    if (texture_maps_.size() <= texture)
    {
        texture_maps_.resize(texture + 1);
    }
    texture_maps_[texture] = {normal, emissive};
    if (texture < lit_groups_.size())
    {
        lit_groups_[texture] = nullptr;
    }
}

// The quad's corners as lit vertices; a texture drawn mirrored (its uv running against the screen) has its
// normals turned over on that axis.
void Renderer::push_lit_quad(uint32_t texture, BlendMode blend, const SpriteVertex corners[4])
{
    if (lit_vertices_.size() / 4 >= kMaxQuads)
    {
        return;
    }
    const float across = (corners[1].x - corners[0].x) * (corners[1].u - corners[0].u);
    const float down = (corners[3].y - corners[0].y) * (corners[3].v - corners[0].v);
    const float flip_x = across < 0 ? -1.0f : 1.0f;
    const float flip_y = down < 0 ? -1.0f : 1.0f;
    const bool additive = blend == BlendMode::Additive;
    auto quad = static_cast<uint32_t>(lit_vertices_.size() / 4);
    if (lit_batches_.empty() || lit_batches_.back().texture != texture ||
        lit_batches_.back().additive != additive)
    {
        lit_batches_.push_back({texture, additive, quad, 0});
    }
    lit_batches_.back().quad_count++;
    for (int corner = 0; corner < 4; ++corner)
    {
        const SpriteVertex& from = corners[corner];
        lit_vertices_.push_back({from.x, from.y, from.u, from.v, from.rgba, lit_plane_, lit_amount_, flip_x,
                                 flip_y, lit_depth_, lit_sway_, 0, 0});
    }
}

const wgpu::BindGroup& Renderer::lit_group(uint32_t texture)
{
    if (lit_groups_.size() <= texture)
    {
        lit_groups_.resize(texture + 1);
    }
    wgpu::BindGroup& group = lit_groups_[texture];
    if (!group)
    {
        const TextureMaps maps = texture < texture_maps_.size() ? texture_maps_[texture] : TextureMaps{};
        auto view_of = [&](uint32_t id, const wgpu::TextureView& fallback)
        {
            if (id != 0 && id < textures_.size() && textures_[id].texture)
            {
                return textures_[id].texture.CreateView();
            }
            return fallback;
        };
        const wgpu::TextureView colour = texture_or_white(texture).texture.CreateView();
        group = make_group(bgl_lit_tex_,
                           {view_binding(0, colour), view_binding(1, view_of(maps.normal, flat_normal_view_)),
                            view_binding(2, view_of(maps.emissive, no_glow_view_)),
                            sampler_binding(3, sampler_nearest_)});
    }
    return group;
}

// The lit quads into the G-buffer, then the light pass blends them, lit, over the scene target.
void Renderer::draw_lit_pass(const wgpu::CommandEncoder& encoder)
{
    if (!lit_frame_ || lit_vertices_.empty())
    {
        return;
    }
    for (LitVertex& vertex : lit_vertices_)
    {
        vertex.time = light2d_.time; // the wind's clock, known only now the frame's light is set
    }
    const uint64_t bytes = lit_vertices_.size() * sizeof(LitVertex);
    ensure_buffer(lit_vertex_buffer_, lit_vertex_capacity_, bytes,
                  wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst, "lit 2D quads");
    queue_.WriteBuffer(lit_vertex_buffer_, 0, lit_vertices_.data(), bytes);

    wgpu::RenderPassColorAttachment attachments[kLitTargets];
    const wgpu::TextureView* views[kLitTargets] = {&g_albedo_view_, &g_normal_view_, &g_emissive_view_,
                                                   &g_params_view_};
    for (uint32_t target = 0; target < kLitTargets; ++target)
    {
        attachments[target].view = *views[target];
        attachments[target].loadOp = wgpu::LoadOp::Clear;
        attachments[target].storeOp = wgpu::StoreOp::Store;
        attachments[target].clearValue = {0, 0, 0, 0};
    }
    wgpu::RenderPassDescriptor pass_desc;
    pass_desc.colorAttachmentCount = kLitTargets;
    pass_desc.colorAttachments = attachments;
    {
        wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_desc);
        const auto camera_offset = static_cast<uint32_t>(kUniformStride);
        pass.SetBindGroup(0, camera_group_, 1, &camera_offset);
        pass.SetVertexBuffer(0, lit_vertex_buffer_, 0, bytes);
        pass.SetIndexBuffer(quad_index_buffer_, wgpu::IndexFormat::Uint32);
        bool additive_bound = false;
        pass.SetPipeline(pipes_.lit_alpha);
        for (const LitBatch& batch : lit_batches_)
        {
            if (batch.additive != additive_bound)
            {
                pass.SetPipeline(batch.additive ? pipes_.lit_add : pipes_.lit_alpha);
                additive_bound = batch.additive;
            }
            pass.SetBindGroup(1, lit_group(batch.texture));
            pass.DrawIndexed(batch.quad_count * 6, 1, batch.first_quad * 6, 0, 0);
            stats_.draw_calls++;
        }
        pass.End();
    }

    Lit2DUniforms values{};
    const Light2D& light = light2d_;
    const float toward[4] = {light.sun_toward.x, light.sun_toward.y, light.sun_toward.z, 0};
    std::memcpy(values.sun_toward, toward, sizeof(toward));
    auto put = [](float out[4], GamicColor color, bool scaled)
    {
        const float gain = scaled ? color.a : 1.0f;
        out[0] = color.r * gain;
        out[1] = color.g * gain;
        out[2] = color.b * gain;
        out[3] = color.a;
    };
    put(values.sun, light.sun, true);
    put(values.sky, light.sky, false);
    put(values.ground, light.ground, false);
    put(values.haze, light.haze, false);
    const auto count = static_cast<uint32_t>(std::min<size_t>(light.points.size(), kMaxPointLights2D));
    values.params[0] = static_cast<float>(count);
    values.params[1] = light.emissive_gain;
    values.params[2] = static_cast<float>(width_);
    values.params[3] = static_cast<float>(height_);
    put(values.far_ambient, light.far_ambient, false);
    put(values.rim, light.rim, true);
    values.rim[3] = light.rim_width;
    const float shading[4] = {light.shadow, light.shadow_reach, light.glow_spill, light.spill_radius};
    std::memcpy(values.shading, shading, sizeof(shading));
    const float dapple[4] = {light.dapple, light.dapple_scale, light.world_origin.x, light.world_origin.y};
    std::memcpy(values.dapple, dapple, sizeof(dapple));
    const float misc[4] = {light.time, static_cast<float>(light.view), light.dither, 0};
    std::memcpy(values.misc, misc, sizeof(misc));
    for (uint32_t index = 0; index < count; ++index)
    {
        const PointLight2D& point = light.points[index];
        float* out = values.points[index];
        out[0] = point.position.x;
        out[1] = point.position.y;
        out[2] = point.height;
        out[3] = point.radius;
        out[4] = point.color.r * point.color.a;
        out[5] = point.color.g * point.color.a;
        out[6] = point.color.b * point.color.a;
    }
    queue_.WriteBuffer(lit_uniforms_, 0, &values, sizeof(values));
    wgpu::BindGroupEntry uniforms;
    uniforms.binding = 4;
    uniforms.buffer = lit_uniforms_;
    uniforms.size = sizeof(Lit2DUniforms);
    const wgpu::BindGroup group = make_group(
        bgl_lit_resolve_, {view_binding(0, g_albedo_view_), view_binding(1, g_normal_view_),
                           view_binding(2, g_emissive_view_), view_binding(3, g_params_view_), uniforms});
    wgpu::RenderPassColorAttachment scene;
    scene.view = scene_view_;
    scene.loadOp = wgpu::LoadOp::Load;
    scene.storeOp = wgpu::StoreOp::Store;
    wgpu::RenderPassDescriptor scene_desc;
    scene_desc.colorAttachmentCount = 1;
    scene_desc.colorAttachments = &scene;
    wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&scene_desc);
    pass.SetPipeline(pipes_.lit_resolve);
    pass.SetBindGroup(0, group);
    pass.Draw(3);
    pass.End();
    stats_.draw_calls++;
}

// The palette's nearest colour for every 32-step colour, as 32 slices of 32 x 32 (red across a slice, green
// down it, blue the slice). Nearest by a weighted distance close to how the eye ranks colour differences.
void Renderer::update_palette_lut()
{
    snap_ =
        lit_frame_ && !light2d_.palette.empty() && light2d_.view == 0; // the views show the light unsnapped
    if (!snap_ || light2d_.palette == lut_palette_)
    {
        return;
    }
    lut_palette_ = light2d_.palette;
    std::vector<uint8_t> pixels(size_t(kLutSide) * kLutSide * kLutSide * 4);
    for (uint32_t blue = 0; blue < kLutSide; ++blue)
    {
        for (uint32_t green = 0; green < kLutSide; ++green)
        {
            for (uint32_t red = 0; red < kLutSide; ++red)
            {
                const float step = 255.0f / static_cast<float>(kLutSide - 1);
                const float red_value = static_cast<float>(red) * step;
                const float green_value = static_cast<float>(green) * step;
                const float blue_value = static_cast<float>(blue) * step;
                uint32_t best = lut_palette_[0];
                float best_distance = 1e30f;
                for (const uint32_t colour : lut_palette_)
                {
                    const float off_red = channel(colour, 16) - red_value;
                    const float off_green = channel(colour, 8) - green_value;
                    const float off_blue = channel(colour, 0) - blue_value;
                    const float mean = (channel(colour, 16) + red_value) * 0.5f;
                    const float distance = (2.0f + mean / 256.0f) * off_red * off_red +
                                           4.0f * off_green * off_green +
                                           (2.0f + (255.0f - mean) / 256.0f) * off_blue * off_blue;
                    if (distance < best_distance)
                    {
                        best_distance = distance;
                        best = colour;
                    }
                }
                uint8_t* out =
                    pixels.data() + (size_t(green) * kLutSide * kLutSide + blue * kLutSide + red) * 4;
                out[0] = static_cast<uint8_t>((best >> 16) & 0xffu);
                out[1] = static_cast<uint8_t>((best >> 8) & 0xffu);
                out[2] = static_cast<uint8_t>(best & 0xffu);
                out[3] = 255;
            }
        }
    }
    wgpu::TextureDescriptor desc;
    desc.label = "palette lookup";
    desc.size = {kLutSide * kLutSide, kLutSide, 1};
    desc.format = wgpu::TextureFormat::RGBA8Unorm;
    desc.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
    lut_ = device_.CreateTexture(&desc);
    wgpu::TexelCopyTextureInfo dst;
    dst.texture = lut_;
    wgpu::TexelCopyBufferLayout src;
    src.bytesPerRow = kLutSide * kLutSide * 4;
    src.rowsPerImage = kLutSide;
    queue_.WriteTexture(&dst, pixels.data(), pixels.size(), &src, &desc.size);
    lut_view_ = lut_.CreateView();
}

} // namespace gamic
