// Renderer: WebGPU device + surface, readback, init / shutdown.
// Resources: renderer_resources.cpp. Pipelines: renderer_pipelines.cpp. Frame building: renderer.cpp.
// Submission: renderer_submit.cpp.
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

std::string to_string(wgpu::StringView text)
{
    if (!text.data)
    {
        return {};
    }
    return text.length == WGPU_STRLEN ? std::string(text.data) : std::string(text.data, text.length);
}

bool Renderer::wait(const wgpu::Future& future)
{
    return instance_.WaitAny(future, UINT64_MAX) == wgpu::WaitStatus::Success;
}

// ---- Device / surface -------------------------------------------------------------------------
bool Renderer::create_device(const RendererDesc& desc, std::string* error)
{
    auto fail = [&](std::string message)
    {
        if (error)
        {
            *error = std::move(message);
        }
        return false;
    };
    const wgpu::InstanceFeatureName features[] = {wgpu::InstanceFeatureName::TimedWaitAny};
    wgpu::InstanceDescriptor instance_desc;
    instance_desc.requiredFeatureCount = 1;
    instance_desc.requiredFeatures = features;
    instance_ = wgpu::CreateInstance(&instance_desc);
    if (!instance_)
    {
        return fail("wgpu::CreateInstance failed");
    }
    if (window_ && !create_surface())
    {
        return fail(std::string("cannot create a WebGPU surface for the window: ") + SDL_GetError());
    }
    std::string message;
    if (!request_adapter(message))
    {
        return fail("no WebGPU adapter (GPU) available: " + message);
    }
    if (!request_device(message))
    {
        return fail("WebGPU device creation failed: " + message);
    }
    queue_ = device_.GetQueue();
    log_gpu(desc);
    if (surface_ && !choose_surface_format())
    {
        return fail("the window surface reports no supported formats");
    }
    if (surface_)
    {
        configure_surface();
    }
    return true;
}

bool Renderer::request_adapter(std::string& message)
{
    wgpu::RequestAdapterOptions options;
    options.powerPreference = wgpu::PowerPreference::HighPerformance;
    options.compatibleSurface = surface_;
    wait(instance_.RequestAdapter(
        &options, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, wgpu::StringView text)
    {
        if (status == wgpu::RequestAdapterStatus::Success)
        {
            adapter_ = std::move(adapter);
        }
        else
        {
            message = to_string(text);
        }
    }));
    return static_cast<bool>(adapter_);
}

bool Renderer::request_device(std::string& message)
{
    wgpu::DeviceDescriptor device_desc;
    device_desc.SetUncapturedErrorCallback([](const wgpu::Device&, wgpu::ErrorType type,
                                              wgpu::StringView text) {
        GAMIC_ERROR("render", "WebGPU error (type %d): %s", static_cast<int>(type), to_string(text).c_str());
    });
    device_desc.SetDeviceLostCallback(
        wgpu::CallbackMode::AllowSpontaneous,
        [](const wgpu::Device&, wgpu::DeviceLostReason reason, wgpu::StringView text)
    {
        if (reason != wgpu::DeviceLostReason::Destroyed &&
            reason != wgpu::DeviceLostReason::CallbackCancelled)
        {
            GAMIC_ERROR("render", "WebGPU device lost: %s", to_string(text).c_str());
        }
    });
    wait(adapter_.RequestDevice(
        &device_desc, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::RequestDeviceStatus status, wgpu::Device device, wgpu::StringView text)
    {
        if (status == wgpu::RequestDeviceStatus::Success)
        {
            device_ = std::move(device);
        }
        else
        {
            message = to_string(text);
        }
    }));
    return static_cast<bool>(device_);
}

