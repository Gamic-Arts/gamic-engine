// Renderer: WGSL loading (#include expansion), built-in pipelines, game materials, shader hot reload.
#include "render/renderer.h"
#include "render/renderer_internal.h"

#include "core/log.h"

#include <SDL3/SDL_timer.h>

#include <fstream>
#include <regex>
#include <sstream>

namespace gamic {
namespace {

const char* const kEngineShaders[] = {
    "common.wgsl",  "mesh.wgsl", "shadow.wgsl",   "sprite.wgsl",        "line.wgsl", "fx.wgsl",
    "blit.wgsl",    "post.wgsl", "material.wgsl", "post_material.wgsl", "ui.wgsl",   "material_skinned.wgsl",
    "shadows.wgsl", "lit2d.wgsl"};

int count_lines(const std::string& text)
{
    int count = 0;
    for (char character : text)
    {
        count += character == '\n';
    }
    return count;
}

// Dawn reports ":<line>:<col> error"; shift lines so they point into the game's own file.
std::string shift_lines(const std::string& message, int offset)
{
    if (offset == 0)
    {
        return message;
    }
    static const std::regex kLineColumn(R"(:(\d+):(\d+))");
    std::string out;
    auto begin = std::sregex_iterator(message.begin(), message.end(), kLineColumn);
    size_t last = 0;
    for (auto it = begin; it != std::sregex_iterator(); ++it)
    {
        const int line = std::stoi((*it)[1]) - offset;
        out += message.substr(last, static_cast<size_t>(it->position()) - last);
        out += line > 0 ? ":" + std::to_string(line) + ":" + (*it)[2].str()
                        : (*it)[0].str() + " (engine prelude)";
        last = static_cast<size_t>(it->position() + it->length());
    }
    return out + message.substr(last);
}

// Reads a game shader, expanding `#include "file"` lines relative to the including file.
std::string read_file(const std::string& path, int depth = 0)
{
    std::ifstream file(path);
    if (!file || depth > 8)
    {
        return {};
    }
    std::ostringstream out;
    std::string line;
    while (std::getline(file, line))
    {
        if (line.rfind("#include \"", 0) == 0)
        {
            const std::string included = line.substr(10, line.find('"', 10) - 10);
            out << read_file((std::filesystem::path(path).parent_path() / included).string(), depth + 1);
        }
        else
        {
            out << line << "\n";
        }
    }
    return out.str();
}

std::filesystem::file_time_type mtime_of(const std::string& path)
{
    std::error_code ignored;
    return std::filesystem::last_write_time(path, ignored);
}

} // namespace

// Reads engine/shaders/<name>, expanding `#include "file"` lines (WGSL has no preprocessor).
std::string Renderer::load_shader_source(const std::string& name, std::string* error) const
{
    std::ifstream file(std::filesystem::path(shader_dir_) / name);
    if (!file)
    {
        if (error)
        {
            *error = "cannot read shader " + (std::filesystem::path(shader_dir_) / name).string();
        }
        return {};
    }
    std::ostringstream out;
    std::string line;
    while (std::getline(file, line))
    {
        if (line.rfind("#include \"", 0) == 0)
        {
            const std::string included = line.substr(10, line.find('"', 10) - 10);
            const std::string body = load_shader_source(included, error);
            if (body.empty())
            {
                return {};
            }
            out << body;
        }
        else
        {
            out << line << "\n";
        }
    }
    return out.str();
}

bool Renderer::pop_errors(std::string& message)
{
    bool ok = true;
    wait(device_.PopErrorScope(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView text)
    {
        if (status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError)
        {
            ok = false;
            message = to_string(text);
        }
    }));
    return ok;
}

wgpu::PipelineLayout Renderer::pipeline_layout(std::initializer_list<wgpu::BindGroupLayout> groups)
{
    std::vector<wgpu::BindGroupLayout> list(groups);
    wgpu::PipelineLayoutDescriptor layout_desc;
    layout_desc.bindGroupLayoutCount = list.size();
    layout_desc.bindGroupLayouts = list.data();
    return device_.CreatePipelineLayout(&layout_desc);
}

