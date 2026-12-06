// Renderer: GPU resources that outlive frames: buffers, bind groups and their layouts, samplers, render
// targets (recreated on resolution, render scale and MSAA changes), textures and the shadow map.
// Device and surface: renderer_device.cpp.
#include "render/renderer.h"
#include "render/renderer_internal.h"

#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gamic {

wgpu::Buffer Renderer::create_buffer(wgpu::BufferUsage usage, const void* data, uint64_t bytes,
                                     const char* label)
{
    wgpu::BufferDescriptor buffer_desc;
    buffer_desc.label = label;
    buffer_desc.usage = usage | wgpu::BufferUsage::CopyDst;
    buffer_desc.size = (bytes + 3) & ~uint64_t{3};
    wgpu::Buffer buffer = device_.CreateBuffer(&buffer_desc);
    if (data && bytes)
    {
        // WriteBuffer sizes must be multiples of 4: pad a copy instead of reading past the caller's data.
        const auto size = static_cast<size_t>(bytes);
        const auto padded = static_cast<size_t>(buffer_desc.size);
        if (size == padded)
        {
            queue_.WriteBuffer(buffer, 0, data, size);
        }
        else
        {
            std::vector<uint8_t> copy(padded, 0);
            std::memcpy(copy.data(), data, size);
            queue_.WriteBuffer(buffer, 0, copy.data(), padded);
        }
    }
    return buffer;
}

void Renderer::ensure_buffer(wgpu::Buffer& buffer, uint64_t& capacity, uint64_t bytes,
                             wgpu::BufferUsage usage, const char* label)
{
    if (buffer && bytes <= capacity)
    {
        return;
    }
    capacity = std::max<uint64_t>(bytes, capacity * 2);
    capacity = (capacity + 255) & ~uint64_t{255};
    buffer = create_buffer(usage, nullptr, capacity, label);
}

wgpu::BindGroup Renderer::make_group(const wgpu::BindGroupLayout& layout,
                                     std::initializer_list<wgpu::BindGroupEntry> entries)
{
    std::vector<wgpu::BindGroupEntry> list(entries);
    wgpu::BindGroupDescriptor group_desc;
    group_desc.layout = layout;
    group_desc.entryCount = list.size();
    group_desc.entries = list.data();
    return device_.CreateBindGroup(&group_desc);
}

namespace {
wgpu::BindGroupEntry buffer_entry(uint32_t binding, const wgpu::Buffer& buffer, uint64_t size)
{
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.buffer = buffer;
    entry.size = size;
    return entry;
}

wgpu::BindGroupEntry view_entry(uint32_t binding, const wgpu::TextureView& view)
{
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.textureView = view;
    return entry;
}

wgpu::BindGroupEntry sampler_entry(uint32_t binding, const wgpu::Sampler& sampler)
{
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.sampler = sampler;
    return entry;
}

// Bind group layout entries (see the @group/@binding declarations in engine/shaders/*.wgsl).
wgpu::BindGroupLayoutEntry uniform_slot(uint32_t binding, wgpu::ShaderStage visibility, uint64_t size,
                                        bool dynamic)
{
    wgpu::BindGroupLayoutEntry entry;
    entry.binding = binding;
    entry.visibility = visibility;
    entry.buffer.type = wgpu::BufferBindingType::Uniform;
    entry.buffer.hasDynamicOffset = dynamic;
    entry.buffer.minBindingSize = size;
    return entry;
}

wgpu::BindGroupLayoutEntry storage_slot(uint32_t binding, wgpu::ShaderStage visibility)
{
    wgpu::BindGroupLayoutEntry entry;
    entry.binding = binding;
    entry.visibility = visibility;
    entry.buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;
    return entry;
}

wgpu::BindGroupLayoutEntry texture_slot(uint32_t binding, wgpu::TextureSampleType type)
{
    wgpu::BindGroupLayoutEntry entry;
    entry.binding = binding;
    entry.visibility = wgpu::ShaderStage::Fragment;
    entry.texture.sampleType = type;
    entry.texture.viewDimension = wgpu::TextureViewDimension::e2D;
    return entry;
}

wgpu::BindGroupLayoutEntry sampler_slot(uint32_t binding, wgpu::SamplerBindingType type)
{
    wgpu::BindGroupLayoutEntry entry;
    entry.binding = binding;
    entry.visibility = wgpu::ShaderStage::Fragment;
    entry.sampler.type = type;
    return entry;
}

// The shadow map's side in texels for a quality setting (0 keeps a small map, unused).
uint32_t shadow_map_size(int quality)
{
    if (quality <= 1)
    {
        return 1024u;
    }
    return quality == 2 ? 2048u : 4096u;
}
} // namespace

