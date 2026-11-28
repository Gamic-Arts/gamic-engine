// Renderer: WebGPU device + surface, static resources, WGSL shader loading and pipelines, readback.
// Frame building and submission live in renderer.cpp.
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

std::string to_string(wgpu::StringView s) {
    if (!s.data) return {};
    return s.length == WGPU_STRLEN ? std::string(s.data) : std::string(s.data, s.length);
}

namespace {
const char* const kShaderFiles[] = {"common.wgsl", "mesh.wgsl", "shadow.wgsl", "sprite.wgsl", "line.wgsl", "blit.wgsl"};
} // namespace

bool Renderer::wait(const wgpu::Future& f) { return instance_.WaitAny(f, UINT64_MAX) == wgpu::WaitStatus::Success; }

// ---- Device / surface -------------------------------------------------------------------------
bool Renderer::create_device(const RendererDesc& desc, std::string* error) {
    const wgpu::InstanceFeatureName features[] = {wgpu::InstanceFeatureName::TimedWaitAny};
    wgpu::InstanceDescriptor idesc;
    idesc.requiredFeatureCount = 1;
    idesc.requiredFeatures = features;
    instance_ = wgpu::CreateInstance(&idesc);
    if (!instance_) {
        if (error) *error = "wgpu::CreateInstance failed";
        return false;
    }

    if (window_) {
#if defined(__APPLE__)
        metal_view_ = SDL_Metal_CreateView(window_);
        wgpu::SurfaceSourceMetalLayer source;
        source.layer = metal_view_ ? SDL_Metal_GetLayer(static_cast<SDL_MetalView>(metal_view_)) : nullptr;
        wgpu::SurfaceDescriptor sdesc;
        sdesc.nextInChain = &source;
        if (source.layer) surface_ = instance_.CreateSurface(&sdesc);
#endif
        if (!surface_) {
            if (error) *error = std::string("cannot create a WebGPU surface for the window: ") + SDL_GetError();
            return false;
        }
    }

    wgpu::RequestAdapterOptions opts;
    opts.powerPreference = wgpu::PowerPreference::HighPerformance;
    opts.compatibleSurface = surface_;
    std::string message;
    wait(instance_.RequestAdapter(&opts, wgpu::CallbackMode::WaitAnyOnly,
                                  [&](wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, wgpu::StringView msg) {
                                      if (status == wgpu::RequestAdapterStatus::Success) adapter_ = std::move(adapter);
                                      else message = to_string(msg);
                                  }));
    if (!adapter_) {
        if (error) *error = "no WebGPU adapter (GPU) available: " + message;
        return false;
    }

    wgpu::DeviceDescriptor ddesc;
    ddesc.SetUncapturedErrorCallback([](const wgpu::Device&, wgpu::ErrorType type, wgpu::StringView msg) {
        GAMIC_ERROR("render", "WebGPU error (type %d): %s", static_cast<int>(type), to_string(msg).c_str());
    });
    ddesc.SetDeviceLostCallback(wgpu::CallbackMode::AllowSpontaneous,
                                [](const wgpu::Device&, wgpu::DeviceLostReason reason, wgpu::StringView msg) {
                                    if (reason != wgpu::DeviceLostReason::Destroyed &&
                                        reason != wgpu::DeviceLostReason::CallbackCancelled)
                                        GAMIC_ERROR("render", "WebGPU device lost: %s", to_string(msg).c_str());
                                });
    wait(adapter_.RequestDevice(&ddesc, wgpu::CallbackMode::WaitAnyOnly,
                                [&](wgpu::RequestDeviceStatus status, wgpu::Device device, wgpu::StringView msg) {
                                    if (status == wgpu::RequestDeviceStatus::Success) device_ = std::move(device);
                                    else message = to_string(msg);
                                }));
    if (!device_) {
        if (error) *error = "WebGPU device creation failed: " + message;
        return false;
    }
    queue_ = device_.GetQueue();

    wgpu::AdapterInfo info;
    adapter_.GetInfo(&info);
    static const char* const kBackends[] = {"undefined", "null", "WebGPU", "D3D11", "D3D12", "Metal", "Vulkan", "OpenGL", "OpenGLES"};
    auto backend = static_cast<uint32_t>(info.backendType);
    GAMIC_INFO("render", "GPU: %s (%s via Dawn), virtual resolution %dx%d%s", to_string(info.device).c_str(),
               backend < std::size(kBackends) ? kBackends[backend] : "?", width_, height_,
               desc.debug_gpu ? " [--gpu-debug: Dawn validation is always on]" : "");

    if (surface_) {
        wgpu::SurfaceCapabilities caps;
        surface_.GetCapabilities(adapter_, &caps);
        if (caps.formatCount == 0) {
            if (error) *error = "the window surface reports no supported formats";
            return false;
        }
        surface_format_ = caps.formats[0];
        for (size_t i = 0; i < caps.formatCount; ++i)
            if (caps.formats[i] == wgpu::TextureFormat::BGRA8Unorm) surface_format_ = caps.formats[i];
        configure_surface();
    }
    return true;
}

