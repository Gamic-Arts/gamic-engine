// Renderer: WebGPU device + surface, static resources (targets, layouts, textures), readback.
// Pipelines: renderer_pipelines.cpp. Frame building: renderer.cpp. Submission: renderer_submit.cpp.
#include "render/renderer.h"
#include "render/renderer_internal.h"

#include "core/log.h"

#include <SDL3/SDL_metal.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>

namespace gamic {

std::string to_string(wgpu::StringView s)
{
    if (!s.data)
    {
        return {};
    }
    return s.length == WGPU_STRLEN ? std::string(s.data) : std::string(s.data, s.length);
}

bool Renderer::wait(const wgpu::Future& f)
{
    return instance_.WaitAny(f, UINT64_MAX) == wgpu::WaitStatus::Success;
}

// ---- Device / surface -------------------------------------------------------------------------
bool Renderer::create_device(const RendererDesc& desc, std::string* error)
{
    const wgpu::InstanceFeatureName features[] = {wgpu::InstanceFeatureName::TimedWaitAny};
    wgpu::InstanceDescriptor idesc;
    idesc.requiredFeatureCount = 1;
    idesc.requiredFeatures = features;
    instance_ = wgpu::CreateInstance(&idesc);
    if (!instance_)
    {
        if (error)
        {
            *error = "wgpu::CreateInstance failed";
        }
        return false;
    }

    if (window_)
    {
        create_surface();
        if (!surface_)
        {
            if (error)
            {
                *error = std::string("cannot create a WebGPU surface for the window: ") + SDL_GetError();
            }
            return false;
        }
    }

    wgpu::RequestAdapterOptions opts;
    opts.powerPreference = wgpu::PowerPreference::HighPerformance;
    opts.compatibleSurface = surface_;
    std::string message;
    wait(instance_.RequestAdapter(
        &opts, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, wgpu::StringView msg)
    {
        if (status == wgpu::RequestAdapterStatus::Success)
        {
            adapter_ = std::move(adapter);
        }
        else
        {
            message = to_string(msg);
        }
    }));
    if (!adapter_)
    {
        if (error)
        {
            *error = "no WebGPU adapter (GPU) available: " + message;
        }
        return false;
    }

    wgpu::DeviceDescriptor ddesc;
    ddesc.SetUncapturedErrorCallback([](const wgpu::Device&, wgpu::ErrorType type, wgpu::StringView msg)
    { GAMIC_ERROR("render", "WebGPU error (type %d): %s", static_cast<int>(type), to_string(msg).c_str()); });
    ddesc.SetDeviceLostCallback(wgpu::CallbackMode::AllowSpontaneous,
                                [](const wgpu::Device&, wgpu::DeviceLostReason reason, wgpu::StringView msg)
    {
        if (reason != wgpu::DeviceLostReason::Destroyed &&
            reason != wgpu::DeviceLostReason::CallbackCancelled)
        {
            GAMIC_ERROR("render", "WebGPU device lost: %s", to_string(msg).c_str());
        }
    });
    wait(adapter_.RequestDevice(
        &ddesc, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::RequestDeviceStatus status, wgpu::Device device, wgpu::StringView msg)
    {
        if (status == wgpu::RequestDeviceStatus::Success)
        {
            device_ = std::move(device);
        }
        else
        {
            message = to_string(msg);
        }
    }));
    if (!device_)
    {
        if (error)
        {
            *error = "WebGPU device creation failed: " + message;
        }
        return false;
    }
    queue_ = device_.GetQueue();

    wgpu::AdapterInfo info;
    adapter_.GetInfo(&info);
    static const char* const kBackends[] = {"undefined", "null",   "WebGPU", "D3D11",   "D3D12",
                                            "Metal",     "Vulkan", "OpenGL", "OpenGLES"};
    auto backend = static_cast<uint32_t>(info.backendType);
    GAMIC_INFO("render", "GPU: %s (%s via Dawn), virtual resolution %dx%d%s", to_string(info.device).c_str(),
               backend < std::size(kBackends) ? kBackends[backend] : "?", width_, height_,
               desc.debug_gpu ? " [--gpu-debug: Dawn validation is always on]" : "");

    if (surface_)
    {
        wgpu::SurfaceCapabilities caps;
        surface_.GetCapabilities(adapter_, &caps);
        if (caps.formatCount == 0)
        {
            if (error)
            {
                *error = "the window surface reports no supported formats";
            }
            return false;
        }
        surface_format_ = caps.formats[0];
        for (size_t i = 0; i < caps.formatCount; ++i)
        {
            if (caps.formats[i] == wgpu::TextureFormat::BGRA8Unorm)
            {
                surface_format_ = caps.formats[i];
            }
        }
        configure_surface();
    }
    return true;
}