wgpu::Texture Renderer::make_target(wgpu::TextureFormat format, wgpu::TextureUsage usage, uint32_t width,
                                    uint32_t height, const char* label, int samples)
{
    wgpu::TextureDescriptor texture_desc;
    texture_desc.sampleCount = static_cast<uint32_t>(samples);
    texture_desc.label = label;
    texture_desc.size = {width, height, 1};
    texture_desc.format = format;
    texture_desc.usage = usage;
    return device_.CreateTexture(&texture_desc);
}

void Renderer::create_shadow_map()
{
    shadow_size_ = shadow_map_size(shadow_quality_);
    shadow_map_ =
        make_target(kDepthFormat, wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
                    shadow_size_, shadow_size_, "shadow map");
    shadow_view_ = shadow_map_.CreateView();
}

void Renderer::set_graphics(int msaa, int shadow_quality)
{
    msaa = msaa >= 4 ? 4 : 1;
    shadow_quality = std::clamp(shadow_quality, 0, 3);
    const bool msaa_changed = msaa != msaa_;
    const bool map_changed = shadow_map_size(shadow_quality) != shadow_map_size(shadow_quality_);
    msaa_ = msaa;
    shadow_quality_ = shadow_quality;
    if (!device_)
    {
        return;
    }
    if (map_changed)
    {
        // every texture's material group binds the shadow map
        create_shadow_map();
        for (GpuTexture& gpu_texture : textures_)
        {
            if (gpu_texture.texture)
            {
                gpu_texture.material_group =
                    make_group(bgl_material_, {view_entry(0, gpu_texture.texture.CreateView()),
                                               sampler_entry(1, sampler_linear_), view_entry(2, shadow_view_),
                                               sampler_entry(3, sampler_shadow_)});
            }
        }
    }
    if (msaa_changed)
    {
        // the scene targets and every pipeline drawn into them
        create_size_targets();
        std::string message;
        if (!build_pipelines(&message))
        {
            GAMIC_ERROR("render", "pipelines at %dx MSAA: %s", msaa_, message.c_str());
        }
        for (size_t id = 1; id < materials_.size(); ++id)
        {
            if (!materials_[id].desc.shader_path.empty() && !build_material(materials_[id], &message))
            {
                GAMIC_ERROR("render", "%s", message.c_str());
            }
        }
    }
}

void Renderer::set_render_scale(float scale)
{
    scale = std::clamp(scale, kMinRenderScale, kMaxRenderScale);
    if (std::fabs(scale - scale_) < 1e-3f)
    {
        return;
    }
    scale_ = scale;
    const int width = width_;
    const int height = height_;
    width_ = -1; // force the targets to be recreated at the new pixel size
    set_resolution(width, height);
}

void Renderer::set_scene_fraction(float fraction)
{
    fraction = std::clamp(fraction, 0.5f, 1.0f);
    if (std::fabs(fraction - scene_fraction_) < 1e-3f)
    {
        return;
    }
    scene_fraction_ = fraction;
    const int width = width_;
    const int height = height_;
    width_ = -1; // force the targets to be recreated
    set_resolution(width, height);
}