void Renderer::configure_surface() {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    if (w <= 0 || h <= 0) return;
    if (static_cast<uint32_t>(w) == surface_w_ && static_cast<uint32_t>(h) == surface_h_) return;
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
wgpu::Buffer Renderer::create_buffer(wgpu::BufferUsage usage, const void* data, uint64_t bytes, const char* label) {
    wgpu::BufferDescriptor bd;
    bd.label = label;
    bd.usage = usage | wgpu::BufferUsage::CopyDst;
    bd.size = (bytes + 3) & ~uint64_t{3};
    wgpu::Buffer buf = device_.CreateBuffer(&bd);
    if (data && bytes) queue_.WriteBuffer(buf, 0, data, (bytes + 3) & ~uint64_t{3});
    return buf;
}

void Renderer::ensure_buffer(wgpu::Buffer& buf, uint64_t& capacity, uint64_t bytes, wgpu::BufferUsage usage,
                             const char* label) {
    if (buf && bytes <= capacity) return;
    capacity = std::max<uint64_t>(bytes, capacity * 2);
    capacity = (capacity + 255) & ~uint64_t{255};
    buf = create_buffer(usage, nullptr, capacity, label);
}

bool Renderer::create_static_resources(std::string* error) {
    auto make_sampler = [&](wgpu::FilterMode filter, bool compare) {
        wgpu::SamplerDescriptor sd;
        sd.minFilter = sd.magFilter = filter;
        sd.mipmapFilter = wgpu::MipmapFilterMode::Nearest;
        sd.addressModeU = sd.addressModeV = sd.addressModeW = wgpu::AddressMode::ClampToEdge;
        if (compare) sd.compare = wgpu::CompareFunction::LessEqual;
        return device_.CreateSampler(&sd);
    };
    sampler_nearest_ = make_sampler(wgpu::FilterMode::Nearest, false);
    sampler_linear_ = make_sampler(wgpu::FilterMode::Linear, false);
    sampler_shadow_ = make_sampler(wgpu::FilterMode::Linear, true);

    auto make_target = [&](wgpu::TextureFormat fmt, wgpu::TextureUsage usage, uint32_t w, uint32_t h, const char* label) {
        wgpu::TextureDescriptor td;
        td.label = label;
        td.size = {w, h, 1};
        td.format = fmt;
        td.usage = usage;
        return device_.CreateTexture(&td);
    };
    const auto W = static_cast<uint32_t>(width_), H = static_cast<uint32_t>(height_);
    using U = wgpu::TextureUsage;
    color_target_ = make_target(kColorFormat, U::RenderAttachment | U::TextureBinding | U::CopySrc, W, H, "game color");
    depth_target_ = make_target(kDepthFormat, U::RenderAttachment, W, H, "game depth");
    shadow_map_ = make_target(kDepthFormat, U::RenderAttachment | U::TextureBinding, kShadowSize, kShadowSize, "shadow map");
    color_view_ = color_target_.CreateView();
    depth_view_ = depth_target_.CreateView();
    shadow_view_ = shadow_map_.CreateView();

    // Bind group layouts (see the @group/@binding declarations in engine/shaders/*.wgsl).
    auto layout = [&](std::initializer_list<wgpu::BindGroupLayoutEntry> entries, const char* label) {
        std::vector<wgpu::BindGroupLayoutEntry> v(entries);
        wgpu::BindGroupLayoutDescriptor d;
        d.label = label;
        d.entryCount = v.size();
        d.entries = v.data();
        return device_.CreateBindGroupLayout(&d);
    };
    auto uniform = [](uint32_t binding, wgpu::ShaderStage vis, uint64_t size, bool dynamic) {
        wgpu::BindGroupLayoutEntry e;
        e.binding = binding;
        e.visibility = vis;
        e.buffer.type = wgpu::BufferBindingType::Uniform;
        e.buffer.hasDynamicOffset = dynamic;
        e.buffer.minBindingSize = size;
        return e;
    };
    auto texture = [](uint32_t binding, wgpu::TextureSampleType type) {
        wgpu::BindGroupLayoutEntry e;
        e.binding = binding;
        e.visibility = wgpu::ShaderStage::Fragment;
        e.texture.sampleType = type;
        e.texture.viewDimension = wgpu::TextureViewDimension::e2D;
        return e;
    };
    auto sampler = [](uint32_t binding, wgpu::SamplerBindingType type) {
        wgpu::BindGroupLayoutEntry e;
        e.binding = binding;
        e.visibility = wgpu::ShaderStage::Fragment;
        e.sampler.type = type;
        return e;
    };
    const auto VF = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
    bgl_frame_ = layout({uniform(0, VF, sizeof(FrameUniforms), false)}, "frame");
    bgl_object_ = layout({uniform(0, VF, sizeof(ObjectUniforms), true),
                          uniform(1, wgpu::ShaderStage::Vertex, kJointBlock, true)},
                         "object");
    bgl_material_ = layout({texture(0, wgpu::TextureSampleType::Float), sampler(1, wgpu::SamplerBindingType::Filtering),
                            texture(2, wgpu::TextureSampleType::Depth), sampler(3, wgpu::SamplerBindingType::Comparison)},
                           "material");
    bgl_camera_ = layout({uniform(0, wgpu::ShaderStage::Vertex, sizeof(Mat4), true)}, "camera");
    bgl_texture_ = layout({texture(0, wgpu::TextureSampleType::Float), sampler(1, wgpu::SamplerBindingType::Filtering)},
                          "texture");

    frame_uniforms_ = create_buffer(wgpu::BufferUsage::Uniform, nullptr, kUniformStride, "frame uniforms");
    {
        wgpu::BindGroupEntry e;
        e.binding = 0;
        e.buffer = frame_uniforms_;
        e.size = sizeof(FrameUniforms);
        wgpu::BindGroupDescriptor d;
        d.layout = bgl_frame_;
        d.entryCount = 1;
        d.entries = &e;
        frame_group_ = device_.CreateBindGroup(&d);
    }
    {
        wgpu::BindGroupEntry e[2];
        e[0].binding = 0;
        e[0].textureView = color_view_;
        e[1].binding = 1;
        e[1].sampler = sampler_linear_;
        wgpu::BindGroupDescriptor d;
        d.layout = bgl_texture_;
        d.entryCount = 2;
        d.entries = e;
        color_blit_group_ = device_.CreateBindGroup(&d);
    }

    const uint8_t white[4] = {255, 255, 255, 255};
    textures_.clear();
    create_texture(0, white, 1, 1);
    meshes_.assign(1, GpuMesh{});

    std::vector<uint32_t> indices(kMaxQuads * 6);
    for (uint32_t q = 0; q < kMaxQuads; ++q) {
        uint32_t b = q * 4, *i = &indices[q * 6];
        i[0] = b, i[1] = b + 1, i[2] = b + 2, i[3] = b, i[4] = b + 2, i[5] = b + 3;
    }
    quad_index_buffer_ = create_buffer(wgpu::BufferUsage::Index, indices.data(), indices.size() * sizeof(uint32_t), "quad indices");

    if (!sampler_nearest_ || !sampler_linear_ || !sampler_shadow_ || !color_target_ || !depth_target_ || !shadow_map_ ||
        !quad_index_buffer_) {
        if (error) *error = "GPU resource creation failed (see WebGPU errors above)";
        return false;
    }
    return true;
}

void Renderer::create_texture(uint32_t id, const uint8_t* pixels, int w, int h) {
    if (textures_.size() <= id) textures_.resize(id + 1);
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

    wgpu::BindGroupEntry se[2];
    se[0].binding = 0;
    se[0].textureView = view;
    se[1].binding = 1;
    se[1].sampler = sampler_nearest_;
    wgpu::BindGroupDescriptor sd;
    sd.layout = bgl_texture_;
    sd.entryCount = 2;
    sd.entries = se;
    t.sprite_group = device_.CreateBindGroup(&sd);

    wgpu::BindGroupEntry me[4];
    me[0].binding = 0;
    me[0].textureView = view;
    me[1].binding = 1;
    me[1].sampler = sampler_linear_;
    me[2].binding = 2;
    me[2].textureView = shadow_view_;
    me[3].binding = 3;
    me[3].sampler = sampler_shadow_;
    wgpu::BindGroupDescriptor md;
    md.layout = bgl_material_;
    md.entryCount = 4;
    md.entries = me;
    t.material_group = device_.CreateBindGroup(&md);
}

// ---- Shaders + pipelines ----------------------------------------------------------------------
// Reads engine/shaders/<name>, expanding `#include "file"` lines (WGSL has no preprocessor).
std::string Renderer::load_shader_source(const std::string& name, std::string* error) const {
    std::ifstream in(std::filesystem::path(shader_dir_) / name);
    if (!in) {
        if (error) *error = "cannot read shader " + (std::filesystem::path(shader_dir_) / name).string();
        return {};
    }
    std::ostringstream out;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("#include \"", 0) == 0) {
            std::string inc = line.substr(10, line.find('"', 10) - 10);
            std::string body = load_shader_source(inc, error);
            if (body.empty()) return {};
            out << body << "\n";
        } else {
            out << line << "\n";
        }
    }
    return out.str();
}