void Renderer::configure_surface()
{
    int w = 0;
    int h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (w <= 0 || h <= 0)
    {
        return;
    }
    if (static_cast<uint32_t>(w) == surface_w_ && static_cast<uint32_t>(h) == surface_h_)
    {
        return;
    }
    wgpu::SurfaceConfiguration config;
    config.device = device_;
    config.format = surface_format_;
    config.usage = wgpu::TextureUsage::RenderAttachment;
    config.width = static_cast<uint32_t>(w);
    config.height = static_cast<uint32_t>(h);
    config.presentMode = wgpu::PresentMode::Fifo;
    config.alphaMode = wgpu::CompositeAlphaMode::Auto;
    surface_.Configure(&config);
    surface_w_ = config.width;
    surface_h_ = config.height;
}

// ---- Static resources -------------------------------------------------------------------------
wgpu::Buffer Renderer::create_buffer(wgpu::BufferUsage usage, const void* data, uint64_t bytes,
                                     const char* label)
{
    wgpu::BufferDescriptor bd;
    bd.label = label;
    bd.usage = usage | wgpu::BufferUsage::CopyDst;
    bd.size = (bytes + 3) & ~uint64_t{3};
    wgpu::Buffer buf = device_.CreateBuffer(&bd);
    if (data && bytes)
    {
        // WriteBuffer sizes must be multiples of 4: pad a copy instead of reading past the caller's data.
        const auto n = static_cast<size_t>(bytes);
        const auto padded = static_cast<size_t>(bd.size);
        if (n == padded)
        {
            queue_.WriteBuffer(buf, 0, data, n);
        }
        else
        {
            std::vector<uint8_t> tmp(padded, 0);
            std::memcpy(tmp.data(), data, n);
            queue_.WriteBuffer(buf, 0, tmp.data(), padded);
        }
    }
    return buf;
}

void Renderer::ensure_buffer(wgpu::Buffer& buf, uint64_t& capacity, uint64_t bytes, wgpu::BufferUsage usage,
                             const char* label)
{
    if (buf && bytes <= capacity)
    {
        return;
    }
    capacity = std::max<uint64_t>(bytes, capacity * 2);
    capacity = (capacity + 255) & ~uint64_t{255};
    buf = create_buffer(usage, nullptr, capacity, label);
}

wgpu::BindGroup Renderer::make_group(const wgpu::BindGroupLayout& layout,
                                     std::initializer_list<wgpu::BindGroupEntry> entries)
{
    std::vector<wgpu::BindGroupEntry> v(entries);
    wgpu::BindGroupDescriptor d;
    d.layout = layout;
    d.entryCount = v.size();
    d.entries = v.data();
    return device_.CreateBindGroup(&d);
}

namespace {
wgpu::BindGroupEntry buffer_entry(uint32_t binding, const wgpu::Buffer& buf, uint64_t size)
{
    wgpu::BindGroupEntry e;
    e.binding = binding;
    e.buffer = buf;
    e.size = size;
    return e;
}
wgpu::BindGroupEntry view_entry(uint32_t binding, const wgpu::TextureView& view)
{
    wgpu::BindGroupEntry e;
    e.binding = binding;
    e.textureView = view;
    return e;
}
wgpu::BindGroupEntry sampler_entry(uint32_t binding, const wgpu::Sampler& s)
{
    wgpu::BindGroupEntry e;
    e.binding = binding;
    e.sampler = s;
    return e;
}
} // namespace