// Render targets sized by the virtual resolution times the render scale (recreated by set_resolution).
void Renderer::create_size_targets()
{
    const auto output_width = static_cast<uint32_t>(output_width_); // display image (+ UI)
    const auto output_height = static_cast<uint32_t>(output_height_);
    const auto scene_width = static_cast<uint32_t>(scene_width_); // scene and its post chain
    const auto scene_height = static_cast<uint32_t>(scene_height_);
    using Usage = wgpu::TextureUsage;
    scene_target_ = make_target(kSceneFormat, Usage::RenderAttachment | Usage::TextureBinding, scene_width,
                                scene_height, "scene (HDR)");
    depth_target_ =
        make_target(kDepthFormat, Usage::RenderAttachment, scene_width, scene_height, "scene depth", msaa_);
    // MSAA: the scene pass draws into a multisampled target that resolves into scene_target_
    scene_msaa_ = msaa_ > 1 ? make_target(kSceneFormat, Usage::RenderAttachment, scene_width, scene_height,
                                          "scene (HDR, multisampled)", msaa_)
                            : nullptr;
    scene_msaa_view_ = scene_msaa_ ? scene_msaa_.CreateView() : nullptr;
    output_ = make_target(kOutputFormat, Usage::RenderAttachment | Usage::TextureBinding | Usage::CopySrc,
                          output_width, output_height, "display image");
    post_temp_ = make_target(kOutputFormat, Usage::RenderAttachment | Usage::TextureBinding, scene_width,
                             scene_height, "post input");
    scene_view_ = scene_target_.CreateView();
    depth_view_ = depth_target_.CreateView();
    output_view_ = output_.CreateView();
    post_temp_view_ = post_temp_.CreateView();
    for (int i = 0; i < kBloomLevels; ++i)
    {
        bloom_width_[i] = std::max(1u, scene_width >> (i + 1));
        bloom_height_[i] = std::max(1u, scene_height >> (i + 1));
        bloom_[i] = make_target(kSceneFormat, Usage::RenderAttachment | Usage::TextureBinding,
                                bloom_width_[i], bloom_height_[i], "bloom mip");
        bloom_view_[i] = bloom_[i].CreateView();
    }
    create_lit_targets();
}

void Renderer::set_resolution(int width, int height)
{
    width = std::clamp(width, 16, 8192);
    height = std::clamp(height, 16, 8192);
    if (width == width_ && height == height_)
    {
        return;
    }
    width_ = width;
    height_ = height;
    output_width_ = std::max(16, static_cast<int>(std::lround(static_cast<float>(width) * scale_)));
    output_height_ = std::max(16, static_cast<int>(std::lround(static_cast<float>(height) * scale_)));
    scene_width_ =
        std::max(16, static_cast<int>(std::lround(static_cast<float>(output_width_) * scene_fraction_)));
    scene_height_ =
        std::max(16, static_cast<int>(std::lround(static_cast<float>(output_height_) * scene_fraction_)));
    if (!device_)
    {
        return;
    }
    create_size_targets();
    output_blit_group_ =
        make_group(bgl_texture_, {view_entry(0, output_view_), sampler_entry(1, sampler_linear_)});
    output_blit_nearest_group_ =
        make_group(bgl_texture_, {view_entry(0, output_view_), sampler_entry(1, sampler_nearest_)});
}

bool Renderer::create_static_resources(std::string* error)
{
    create_samplers();
    create_shadow_map();
    create_size_targets();
    create_group_layouts();
    create_uniforms();
    create_defaults();
    if (!sampler_nearest_ || !sampler_linear_ || !sampler_shadow_ || !scene_target_ || !depth_target_ ||
        !shadow_map_ || !output_ || !quad_index_buffer_)
    {
        if (error)
        {
            *error = "GPU resource creation failed (see WebGPU errors above)";
        }
        return false;
    }
    return true;
}