// Compiles in its own error scope so failures name the file (prelude_lines: lines before the
// game's code, subtracted from reported line numbers).
wgpu::ShaderModule Renderer::compile(const std::string& source, const std::string& label, int prelude_lines,
                                     std::string* error)
{
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);
    wgpu::ShaderSourceWGSL wgsl;
    wgsl.code = source.c_str();
    wgpu::ShaderModuleDescriptor module_desc;
    module_desc.nextInChain = &wgsl;
    module_desc.label = label.c_str();
    wgpu::ShaderModule module = device_.CreateShaderModule(&module_desc);
    std::string message;
    if (!pop_errors(message))
    {
        if (error)
        {
            *error = label + ": " + shift_lines(message, prelude_lines);
        }
        return nullptr;
    }
    return module;
}

namespace {

struct PipeSpec
{
    const char* label;
    const wgpu::ShaderModule* module;
    const char* vertex_entry;
    const char* fragment_entry; // null = depth only
    const wgpu::VertexBufferLayout* vertex;
    const wgpu::PipelineLayout* layout;
    wgpu::PrimitiveTopology topology;
    BlendMode blend;
    bool depth; // has a depth attachment
    wgpu::CompareFunction compare;
    bool depth_write;
    wgpu::TextureFormat color;
    CullMode cull = CullMode::None;
    uint32_t samples = 1; // the scene pass's MSAA sample count
};

wgpu::CullMode to_wgpu(CullMode cull)
{
    switch (cull)
    {
    case CullMode::Back:
        return wgpu::CullMode::Back;
    case CullMode::Front:
        return wgpu::CullMode::Front;
    default:
        return wgpu::CullMode::None;
    }
}

wgpu::RenderPipeline make_pipeline(const wgpu::Device& device, const PipeSpec& spec)
{
    wgpu::BlendState alpha;
    alpha.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::SrcAlpha,
                   wgpu::BlendFactor::OneMinusSrcAlpha};
    alpha.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One, wgpu::BlendFactor::OneMinusSrcAlpha};
    wgpu::BlendState premultiplied;
    premultiplied.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One,
                           wgpu::BlendFactor::OneMinusSrcAlpha};
    premultiplied.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One,
                           wgpu::BlendFactor::OneMinusSrcAlpha};
    wgpu::BlendState additive;
    additive.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::SrcAlpha, wgpu::BlendFactor::One};
    additive.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::Zero, wgpu::BlendFactor::One};

    wgpu::RenderPipelineDescriptor pipeline_desc;
    pipeline_desc.label = spec.label;
    pipeline_desc.layout = *spec.layout;
    pipeline_desc.vertex.module = *spec.module;
    pipeline_desc.vertex.entryPoint = spec.vertex_entry;
    pipeline_desc.vertex.bufferCount = spec.vertex ? 1 : 0;
    pipeline_desc.vertex.buffers = spec.vertex;
    pipeline_desc.primitive.topology = spec.topology;
    pipeline_desc.primitive.cullMode = to_wgpu(spec.cull);
    pipeline_desc.primitive.frontFace = wgpu::FrontFace::CCW;
    pipeline_desc.multisample.count = spec.samples;
    wgpu::DepthStencilState depth_state;
    depth_state.format = kDepthFormat;
    depth_state.depthWriteEnabled = spec.depth_write ? wgpu::OptionalBool::True : wgpu::OptionalBool::False;
    depth_state.depthCompare = spec.compare;
    if (spec.depth)
    {
        pipeline_desc.depthStencil = &depth_state;
    }
    wgpu::ColorTargetState target;
    target.format = spec.color;
    if (spec.blend == BlendMode::Alpha)
    {
        target.blend = &alpha;
    }
    if (spec.blend == BlendMode::Additive)
    {
        target.blend = &additive;
    }
    if (spec.blend == BlendMode::Premultiplied)
    {
        target.blend = &premultiplied;
    }
    wgpu::FragmentState fragment;
    fragment.module = *spec.module;
    fragment.entryPoint = spec.fragment_entry;
    fragment.targetCount = 1;
    fragment.targets = &target;
    if (spec.fragment_entry)
    {
        pipeline_desc.fragment = &fragment;
    }
    return device.CreateRenderPipeline(&pipeline_desc);
}