void Renderer::log_gpu(const RendererDesc& desc)
{
    wgpu::AdapterInfo info;
    adapter_.GetInfo(&info);
    static const char* const kBackends[] = {"undefined", "null",   "WebGPU", "D3D11",   "D3D12",
                                            "Metal",     "Vulkan", "OpenGL", "OpenGLES"};
    auto backend = static_cast<uint32_t>(info.backendType);
    GAMIC_INFO("render", "GPU: %s (%s via Dawn), virtual resolution %dx%d%s", to_string(info.device).c_str(),
               backend < std::size(kBackends) ? kBackends[backend] : "?", width_, height_,
               desc.debug_gpu ? " [--gpu-debug: Dawn validation is always on]" : "");
}

// BGRA8 when the surface offers it (what the pipelines are tuned for), else its first format.
bool Renderer::choose_surface_format()
{
    wgpu::SurfaceCapabilities capabilities;
    surface_.GetCapabilities(adapter_, &capabilities);
    if (capabilities.formatCount == 0)
    {
        return false;
    }
    surface_format_ = capabilities.formats[0];
    for (size_t i = 0; i < capabilities.formatCount; ++i)
    {
        if (capabilities.formats[i] == wgpu::TextureFormat::BGRA8Unorm)
        {
            surface_format_ = capabilities.formats[i];
        }
    }
    return true;
}

void Renderer::configure_surface()
{
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    if (width <= 0 || height <= 0)
    {
        return;
    }
    if (static_cast<uint32_t>(width) == surface_width_ && static_cast<uint32_t>(height) == surface_height_)
    {
        return;
    }
    wgpu::SurfaceConfiguration config;
    config.device = device_;
    config.format = surface_format_;
    config.usage = wgpu::TextureUsage::RenderAttachment;
    config.width = static_cast<uint32_t>(width);
    config.height = static_cast<uint32_t>(height);
    config.presentMode = wgpu::PresentMode::Fifo;
    config.alphaMode = wgpu::CompositeAlphaMode::Auto;
    surface_.Configure(&config);
    surface_width_ = config.width;
    surface_height_ = config.height;
}

// ---- Readback ---------------------------------------------------------------------------------
bool Renderer::read_texture(const wgpu::Texture& texture, uint32_t width, uint32_t height,
                            std::vector<uint8_t>& rgba)
{
    const uint32_t row = (width * 4 + 255) & ~255u; // bytesPerRow must be a multiple of 256
    wgpu::BufferDescriptor buffer_desc;
    buffer_desc.size = static_cast<uint64_t>(row) * height;
    buffer_desc.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
    wgpu::Buffer buffer = device_.CreateBuffer(&buffer_desc);
    wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
    wgpu::TexelCopyTextureInfo src;
    src.texture = texture;
    wgpu::TexelCopyBufferInfo dst;
    dst.buffer = buffer;
    dst.layout.bytesPerRow = row;
    dst.layout.rowsPerImage = height;
    wgpu::Extent3D size{width, height, 1};
    encoder.CopyTextureToBuffer(&src, &dst, &size);
    wgpu::CommandBuffer commands = encoder.Finish();
    queue_.Submit(1, &commands);
    bool mapped = false;
    wait(buffer.MapAsync(wgpu::MapMode::Read, 0, static_cast<size_t>(buffer_desc.size),
                         wgpu::CallbackMode::WaitAnyOnly, [&](wgpu::MapAsyncStatus status, wgpu::StringView)
    { mapped = status == wgpu::MapAsyncStatus::Success; }));
    if (!mapped)
    {
        return false;
    }
    const auto* mapped_bytes =
        static_cast<const uint8_t*>(buffer.GetConstMappedRange(0, static_cast<size_t>(buffer_desc.size)));
    rgba.resize(static_cast<size_t>(width) * height * 4);
    for (uint32_t y = 0; y < height; ++y)
    {
        std::memcpy(&rgba[static_cast<size_t>(y) * width * 4], mapped_bytes + static_cast<size_t>(y) * row,
                    width * 4);
    }
    buffer.Unmap();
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
    surface_width_ = surface_height_ = 0;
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
    output_width_ = width_;
    scene_width_ = width_;
    output_height_ = height_;
    scene_height_ = height_;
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
        bloom_view_[i] = nullptr;
        bloom_[i] = nullptr;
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
    surface_width_ = surface_height_ = 0;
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