wgpu::Texture Renderer::make_target(wgpu::TextureFormat fmt, wgpu::TextureUsage usage, uint32_t w, uint32_t h,
                                    const char* label, int samples)
{
    wgpu::TextureDescriptor td;
    td.sampleCount = static_cast<uint32_t>(samples);
    td.label = label;
    td.size = {w, h, 1};
    td.format = fmt;
    td.usage = usage;
    return device_.CreateTexture(&td);
}

void Renderer::create_shadow_map()
{
    shadow_size_ = shadow_quality_ <= 1   ? 1024u
                   : shadow_quality_ == 2 ? 2048u
                                          : 4096u; // quality 0 keeps a small map, unused
    shadow_map_ =
        make_target(kDepthFormat, wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
                    shadow_size_, shadow_size_, "shadow map");
    shadow_view_ = shadow_map_.CreateView();
}

void Renderer::set_graphics(int msaa, int shadow_quality)
{
    msaa = msaa >= 4 ? 4 : 1;
    shadow_quality = std::clamp(shadow_quality, 0, 3);
    const bool msaa_changed = msaa != msaa_, map_changed = (shadow_quality <= 1 ? 1 : shadow_quality) !=
                                                           (shadow_quality_ <= 1 ? 1 : shadow_quality_);
    msaa_ = msaa, shadow_quality_ = shadow_quality;
    if (!device_)
    {
        return;
    }
    if (map_changed)
    {
        // every texture's material group binds the shadow map
        create_shadow_map();
        for (GpuTexture& t : textures_)
        {
            if (t.texture)
            {
                t.material_group = make_group(
                    bgl_material_, {view_entry(0, t.texture.CreateView()), sampler_entry(1, sampler_linear_),
                                    view_entry(2, shadow_view_), sampler_entry(3, sampler_shadow_)});
            }
        }
    }
    if (msaa_changed)
    {
        // the scene targets and every pipeline drawn into them
        create_size_targets();
        std::string err;
        if (!build_pipelines(&err))
        {
            GAMIC_ERROR("render", "pipelines at %dx MSAA: %s", msaa_, err.c_str());
        }
        for (size_t id = 1; id < materials_.size(); ++id)
        {
            if (!materials_[id].desc.shader_path.empty() && !build_material(materials_[id], &err))
            {
                GAMIC_ERROR("render", "%s", err.c_str());
            }
        }
    }
}

void Renderer::set_render_scale(float s)
{
    s = std::clamp(s, kMinRenderScale, kMaxRenderScale);
    if (std::fabs(s - scale_) < 1e-3f)
    {
        return;
    }
    scale_ = s;
    const int w = width_;
    const int h = height_;
    width_ = -1; // force the targets to be recreated at the new pixel size
    set_resolution(w, h);
}

void Renderer::set_scene_fraction(float f)
{
    f = std::clamp(f, 0.5f, 1.0f);
    if (std::fabs(f - scene_frac_) < 1e-3f)
    {
        return;
    }
    scene_frac_ = f;
    const int w = width_;
    const int h = height_;
    width_ = -1; // force the targets to be recreated
    set_resolution(w, h);
}