wgpu::VertexAttribute attribute(wgpu::VertexFormat format, uint64_t offset, uint32_t location)
{
    wgpu::VertexAttribute result;
    result.format = format;
    result.offset = offset;
    result.shaderLocation = location;
    return result;
}

wgpu::VertexBufferLayout vertex_layout(const wgpu::VertexAttribute* attributes, size_t count, uint64_t stride)
{
    wgpu::VertexBufferLayout layout;
    layout.arrayStride = stride;
    layout.attributeCount = count;
    layout.attributes = attributes;
    return layout;
}

// Vertex attributes per vertex type; the locations match the shaders' VertexIn structs.
using Format = wgpu::VertexFormat;
const wgpu::VertexAttribute kMeshAttributes[] = {attribute(Format::Float32x3, offsetof(MeshVertex, px), 0),
                                                 attribute(Format::Float32x3, offsetof(MeshVertex, nx), 1),
                                                 attribute(Format::Float32x2, offsetof(MeshVertex, u), 2),
                                                 attribute(Format::Unorm8x4, offsetof(MeshVertex, rgba), 5)};
const wgpu::VertexAttribute kSkinnedAttributes[] = {
    attribute(Format::Float32x3, offsetof(SkinnedVertex, px), 0),
    attribute(Format::Float32x3, offsetof(SkinnedVertex, nx), 1),
    attribute(Format::Float32x2, offsetof(SkinnedVertex, u), 2),
    attribute(Format::Uint8x4, offsetof(SkinnedVertex, joints), 3),
    attribute(Format::Float32x4, offsetof(SkinnedVertex, weights), 4),
    attribute(Format::Unorm8x4, offsetof(SkinnedVertex, color), 5)};
const wgpu::VertexAttribute kSkinnedShadowAttributes[] = {
    attribute(Format::Float32x3, offsetof(SkinnedVertex, px), 0),
    attribute(Format::Uint8x4, offsetof(SkinnedVertex, joints), 3),
    attribute(Format::Float32x4, offsetof(SkinnedVertex, weights), 4)};
const wgpu::VertexAttribute kFxAttributes[] = {attribute(Format::Float32x3, offsetof(FxVertex, x), 0),
                                               attribute(Format::Float32x2, offsetof(FxVertex, u), 1),
                                               attribute(Format::Float32x4, offsetof(FxVertex, r), 2)};
const wgpu::VertexAttribute kUiAttributes[] = {attribute(Format::Float32x2, offsetof(UiVertex, x), 0),
                                               attribute(Format::Unorm8x4, offsetof(UiVertex, rgba), 1),
                                               attribute(Format::Float32x2, offsetof(UiVertex, u), 2)};

// Entry points wrapped around a post material's `fn post(uv: vec2f) -> vec4f`: a fullscreen triangle.
const char* const kPostEntryPoints = R"(
struct GamicPostVSOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f };
@vertex fn gamic_post_vs(@builtin(vertex_index) i: u32) -> GamicPostVSOut {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return GamicPostVSOut(vec4f(p * 2.0 - 1.0, 0.0, 1.0), vec2f(p.x, 1.0 - p.y));
}
@fragment fn gamic_post_fs(i: GamicPostVSOut) -> @location(0) vec4f { return post(i.uv); }
)";

// The pipeline for a game's mesh material (drawn in the scene pass with reversed-Z depth).
PipeSpec mesh_material_spec(const MaterialDesc& desc, const wgpu::ShaderModule& module,
                            const wgpu::VertexBufferLayout& vertices, const wgpu::PipelineLayout& layout,
                            int msaa)
{
    return {desc.name.c_str(),
            &module,
            "vs_main",
            "fs_main",
            &vertices,
            &layout,
            wgpu::PrimitiveTopology::TriangleList,
            desc.blend,
            true,
            desc.depth_test ? wgpu::CompareFunction::GreaterEqual : wgpu::CompareFunction::Always,
            desc.depth_write,
            kSceneFormat,
            desc.cull,
            static_cast<uint32_t>(msaa)};
}

} // namespace