bool Renderer::build_pipelines(std::string* error) {
    std::string err;
    std::string src[6];
    const char* names[] = {"mesh.wgsl", "shadow.wgsl", "sprite.wgsl", "line.wgsl", "blit.wgsl"};
    for (int i = 0; i < 5; ++i) {
        src[i] = load_shader_source(names[i], &err);
        if (src[i].empty()) {
            if (error) *error = err;
            return false;
        }
    }

    // Compile each module in its own error scope so a failure names its file.
    auto module = [&](int i) -> wgpu::ShaderModule {
        device_.PushErrorScope(wgpu::ErrorFilter::Validation);
        wgpu::ShaderSourceWGSL wgsl;
        wgsl.code = src[i].c_str();
        wgpu::ShaderModuleDescriptor d;
        d.nextInChain = &wgsl;
        d.label = names[i];
        wgpu::ShaderModule m = device_.CreateShaderModule(&d);
        bool ok = true;
        wait(device_.PopErrorScope(wgpu::CallbackMode::WaitAnyOnly,
                                   [&](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView msg) {
                                       if (status == wgpu::PopErrorScopeStatus::Success && type == wgpu::ErrorType::NoError)
                                           return;
                                       ok = false;
                                       if (err.empty())
                                           err = std::string("engine/shaders/") + names[i] +
                                                 " (line numbers count lines pulled in by #include): " + to_string(msg);
                                   }));
        return ok ? m : nullptr;
    };
    wgpu::ShaderModule m_mesh = module(0), m_shadow = module(1), m_sprite = module(2), m_line = module(3), m_blit = module(4);
    if (!m_mesh || !m_shadow || !m_sprite || !m_line || !m_blit) {
        if (error) *error = err;
        return false;
    }
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);

    auto pipeline_layout = [&](std::initializer_list<wgpu::BindGroupLayout> groups) {
        std::vector<wgpu::BindGroupLayout> v(groups);
        wgpu::PipelineLayoutDescriptor d;
        d.bindGroupLayoutCount = v.size();
        d.bindGroupLayouts = v.data();
        return device_.CreatePipelineLayout(&d);
    };
    wgpu::PipelineLayout pl_mesh = pipeline_layout({bgl_frame_, bgl_object_, bgl_material_});
    wgpu::PipelineLayout pl_shadow = pipeline_layout({bgl_frame_, bgl_object_});
    wgpu::PipelineLayout pl_sprite = pipeline_layout({bgl_camera_, bgl_texture_});
    wgpu::PipelineLayout pl_line = pipeline_layout({bgl_camera_});
    wgpu::PipelineLayout pl_blit = pipeline_layout({bgl_texture_});

    auto attr = [](wgpu::VertexFormat f, uint64_t offset, uint32_t loc) {
        wgpu::VertexAttribute a;
        a.format = f;
        a.offset = offset;
        a.shaderLocation = loc;
        return a;
    };
    using VF = wgpu::VertexFormat;
    const wgpu::VertexAttribute mesh_attrs[] = {attr(VF::Float32x3, offsetof(MeshVertex, px), 0),
                                                attr(VF::Float32x3, offsetof(MeshVertex, nx), 1),
                                                attr(VF::Float32x2, offsetof(MeshVertex, u), 2)};
    const wgpu::VertexAttribute skin_attrs[] = {attr(VF::Float32x3, offsetof(SkinnedVertex, px), 0),
                                                attr(VF::Float32x3, offsetof(SkinnedVertex, nx), 1),
                                                attr(VF::Float32x2, offsetof(SkinnedVertex, u), 2),
                                                attr(VF::Uint8x4, offsetof(SkinnedVertex, joints), 3),
                                                attr(VF::Float32x4, offsetof(SkinnedVertex, weights), 4)};
    const wgpu::VertexAttribute skin_shadow_attrs[] = {attr(VF::Float32x3, offsetof(SkinnedVertex, px), 0),
                                                       attr(VF::Uint8x4, offsetof(SkinnedVertex, joints), 3),
                                                       attr(VF::Float32x4, offsetof(SkinnedVertex, weights), 4)};
    const wgpu::VertexAttribute sprite_attrs[] = {attr(VF::Float32x3, offsetof(SpriteVertex, x), 0),
                                                  attr(VF::Float32x2, offsetof(SpriteVertex, u), 1),
                                                  attr(VF::Unorm8x4, offsetof(SpriteVertex, rgba), 2)};
    const wgpu::VertexAttribute line_attrs[] = {attr(VF::Float32x3, offsetof(LineVertex, x), 0),
                                                attr(VF::Unorm8x4, offsetof(LineVertex, rgba), 1)};
    auto vbl = [](const wgpu::VertexAttribute* a, size_t n, uint64_t stride) {
        wgpu::VertexBufferLayout l;
        l.arrayStride = stride;
        l.attributeCount = n;
        l.attributes = a;
        return l;
    };
    const wgpu::VertexBufferLayout vb_mesh = vbl(mesh_attrs, 3, sizeof(MeshVertex));
    const wgpu::VertexBufferLayout vb_mesh_pos = vbl(mesh_attrs, 1, sizeof(MeshVertex));
    const wgpu::VertexBufferLayout vb_skin = vbl(skin_attrs, 5, sizeof(SkinnedVertex));
    const wgpu::VertexBufferLayout vb_skin_shadow = vbl(skin_shadow_attrs, 3, sizeof(SkinnedVertex));
    const wgpu::VertexBufferLayout vb_sprite = vbl(sprite_attrs, 3, sizeof(SpriteVertex));
    const wgpu::VertexBufferLayout vb_line = vbl(line_attrs, 2, sizeof(LineVertex));

    wgpu::BlendState alpha_blend;
    alpha_blend.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::SrcAlpha, wgpu::BlendFactor::OneMinusSrcAlpha};
    alpha_blend.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One, wgpu::BlendFactor::OneMinusSrcAlpha};

    struct Spec {
        const char* label;
        const wgpu::ShaderModule* module;
        const char* vs;
        const char* fs; // null = depth only
        const wgpu::VertexBufferLayout* vertex;
        const wgpu::PipelineLayout* layout;
        wgpu::PrimitiveTopology topology;
        bool blend;
        bool depth;                   // has a depth attachment
        wgpu::CompareFunction compare;
        bool depth_write;
        wgpu::TextureFormat color;
    };
    auto make = [&](const Spec& s) {
        wgpu::RenderPipelineDescriptor d;
        d.label = s.label;
        d.layout = *s.layout;
        d.vertex.module = *s.module;
        d.vertex.entryPoint = s.vs;
        d.vertex.bufferCount = s.vertex ? 1 : 0;
        d.vertex.buffers = s.vertex;
        d.primitive.topology = s.topology;
        d.primitive.cullMode = wgpu::CullMode::None;
        wgpu::DepthStencilState ds;
        ds.format = kDepthFormat;
        ds.depthWriteEnabled = s.depth_write ? wgpu::OptionalBool::True : wgpu::OptionalBool::False;
        ds.depthCompare = s.compare;
        if (s.depth) d.depthStencil = &ds;
        wgpu::ColorTargetState target;
        target.format = s.color;
        if (s.blend) target.blend = &alpha_blend;
        wgpu::FragmentState fs;
        fs.module = *s.module;
        fs.entryPoint = s.fs;
        fs.targetCount = 1;
        fs.targets = &target;
        if (s.fs) d.fragment = &fs;
        return device_.CreateRenderPipeline(&d);
    };
    using T = wgpu::PrimitiveTopology;
    using C = wgpu::CompareFunction;
    const auto rgba = kColorFormat;
    Pipelines p;
    p.mesh = make({"mesh", &m_mesh, "vs_main", "fs_main", &vb_mesh, &pl_mesh, T::TriangleList, false, true, C::LessEqual, true, rgba});
    p.mesh_skinned = make({"mesh_skinned", &m_mesh, "vs_skinned", "fs_main", &vb_skin, &pl_mesh, T::TriangleList, false, true,
                           C::LessEqual, true, rgba});
    p.shadow = make({"shadow", &m_shadow, "vs_main", nullptr, &vb_mesh_pos, &pl_shadow, T::TriangleList, false, true,
                     C::LessEqual, true, rgba});
    p.shadow_skinned = make({"shadow_skinned", &m_shadow, "vs_skinned", nullptr, &vb_skin_shadow, &pl_shadow,
                             T::TriangleList, false, true, C::LessEqual, true, rgba});
    p.sprite_world = make({"sprite_world", &m_sprite, "vs_main", "fs_main", &vb_sprite, &pl_sprite, T::TriangleList, true,
                           true, C::LessEqual, false, rgba});
    p.sprite_screen = make({"sprite_screen", &m_sprite, "vs_main", "fs_main", &vb_sprite, &pl_sprite, T::TriangleList,
                            true, true, C::Always, false, rgba});
    p.line = make({"line", &m_line, "vs_main", "fs_main", &vb_line, &pl_line, T::LineList, true, true, C::LessEqual, false, rgba});
    if (surface_)
        p.blit = make({"blit", &m_blit, "vs_main", "fs_main", nullptr, &pl_blit, T::TriangleList, false, false, C::Always,
                       false, surface_format_});

    bool ok = true;
    wait(device_.PopErrorScope(wgpu::CallbackMode::WaitAnyOnly,
                               [&](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView msg) {
                                   if (status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError) {
                                       ok = false;
                                       err = to_string(msg);
                                   }
                               }));
    if (!ok) {
        if (error) *error = "pipeline error: " + err;
        return false;
    }
    pipes_ = std::move(p);

    shader_files_.clear();
    for (const char* name : kShaderFiles) {
        std::error_code ec;
        shader_files_.push_back({name, std::filesystem::last_write_time(std::filesystem::path(shader_dir_) / name, ec)});
    }
    return true;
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