void Renderer::create_samplers()
{
    auto make_sampler =
        [&](wgpu::FilterMode filter, wgpu::AddressMode address = wgpu::AddressMode::ClampToEdge)
    {
        wgpu::SamplerDescriptor sampler_desc;
        sampler_desc.minFilter = filter;
        sampler_desc.magFilter = filter;
        sampler_desc.mipmapFilter = wgpu::MipmapFilterMode::Nearest;
        sampler_desc.addressModeU = address;
        sampler_desc.addressModeV = address;
        sampler_desc.addressModeW = address;
        return device_.CreateSampler(&sampler_desc);
    };
    sampler_nearest_ = make_sampler(wgpu::FilterMode::Nearest);
    sampler_linear_ = make_sampler(wgpu::FilterMode::Linear);
    sampler_shadow_ = make_sampler(wgpu::FilterMode::Nearest); // mesh.wgsl compares depth itself
    sampler_repeat_ = make_sampler(wgpu::FilterMode::Linear, wgpu::AddressMode::Repeat);
    sampler_repeat_nearest_ = make_sampler(wgpu::FilterMode::Nearest, wgpu::AddressMode::Repeat);
}

void Renderer::create_group_layouts()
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
    using Stage = wgpu::ShaderStage;
    using Sample = wgpu::TextureSampleType;
    using Filter = wgpu::SamplerBindingType;
    const auto both = Stage::Vertex | Stage::Fragment;
    bgl_frame_ = layout(
        {uniform_slot(0, both, sizeof(FrameUniforms), false), uniform_slot(1, both, sizeof(globals_), false)},
        "frame");
    bgl_object_ = layout({storage_slot(0, both), uniform_slot(1, Stage::Vertex, kJointBlock, true),
                          storage_slot(2, Stage::Vertex)},
                         "object");
    bgl_material_ = layout({texture_slot(0, Sample::Float), sampler_slot(1, Filter::Filtering),
                            texture_slot(2, Sample::Depth), sampler_slot(3, Filter::NonFiltering)},
                           "material");
    bgl_camera_ = layout({uniform_slot(0, Stage::Vertex, sizeof(Mat4), true)}, "camera");
    bgl_texture_ = layout({texture_slot(0, Sample::Float), sampler_slot(1, Filter::Filtering)}, "texture");
    bgl_post_ = layout(
        {texture_slot(0, Sample::Float), texture_slot(1, Sample::Float), sampler_slot(2, Filter::Filtering),
         uniform_slot(3, Stage::Fragment, sizeof(PostUniforms), true), texture_slot(4, Sample::Float)},
        "post");
    bgl_post_mat_ = layout({texture_slot(0, Sample::Float), sampler_slot(1, Filter::Filtering),
                            uniform_slot(2, Stage::Fragment, sizeof(PostMaterialUniforms), false)},
                           "post material");
    bgl_globals_ = layout({uniform_slot(0, Stage::Fragment, sizeof(globals_), false)}, "globals");
    bgl_ui_ = layout({uniform_slot(0, Stage::Vertex, 80, true)}, "ui draw");
    create_lit_layouts();
}