// Sprites and screen quads share one vertex type (a private Renderer type, so these live here).
wgpu::VertexBufferLayout Renderer::sprite_vertices()
{
    static const wgpu::VertexAttribute kAttributes[] = {
        attribute(Format::Float32x3, offsetof(SpriteVertex, x), 0),
        attribute(Format::Float32x2, offsetof(SpriteVertex, u), 1),
        attribute(Format::Unorm8x4, offsetof(SpriteVertex, rgba), 2)};
    return vertex_layout(kAttributes, 3, sizeof(SpriteVertex));
}

wgpu::VertexBufferLayout Renderer::line_vertices()
{
    static const wgpu::VertexAttribute kAttributes[] = {
        attribute(Format::Float32x3, offsetof(LineVertex, x), 0),
        attribute(Format::Unorm8x4, offsetof(LineVertex, rgba), 1)};
    return vertex_layout(kAttributes, 2, sizeof(LineVertex));
}

bool Renderer::compile_engine_shaders(EngineShaders& shaders, std::string& message)
{
    const std::pair<const char*, wgpu::ShaderModule EngineShaders::*> files[] = {
        {"mesh.wgsl", &EngineShaders::mesh},     {"shadow.wgsl", &EngineShaders::shadow},
        {"sprite.wgsl", &EngineShaders::sprite}, {"line.wgsl", &EngineShaders::line},
        {"fx.wgsl", &EngineShaders::fx},         {"blit.wgsl", &EngineShaders::blit},
        {"post.wgsl", &EngineShaders::post},     {"ui.wgsl", &EngineShaders::ui},
        {"lit2d.wgsl", &EngineShaders::lit2d}};
    for (const auto& [name, module] : files)
    {
        const std::string source = load_shader_source(name, &message);
        if (!source.empty())
        {
            shaders.*module = compile(source, std::string("engine/shaders/") + name, 0, &message);
        }
        if (!(shaders.*module))
        {
            return false;
        }
    }
    return true;
}

bool Renderer::build_pipelines(std::string* error)
{
    EngineShaders shaders;
    std::string message;
    if (!compile_engine_shaders(shaders, message))
    {
        if (error)
        {
            *error = message;
        }
        return false;
    }
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);
    Pipelines pipelines;
    create_scene_pipelines(shaders, pipelines);
    create_screen_pipelines(shaders, pipelines);
    create_lit_pipelines(shaders, pipelines);
    if (!pop_errors(message))
    {
        if (error)
        {
            *error = "pipeline error: " + message;
        }
        return false;
    }
    pipes_ = std::move(pipelines);
    shader_files_.clear();
    for (const char* name : kEngineShaders)
    {
        shader_files_.push_back({name, mtime_of((std::filesystem::path(shader_dir_) / name).string())});
    }
    return true;
}