// Render targets sized by the virtual resolution times the render scale (recreated by set_resolution).
void Renderer::create_size_targets()
{
    const auto W = static_cast<uint32_t>(pw_); // display image (+ UI)
    const auto H = static_cast<uint32_t>(ph_);
    const auto SW = static_cast<uint32_t>(sw_); // scene and its post chain
    const auto SH = static_cast<uint32_t>(sh_);
    using U = wgpu::TextureUsage;
    scene_target_ = make_target(kSceneFormat, U::RenderAttachment | U::TextureBinding, SW, SH, "scene (HDR)");
    depth_target_ = make_target(kDepthFormat, U::RenderAttachment, SW, SH, "scene depth", msaa_);
    // MSAA: the scene pass draws into a multisampled target that resolves into scene_target_
    scene_msaa_ =
        msaa_ > 1 ? make_target(kSceneFormat, U::RenderAttachment, SW, SH, "scene (HDR, multisampled)", msaa_)
                  : nullptr;
    scene_msaa_view_ = scene_msaa_ ? scene_msaa_.CreateView() : nullptr;
    output_ = make_target(kOutputFormat, U::RenderAttachment | U::TextureBinding | U::CopySrc, W, H,
                          "display image");
    post_temp_ = make_target(kOutputFormat, U::RenderAttachment | U::TextureBinding, SW, SH, "post input");
    scene_view_ = scene_target_.CreateView();
    depth_view_ = depth_target_.CreateView();
    output_view_ = output_.CreateView();
    post_temp_view_ = post_temp_.CreateView();
    for (int i = 0; i < kBloomLevels; ++i)
    {
        bloom_w_[i] = std::max(1u, SW >> (i + 1));
        bloom_h_[i] = std::max(1u, SH >> (i + 1));
        bloom_[i] = make_target(kSceneFormat, U::RenderAttachment | U::TextureBinding, bloom_w_[i],
                                bloom_h_[i], "bloom mip");
        bloom_view_[i] = bloom_[i].CreateView();
    }
}