// ---- Readback ---------------------------------------------------------------------------------
bool Renderer::read_texture(const wgpu::Texture& tex, uint32_t w, uint32_t h, std::vector<uint8_t>& rgba) {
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
    wait(buf.MapAsync(wgpu::MapMode::Read, 0, bd.size, wgpu::CallbackMode::WaitAnyOnly,
                      [&](wgpu::MapAsyncStatus status, wgpu::StringView) { mapped = status == wgpu::MapAsyncStatus::Success; }));
    if (!mapped) return false;
    const auto* p = static_cast<const uint8_t*>(buf.GetConstMappedRange(0, bd.size));
    rgba.resize(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) std::memcpy(&rgba[static_cast<size_t>(y) * w * 4], p + static_cast<size_t>(y) * row, w * 4);
    buf.Unmap();
    return true;
}

// ---- Init / shutdown --------------------------------------------------------------------------
bool Renderer::init(const RendererDesc& desc, std::string* error) {
    width_ = desc.width;
    height_ = desc.height;
    window_ = desc.window;
    shader_dir_ = desc.shader_dir;
    if (!desc.use_gpu) {
        GAMIC_INFO("render", "null renderer (no GPU): draw calls are discarded");
        return true;
    }
    if (!create_device(desc, error)) {
        device_ = nullptr;
        return false;
    }
    return create_static_resources(error) && build_pipelines(error);
}