// Meshes, shadows, world sprites, lines and effects: drawn into the HDR scene (or the shadow map).
void Renderer::create_scene_pipelines(const EngineShaders& shaders, Pipelines& pipelines)
{
    using Topology = wgpu::PrimitiveTopology;
    using Compare = wgpu::CompareFunction;
    using Blend = BlendMode;
    const auto hdr = kSceneFormat;
    const wgpu::PipelineLayout mesh_layout = pipeline_layout({bgl_frame_, bgl_object_, bgl_material_});
    const wgpu::PipelineLayout shadow_layout = pipeline_layout({bgl_frame_, bgl_object_});
    const wgpu::PipelineLayout sprite_layout = pipeline_layout({bgl_camera_, bgl_texture_});
    const wgpu::PipelineLayout line_layout = pipeline_layout({bgl_camera_});
    const wgpu::VertexBufferLayout mesh = vertex_layout(kMeshAttributes, 4, sizeof(MeshVertex));
    const wgpu::VertexBufferLayout mesh_position = vertex_layout(kMeshAttributes, 1, sizeof(MeshVertex));
    const wgpu::VertexBufferLayout skinned = vertex_layout(kSkinnedAttributes, 6, sizeof(SkinnedVertex));
    const wgpu::VertexBufferLayout skinned_shadow =
        vertex_layout(kSkinnedShadowAttributes, 3, sizeof(SkinnedVertex));
    const wgpu::VertexBufferLayout sprite = sprite_vertices();
    const wgpu::VertexBufferLayout line = line_vertices();
    const wgpu::VertexBufferLayout effects = vertex_layout(kFxAttributes, 3, sizeof(FxVertex));
    // the scene pass is multisampled and uses reversed-Z depth (nearer = greater)
    auto scene_pipeline = [&](PipeSpec spec)
    {
        spec.samples = static_cast<uint32_t>(msaa_);
        if (spec.compare == Compare::LessEqual)
        {
            spec.compare = Compare::GreaterEqual;
        }
        return make_pipeline(device_, spec);
    };
    // the shadow map is its own single-sampled pass with ordinary depth
    auto shadow_pipeline = [&](const PipeSpec& spec)
    {
        return make_pipeline(device_, spec);
    };
    pipelines.mesh =
        scene_pipeline({"mesh", &shaders.mesh, "vs_main", "fs_main", &mesh, &mesh_layout,
                        Topology::TriangleList, Blend::Opaque, true, Compare::LessEqual, true, hdr});
    pipelines.mesh_skinned =
        scene_pipeline({"mesh_skinned", &shaders.mesh, "vs_skinned", "fs_main", &skinned, &mesh_layout,
                        Topology::TriangleList, Blend::Opaque, true, Compare::LessEqual, true, hdr});
    pipelines.shadow =
        shadow_pipeline({"shadow", &shaders.shadow, "vs_main", nullptr, &mesh_position, &shadow_layout,
                         Topology::TriangleList, Blend::Opaque, true, Compare::LessEqual, true, hdr});
    pipelines.shadow_skinned = shadow_pipeline({"shadow_skinned", &shaders.shadow, "vs_skinned", nullptr,
                                                &skinned_shadow, &shadow_layout, Topology::TriangleList,
                                                Blend::Opaque, true, Compare::LessEqual, true, hdr});
    pipelines.sprite_world =
        scene_pipeline({"sprite_world", &shaders.sprite, "vs_main", "fs_main", &sprite, &sprite_layout,
                        Topology::TriangleList, Blend::Alpha, true, Compare::LessEqual, false, hdr});
    pipelines.line = scene_pipeline({"line", &shaders.line, "vs_main", "fs_main", &line, &line_layout,
                                     Topology::LineList, Blend::Alpha, true, Compare::LessEqual, false, hdr});
    pipelines.fx_alpha =
        scene_pipeline({"fx_alpha", &shaders.fx, "vs_main", "fs_main", &effects, &sprite_layout,
                        Topology::TriangleList, Blend::Alpha, true, Compare::LessEqual, false, hdr});
    pipelines.fx_add =
        scene_pipeline({"fx_add", &shaders.fx, "vs_main", "fs_main", &effects, &sprite_layout,
                        Topology::TriangleList, Blend::Additive, true, Compare::LessEqual, false, hdr});
}