// The uniform buffers and the bind groups that hold only them (or the display image).
void Renderer::create_uniforms()
{
    frame_uniforms_ = create_buffer(wgpu::BufferUsage::Uniform, nullptr, kUniformStride, "frame uniforms");
    globals_uniforms_ =
        create_buffer(wgpu::BufferUsage::Uniform, nullptr, sizeof(globals_), "shader globals");
    post_uniforms_ = create_buffer(wgpu::BufferUsage::Uniform, nullptr, kUniformStride * 16, "post uniforms");
    post_mat_uniforms_ = create_buffer(wgpu::BufferUsage::Uniform, nullptr, sizeof(PostMaterialUniforms),
                                       "post material uniforms");
    frame_group_ = make_group(bgl_frame_, {buffer_entry(0, frame_uniforms_, sizeof(FrameUniforms)),
                                           buffer_entry(1, globals_uniforms_, sizeof(globals_))});
    globals_group_ = make_group(bgl_globals_, {buffer_entry(0, globals_uniforms_, sizeof(globals_))});
    output_blit_group_ =
        make_group(bgl_texture_, {view_entry(0, output_view_), sampler_entry(1, sampler_linear_)});
    output_blit_nearest_group_ =
        make_group(bgl_texture_, {view_entry(0, output_view_), sampler_entry(1, sampler_nearest_)});
    uint64_t capacity = 0;
    ensure_buffer(camera_uniforms_, capacity, 2 * kUniformStride, wgpu::BufferUsage::Uniform,
                  "camera uniforms");
    camera_group_ = make_group(bgl_camera_, {buffer_entry(0, camera_uniforms_, sizeof(Mat4))});
}

// Texture 0 (white), mesh 0 and material 0 (none), and the index buffer every quad batch shares.
void Renderer::create_defaults()
{
    const uint8_t white[4] = {255, 255, 255, 255};
    textures_.clear();
    create_texture(0, white, 1, 1);
    create_lit_defaults();
    meshes_.assign(1, GpuMesh{});
    materials_.assign(1, GpuMaterial{});

    std::vector<uint32_t> indices(kMaxQuads * 6);
    for (uint32_t quad = 0; quad < kMaxQuads; ++quad)
    {
        const uint32_t first = quad * 4;
        const uint32_t two_triangles[6] = {first, first + 1, first + 2, first, first + 2, first + 3};
        std::copy(std::begin(two_triangles), std::end(two_triangles), indices.begin() + quad * 6);
    }
    quad_index_buffer_ = create_buffer(wgpu::BufferUsage::Index, indices.data(),
                                       indices.size() * sizeof(uint32_t), "quad indices");
}

void Renderer::create_texture(uint32_t id, const uint8_t* pixels, int width, int height)
{
    if (textures_.size() <= id)
    {
        textures_.resize(id + 1);
    }
    GpuTexture& gpu_texture = textures_[id];
    lit_groups_.clear(); // a lit quad's group may hold this texture as its colour or one of its maps
    wgpu::TextureDescriptor texture_desc;
    texture_desc.size = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
    texture_desc.format = wgpu::TextureFormat::RGBA8Unorm;
    texture_desc.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
    gpu_texture.texture = device_.CreateTexture(&texture_desc);
    wgpu::TexelCopyTextureInfo dst;
    dst.texture = gpu_texture.texture;
    wgpu::TexelCopyBufferLayout src;
    src.bytesPerRow = static_cast<uint32_t>(width) * 4;
    src.rowsPerImage = static_cast<uint32_t>(height);
    queue_.WriteTexture(&dst, pixels, static_cast<size_t>(width) * static_cast<size_t>(height) * 4, &src,
                        &texture_desc.size);
    wgpu::TextureView view = gpu_texture.texture.CreateView();
    gpu_texture.nearest_group =
        make_group(bgl_texture_, {view_entry(0, view), sampler_entry(1, sampler_nearest_)});
    gpu_texture.linear_group =
        make_group(bgl_texture_, {view_entry(0, view), sampler_entry(1, sampler_linear_)});
    gpu_texture.ui_group = make_group(bgl_texture_, {view_entry(0, view), sampler_entry(1, sampler_repeat_)});
    gpu_texture.ui_nearest_group =
        make_group(bgl_texture_, {view_entry(0, view), sampler_entry(1, sampler_repeat_nearest_)});
    gpu_texture.material_group =
        make_group(bgl_material_, {view_entry(0, view), sampler_entry(1, sampler_linear_),
                                   view_entry(2, shadow_view_), sampler_entry(3, sampler_shadow_)});
}

} // namespace gamic