void Renderer::shutdown() {
    textures_.clear();
    meshes_.clear();
    pipes_ = {};
    frame_group_ = object_group_ = camera_group_ = color_blit_group_ = nullptr;
    frame_uniforms_ = object_uniforms_ = joint_uniforms_ = camera_uniforms_ = vertex_buffer_ = quad_index_buffer_ = nullptr;
    object_capacity_ = joint_capacity_ = vertex_capacity_ = 0;
    color_view_ = depth_view_ = shadow_view_ = nullptr;
    color_target_ = depth_target_ = shadow_map_ = nullptr;
    sampler_nearest_ = sampler_linear_ = sampler_shadow_ = nullptr;
    bgl_frame_ = bgl_object_ = bgl_material_ = bgl_camera_ = bgl_texture_ = nullptr;
    if (surface_) surface_.Unconfigure();
    surface_ = nullptr;
    surface_w_ = surface_h_ = 0;
    queue_ = nullptr;
    if (device_) device_.Destroy();
    device_ = nullptr;
    adapter_ = nullptr;
    if (instance_) instance_.ProcessEvents();
    instance_ = nullptr;
#if defined(__APPLE__)
    if (metal_view_) SDL_Metal_DestroyView(static_cast<SDL_MetalView>(metal_view_));
#endif
    metal_view_ = nullptr;
}

} // namespace gamic