// Screen-space quads, the bloom chain, the composite, the UI and the window blit: no depth.
void Renderer::create_screen_pipelines(const EngineShaders& shaders, Pipelines& pipelines)
{
    using Topology = wgpu::PrimitiveTopology;
    using Blend = BlendMode;
    const auto hdr = kSceneFormat;
    const auto ldr = kOutputFormat;
    const wgpu::PipelineLayout sprite_layout = pipeline_layout({bgl_camera_, bgl_texture_});
    const wgpu::PipelineLayout blit_layout = pipeline_layout({bgl_texture_});
    const wgpu::PipelineLayout post_layout = pipeline_layout({bgl_post_});
    const wgpu::PipelineLayout ui_layout = pipeline_layout({bgl_ui_, bgl_texture_});
    const wgpu::VertexBufferLayout sprite = sprite_vertices();
    const wgpu::VertexBufferLayout ui = vertex_layout(kUiAttributes, 3, sizeof(UiVertex));
    auto flat = [&](const char* label, const wgpu::ShaderModule& module, const char* fragment_entry,
                    const wgpu::VertexBufferLayout* vertices, const wgpu::PipelineLayout& layout, Blend blend,
                    wgpu::TextureFormat format)
    {
        return make_pipeline(device_, {label, &module, "vs_main", fragment_entry, vertices, &layout,
                                       Topology::TriangleList, blend, false, wgpu::CompareFunction::Always,
                                       false, format});
    };
    pipelines.screen_alpha =
        flat("screen_alpha", shaders.sprite, "fs_main", &sprite, sprite_layout, Blend::Alpha, ldr);
    pipelines.screen_add =
        flat("screen_add", shaders.sprite, "fs_main", &sprite, sprite_layout, Blend::Additive, ldr);
    pipelines.prefilter =
        flat("bloom prefilter", shaders.post, "fs_prefilter", nullptr, post_layout, Blend::Opaque, hdr);
    pipelines.downsample =
        flat("bloom down", shaders.post, "fs_downsample", nullptr, post_layout, Blend::Opaque, hdr);
    pipelines.upsample =
        flat("bloom up", shaders.post, "fs_upsample", nullptr, post_layout, Blend::Additive, hdr);
    pipelines.composite =
        flat("composite", shaders.post, "fs_composite", nullptr, post_layout, Blend::Opaque, ldr);
    pipelines.ui = flat("ui", shaders.ui, "fs_main", &ui, ui_layout, Blend::Premultiplied, ldr);
    if (surface_)
    {
        pipelines.blit =
            flat("blit", shaders.blit, "fs_main", nullptr, blit_layout, Blend::Opaque, surface_format_);
    }
}

bool Renderer::build_material(GpuMaterial& material, std::string* error)
{
    const MaterialDesc& desc = material.desc;
    material.mtime = mtime_of(desc.shader_path);
    auto fail = [&](const std::string& message)
    {
        if (error)
        {
            *error = message;
        }
        return false;
    };
    std::string message;
    const std::string prelude =
        load_shader_source(desc.post ? "post_material.wgsl" : "material.wgsl", &message);
    const std::string body = read_file(desc.shader_path);
    if (body.empty())
    {
        return fail("material " + desc.name + ": cannot read shader " + desc.shader_path);
    }
    if (prelude.empty())
    {
        return fail(message);
    }
    const std::string source = desc.post ? prelude + body + kPostEntryPoints : prelude + body;
    const wgpu::ShaderModule module = compile(source, desc.shader_path, count_lines(prelude), &message);
    if (!module)
    {
        return fail(message);
    }
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);
    wgpu::RenderPipeline pipeline;
    if (desc.post)
    {
        const wgpu::PipelineLayout layout = pipeline_layout({bgl_post_mat_, bgl_globals_});
        pipeline =
            make_pipeline(device_, {desc.name.c_str(), &module, "gamic_post_vs", "gamic_post_fs", nullptr,
                                    &layout, wgpu::PrimitiveTopology::TriangleList, BlendMode::Opaque, false,
                                    wgpu::CompareFunction::Always, false, kOutputFormat});
    }
    else
    {
        const wgpu::PipelineLayout layout = pipeline_layout({bgl_frame_, bgl_object_, bgl_material_});
        const wgpu::VertexBufferLayout vertices = vertex_layout(kMeshAttributes, 4, sizeof(MeshVertex));
        pipeline = make_pipeline(device_, mesh_material_spec(desc, module, vertices, layout, msaa_));
        build_material_skinned(material, body, layout);
    }
    if (!pop_errors(message))
    {
        const char* hint =
            desc.post ? " (post materials define fn post(uv: vec2f) -> vec4f)"
                      : " (mesh materials define vs_main(v: VertexIn) and fs_main; see docs/MATERIALS.md)";
        return fail("material " + desc.name + " (" + desc.shader_path + "): " + message + hint);
    }
    material.pipeline = std::move(pipeline);
    material.ok = true;
    return true;
}