void Renderer::set_resolution(int w, int h)
{
    w = std::clamp(w, 16, 8192), h = std::clamp(h, 16, 8192);
    if (w == width_ && h == height_)
    {
        return;
    }
    width_ = w, height_ = h;
    pw_ = std::max(16, static_cast<int>(std::lround(static_cast<float>(w) * scale_))),
    ph_ = std::max(16, static_cast<int>(std::lround(static_cast<float>(h) * scale_)));
    sw_ = std::max(16, static_cast<int>(std::lround(static_cast<float>(pw_) * scene_frac_)));
    sh_ = std::max(16, static_cast<int>(std::lround(static_cast<float>(ph_) * scene_frac_)));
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
    auto make_sampler =
        [&](wgpu::FilterMode filter, bool compare, wgpu::AddressMode address = wgpu::AddressMode::ClampToEdge)
    {
        wgpu::SamplerDescriptor sd;
        sd.minFilter = sd.magFilter = filter;
        sd.mipmapFilter = wgpu::MipmapFilterMode::Nearest;
        sd.addressModeU = sd.addressModeV = sd.addressModeW = address;
        if (compare)
        {
            sd.compare = wgpu::CompareFunction::LessEqual;
        }
        return device_.CreateSampler(&sd);
    };
    sampler_nearest_ = make_sampler(wgpu::FilterMode::Nearest, false);
    sampler_linear_ = make_sampler(wgpu::FilterMode::Linear, false);
    sampler_shadow_ = make_sampler(wgpu::FilterMode::Nearest, false); // mesh.wgsl compares depth itself
    sampler_repeat_ = make_sampler(wgpu::FilterMode::Linear, false, wgpu::AddressMode::Repeat);
    sampler_repeat_nearest_ = make_sampler(wgpu::FilterMode::Nearest, false, wgpu::AddressMode::Repeat);

    create_shadow_map();
    create_size_targets();

    // Bind group layouts (see the @group/@binding declarations in engine/shaders/*.wgsl).
    auto layout = [&](std::initializer_list<wgpu::BindGroupLayoutEntry> entries, const char* label)
    {
        std::vector<wgpu::BindGroupLayoutEntry> v(entries);
        wgpu::BindGroupLayoutDescriptor d;
        d.label = label;
        d.entryCount = v.size();
        d.entries = v.data();
        return device_.CreateBindGroupLayout(&d);
    };
    auto uniform = [](uint32_t binding, wgpu::ShaderStage vis, uint64_t size, bool dynamic)
    {
        wgpu::BindGroupLayoutEntry e;
        e.binding = binding;
        e.visibility = vis;
        e.buffer.type = wgpu::BufferBindingType::Uniform;
        e.buffer.hasDynamicOffset = dynamic;
        e.buffer.minBindingSize = size;
        return e;
    };
    auto storage = [](uint32_t binding, wgpu::ShaderStage vis)
    {
        wgpu::BindGroupLayoutEntry e;
        e.binding = binding;
        e.visibility = vis;
        e.buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;
        return e;
    };
    auto texture = [](uint32_t binding, wgpu::TextureSampleType type)
    {
        wgpu::BindGroupLayoutEntry e;
        e.binding = binding;
        e.visibility = wgpu::ShaderStage::Fragment;
        e.texture.sampleType = type;
        e.texture.viewDimension = wgpu::TextureViewDimension::e2D;
        return e;
    };
    auto sampler = [](uint32_t binding, wgpu::SamplerBindingType type)
    {
        wgpu::BindGroupLayoutEntry e;
        e.binding = binding;
        e.visibility = wgpu::ShaderStage::Fragment;
        e.sampler.type = type;
        return e;
    };
    const auto VF = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
    const auto F = wgpu::ShaderStage::Fragment;
    bgl_frame_ = layout(
        {uniform(0, VF, sizeof(FrameUniforms), false), uniform(1, VF, sizeof(globals_), false)}, "frame");
    bgl_object_ = layout({storage(0, VF), uniform(1, wgpu::ShaderStage::Vertex, kJointBlock, true),
                          storage(2, wgpu::ShaderStage::Vertex)},
                         "object");
    bgl_material_ = layout(
        {texture(0, wgpu::TextureSampleType::Float), sampler(1, wgpu::SamplerBindingType::Filtering),
         texture(2, wgpu::TextureSampleType::Depth), sampler(3, wgpu::SamplerBindingType::NonFiltering)},
        "material");
    bgl_camera_ = layout({uniform(0, wgpu::ShaderStage::Vertex, sizeof(Mat4), true)}, "camera");
    bgl_texture_ =
        layout({texture(0, wgpu::TextureSampleType::Float), sampler(1, wgpu::SamplerBindingType::Filtering)},
               "texture");
    bgl_post_ =
        layout({texture(0, wgpu::TextureSampleType::Float), texture(1, wgpu::TextureSampleType::Float),
                sampler(2, wgpu::SamplerBindingType::Filtering), uniform(3, F, sizeof(PostUniforms), true)},
               "post");
    bgl_post_mat_ =
        layout({texture(0, wgpu::TextureSampleType::Float), sampler(1, wgpu::SamplerBindingType::Filtering),
                uniform(2, F, sizeof(PostMaterialUniforms), false)},
               "post material");
    bgl_globals_ = layout({uniform(0, F, sizeof(globals_), false)}, "globals");
    bgl_ui_ = layout({uniform(0, wgpu::ShaderStage::Vertex, 80, true)}, "ui draw");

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
    {
        uint64_t cap = 0;
        ensure_buffer(camera_uniforms_, cap, 2 * kUniformStride, wgpu::BufferUsage::Uniform,
                      "camera uniforms");
        camera_group_ = make_group(bgl_camera_, {buffer_entry(0, camera_uniforms_, sizeof(Mat4))});
    }

    const uint8_t white[4] = {255, 255, 255, 255};
    textures_.clear();
    create_texture(0, white, 1, 1);
    meshes_.assign(1, GpuMesh{});
    materials_.assign(1, GpuMaterial{});

    std::vector<uint32_t> indices(kMaxQuads * 6);
    for (uint32_t q = 0; q < kMaxQuads; ++q)
    {
        uint32_t b = q * 4;
        uint32_t* i = &indices[q * 6];
        i[0] = b, i[1] = b + 1, i[2] = b + 2, i[3] = b, i[4] = b + 2, i[5] = b + 3;
    }
    quad_index_buffer_ = create_buffer(wgpu::BufferUsage::Index, indices.data(),
                                       indices.size() * sizeof(uint32_t), "quad indices");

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

void Renderer::create_texture(uint32_t id, const uint8_t* pixels, int w, int h)
{
    if (textures_.size() <= id)
    {
        textures_.resize(id + 1);
    }
    GpuTexture& t = textures_[id];
    wgpu::TextureDescriptor td;
    td.size = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
    td.format = wgpu::TextureFormat::RGBA8Unorm;
    td.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
    t.texture = device_.CreateTexture(&td);
    wgpu::TexelCopyTextureInfo dst;
    dst.texture = t.texture;
    wgpu::TexelCopyBufferLayout src;
    src.bytesPerRow = static_cast<uint32_t>(w) * 4;
    src.rowsPerImage = static_cast<uint32_t>(h);
    queue_.WriteTexture(&dst, pixels, static_cast<size_t>(w) * static_cast<size_t>(h) * 4, &src, &td.size);
    wgpu::TextureView view = t.texture.CreateView();
    t.nearest_group = make_group(bgl_texture_, {view_entry(0, view), sampler_entry(1, sampler_nearest_)});
    t.linear_group = make_group(bgl_texture_, {view_entry(0, view), sampler_entry(1, sampler_linear_)});
    t.ui_group = make_group(bgl_texture_, {view_entry(0, view), sampler_entry(1, sampler_repeat_)});
    t.ui_nearest_group =
        make_group(bgl_texture_, {view_entry(0, view), sampler_entry(1, sampler_repeat_nearest_)});
    t.material_group =
        make_group(bgl_material_, {view_entry(0, view), sampler_entry(1, sampler_linear_),
                                   view_entry(2, shadow_view_), sampler_entry(3, sampler_shadow_)});
}

// ---- Readback ---------------------------------------------------------------------------------
bool Renderer::read_texture(const wgpu::Texture& tex, uint32_t w, uint32_t h, std::vector<uint8_t>& rgba)
{
    const uint32_t row = (w * 4 + 255) & ~255u; // bytesPerRow must be a multiple of 256
    wgpu::BufferDescriptor bd;
    bd.size = static_cast<uint64_t>(row) * h;
    bd.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
    wgpu::Buffer buf = device_.CreateBuffer(&bd);
    wgpu::CommandEncoder enc = device_.CreateCommandEncoder();
    wgpu::TexelCopyTextureInfo src;
    src.texture = tex;
    wgpu::TexelCopyBufferInfo dst;
    dst.buffer = buf;
    dst.layout.bytesPerRow = row;
    dst.layout.rowsPerImage = h;
    wgpu::Extent3D size{w, h, 1};
    enc.CopyTextureToBuffer(&src, &dst, &size);
    wgpu::CommandBuffer cb = enc.Finish();
    queue_.Submit(1, &cb);
    bool mapped = false;
    wait(buf.MapAsync(wgpu::MapMode::Read, 0, static_cast<size_t>(bd.size), wgpu::CallbackMode::WaitAnyOnly,
                      [&](wgpu::MapAsyncStatus status, wgpu::StringView)
    { mapped = status == wgpu::MapAsyncStatus::Success; }));
    if (!mapped)
    {
        return false;
    }
    const auto* p = static_cast<const uint8_t*>(buf.GetConstMappedRange(0, static_cast<size_t>(bd.size)));
    rgba.resize(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y)
    {
        std::memcpy(&rgba[static_cast<size_t>(y) * w * 4], p + static_cast<size_t>(y) * row, w * 4);
    }
    buf.Unmap();
    return true;
}

// ---- Init / shutdown --------------------------------------------------------------------------
// The WebGPU surface for the window: Metal layer, browser canvas, or Android native window
bool Renderer::create_surface()
{
    surface_ = nullptr;
#if defined(__APPLE__)
    metal_view_ = SDL_Metal_CreateView(window_);
    wgpu::SurfaceSourceMetalLayer source;
    source.layer = metal_view_ ? SDL_Metal_GetLayer(static_cast<SDL_MetalView>(metal_view_)) : nullptr;
    wgpu::SurfaceDescriptor sdesc;
    sdesc.nextInChain = &source;
    if (source.layer)
    {
        surface_ = instance_.CreateSurface(&sdesc);
    }
#elif defined(__EMSCRIPTEN__)
    // SDL renders into the page's <canvas id="canvas"> (cmake/web_shell.html).
    wgpu::EmscriptenSurfaceSourceCanvasHTMLSelector source;
    source.selector = "#canvas";
    wgpu::SurfaceDescriptor sdesc;
    sdesc.nextInChain = &source;
    surface_ = instance_.CreateSurface(&sdesc);
#elif defined(__ANDROID__)
    // Vulkan on the activity's ANativeWindow (SDL's SurfaceView)
    wgpu::SurfaceSourceAndroidNativeWindow source;
    source.window = SDL_GetPointerProperty(SDL_GetWindowProperties(window_),
                                           SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
    wgpu::SurfaceDescriptor sdesc;
    sdesc.nextInChain = &source;
    if (source.window)
    {
        surface_ = instance_.CreateSurface(&sdesc);
    }
#endif
    return static_cast<bool>(surface_);
}

void Renderer::drop_surface()
{
#ifdef __ANDROID__
    if (surface_)
    {
        surface_.Unconfigure();
    }
    surface_ = nullptr;
    surface_w_ = surface_h_ = 0;
#endif
}

void Renderer::recreate_surface()
{
#ifdef __ANDROID__
    drop_surface();
    surface_lost_ = false;
    if (window_ && instance_ && create_surface())
    {
        configure_surface();
    }
#endif
}

bool Renderer::init(const RendererDesc& desc, std::string* error)
{
    width_ = desc.width;
    height_ = desc.height;
    pw_ = sw_ = width_, ph_ = sh_ = height_;
    window_ = desc.window;
    shader_dir_ = desc.shader_dir;
    if (!desc.use_gpu)
    {
        GAMIC_INFO("render", "null renderer (no GPU): draw calls are discarded");
        return true;
    }
    if (!create_device(desc, error))
    {
        device_ = nullptr;
        return false;
    }
    return create_static_resources(error) && build_pipelines(error);
}

void Renderer::shutdown()
{
    textures_.clear();
    meshes_.clear();
    materials_.clear();
    pipes_ = {};
    frame_group_ = object_group_ = camera_group_ = globals_group_ = output_blit_group_ =
        output_blit_nearest_group_ = ui_group_ = nullptr;
    ui_geometry_.assign(1, UiGeometry{});
    ui_free_.clear();
    ui_uniforms_ = nullptr;
    ui_uniform_capacity_ = 0;
    frame_uniforms_ = globals_uniforms_ = post_uniforms_ = post_mat_uniforms_ = nullptr;
    instance_buffer_ = joint_uniforms_ = camera_uniforms_ = vertex_buffer_ = quad_index_buffer_ = nullptr;
    instance_capacity_ = joint_capacity_ = vertex_capacity_ = 0;
    scene_msaa_view_ = scene_view_ = depth_view_ = shadow_view_ = output_view_ = post_temp_view_ = nullptr;
    scene_target_ = depth_target_ = shadow_map_ = output_ = post_temp_ = nullptr;
    for (int i = 0; i < kBloomLevels; ++i)
    {
        bloom_view_[i] = nullptr, bloom_[i] = nullptr;
    }
    sampler_nearest_ = sampler_linear_ = sampler_shadow_ = sampler_repeat_ = sampler_repeat_nearest_ =
        nullptr;
    bgl_frame_ = bgl_object_ = bgl_material_ = bgl_camera_ = bgl_texture_ = bgl_post_ = bgl_post_mat_ =
        bgl_globals_ = bgl_ui_ = nullptr;
    if (surface_)
    {
        surface_.Unconfigure();
    }
    surface_ = nullptr;
    surface_w_ = surface_h_ = 0;
    queue_ = nullptr;
    if (device_)
    {
        device_.Destroy();
    }
    device_ = nullptr;
    adapter_ = nullptr;
    if (instance_)
    {
        instance_.ProcessEvents();
    }
    instance_ = nullptr;
#if defined(__APPLE__)
    if (metal_view_)
    {
        SDL_Metal_DestroyView(static_cast<SDL_MetalView>(metal_view_));
    }
#endif
    metal_view_ = nullptr;
}

} // namespace gamic