// The skinned variant of a mesh material: the same body over material_skinned.wgsl. A failure only
// costs that variant (skinned draws fall back to the built-in look) and is logged.
void Renderer::build_material_skinned(GpuMaterial& material, const std::string& body,
                                      const wgpu::PipelineLayout& layout)
{
    const MaterialDesc& desc = material.desc;
    material.skinned_ok = false;
    std::string message;
    const std::string prelude = load_shader_source("material_skinned.wgsl", &message);
    if (prelude.empty())
    {
        return;
    }
    const wgpu::ShaderModule module =
        compile(prelude + body, desc.shader_path + " (skinned)", count_lines(prelude), &message);
    if (!module)
    {
        GAMIC_WARN("render", "material %s on skinned meshes: %s", desc.name.c_str(), message.c_str());
        return;
    }
    const wgpu::VertexBufferLayout vertices = vertex_layout(kSkinnedAttributes, 6, sizeof(SkinnedVertex));
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);
    wgpu::RenderPipeline pipeline =
        make_pipeline(device_, mesh_material_spec(desc, module, vertices, layout, msaa_));
    if (!pop_errors(message))
    {
        GAMIC_WARN("render", "material %s on skinned meshes: %s", desc.name.c_str(), message.c_str());
        return;
    }
    material.pipeline_skinned = std::move(pipeline);
    material.skinned_ok = true;
}

bool Renderer::set_material(uint32_t id, const MaterialDesc& desc, std::string* error)
{
    if (!device_ || id == 0)
    {
        return true;
    }
    if (materials_.size() <= id)
    {
        materials_.resize(id + 1);
    }
    GpuMaterial& material = materials_[id];
    material.desc = desc;
    material.ok = false;
    std::string message;
    if (build_material(material, &message))
    {
        return true;
    }
    GAMIC_ERROR("render", "%s", message.c_str());
    if (error)
    {
        *error = message;
    }
    return false;
}

void Renderer::poll_shader_reload()
{
    if (!device_)
    {
        return;
    }
    const double now = static_cast<double>(SDL_GetTicksNS()) * 1e-9;
    if (now < next_shader_poll_)
    {
        return;
    }
    next_shader_poll_ = now + 0.5;
    bool engine_changed = false;
    for (const auto& file : shader_files_)
    {
        if (mtime_of((std::filesystem::path(shader_dir_) / file.name).string()) != file.mtime)
        {
            engine_changed = true;
        }
    }
    if (engine_changed)
    {
        std::string message;
        if (build_pipelines(&message))
        {
            GAMIC_INFO("render", "engine shaders reloaded");
        }
        else
        {
            GAMIC_ERROR("render", "shader reload failed (keeping previous shaders): %s", message.c_str());
            for (auto& file : shader_files_)
            {
                file.mtime = mtime_of((std::filesystem::path(shader_dir_) / file.name).string());
            }
        }
    }
    for (size_t id = 1; id < materials_.size(); ++id)
    {
        GpuMaterial& material = materials_[id];
        if (material.desc.shader_path.empty() ||
            (!engine_changed && mtime_of(material.desc.shader_path) == material.mtime))
        {
            continue;
        }
        GpuMaterial next = material;
        std::string message;
        if (build_material(next, &message))
        {
            material = std::move(next);
            GAMIC_INFO("render", "material %s reloaded", material.desc.name.c_str());
        }
        else
        {
            material.mtime = mtime_of(material.desc.shader_path); // don't retry until it changes again
            GAMIC_ERROR("render", "material reload failed (keeping the previous version): %s",
                        message.c_str());
        }
    }
}

} // namespace gamic
