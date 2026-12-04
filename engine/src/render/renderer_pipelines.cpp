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
    "common.wgsl", "mesh.wgsl", "shadow.wgsl",   "sprite.wgsl",        "line.wgsl", "fx.wgsl",
    "blit.wgsl",   "post.wgsl", "material.wgsl", "post_material.wgsl", "ui.wgsl",   "material_skinned.wgsl",
    "shadows.wgsl"};

int count_lines(const std::string& s)
{
    int n = 0;
    for (char c : s)
    {
        n += c == '\n';
    }
    return n;
}

// Dawn reports ":<line>:<col> error"; shift lines so they point into the game's own file.
std::string shift_lines(const std::string& msg, int offset)
{
    if (offset == 0)
    {
        return msg;
    }
    static const std::regex re(R"(:(\d+):(\d+))");
    std::string out;
    auto begin = std::sregex_iterator(msg.begin(), msg.end(), re);
    size_t last = 0;
    for (auto it = begin; it != std::sregex_iterator(); ++it)
    {
        const int line = std::stoi((*it)[1]) - offset;
        out += msg.substr(last, static_cast<size_t>(it->position()) - last);
        out += line > 0 ? ":" + std::to_string(line) + ":" + (*it)[2].str()
                        : (*it)[0].str() + " (engine prelude)";
        last = static_cast<size_t>(it->position() + it->length());
    }
    return out + msg.substr(last);
}

// Reads a game shader, expanding `#include "file"` lines relative to the including file.
std::string read_file(const std::string& path, int depth = 0)
{
    std::ifstream in(path);
    if (!in || depth > 8)
    {
        return {};
    }
    std::ostringstream out;
    std::string line;
    while (std::getline(in, line))
    {
        if (line.rfind("#include \"", 0) == 0)
        {
            const std::string inc = line.substr(10, line.find('"', 10) - 10);
            out << read_file((std::filesystem::path(path).parent_path() / inc).string(), depth + 1);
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
    std::error_code ec;
    return std::filesystem::last_write_time(path, ec);
}

} // namespace

// Reads engine/shaders/<name>, expanding `#include "file"` lines (WGSL has no preprocessor).
std::string Renderer::load_shader_source(const std::string& name, std::string* error) const
{
    std::ifstream in(std::filesystem::path(shader_dir_) / name);
    if (!in)
    {
        if (error)
        {
            *error = "cannot read shader " + (std::filesystem::path(shader_dir_) / name).string();
        }
        return {};
    }
    std::ostringstream out;
    std::string line;
    while (std::getline(in, line))
    {
        if (line.rfind("#include \"", 0) == 0)
        {
            std::string inc = line.substr(10, line.find('"', 10) - 10);
            std::string body = load_shader_source(inc, error);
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

// Compiles in its own error scope so failures name the file (prelude_lines: lines before the
// game's code, subtracted from reported line numbers).
wgpu::ShaderModule Renderer::compile(const std::string& source, const std::string& label, int prelude_lines,
                                     std::string* error)
{
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);
    wgpu::ShaderSourceWGSL wgsl;
    wgsl.code = source.c_str();
    wgpu::ShaderModuleDescriptor d;
    d.nextInChain = &wgsl;
    d.label = label.c_str();
    wgpu::ShaderModule m = device_.CreateShaderModule(&d);
    bool ok = true;
    wait(device_.PopErrorScope(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView msg)
    {
        if (status == wgpu::PopErrorScopeStatus::Success && type == wgpu::ErrorType::NoError)
        {
            return;
        }
        ok = false;
        if (error)
        {
            *error = label + ": " + shift_lines(to_string(msg), prelude_lines);
        }
    }));
    return ok ? m : nullptr;
}

namespace {

struct PipeSpec
{
    const char* label;
    const wgpu::ShaderModule* module;
    const char* vs;
    const char* fs; // null = depth only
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

wgpu::RenderPipeline make_pipeline(const wgpu::Device& device, const PipeSpec& s)
{
    wgpu::BlendState alpha;
    alpha.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::SrcAlpha,
                   wgpu::BlendFactor::OneMinusSrcAlpha};
    alpha.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One, wgpu::BlendFactor::OneMinusSrcAlpha};
    wgpu::BlendState premul;
    premul.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One, wgpu::BlendFactor::OneMinusSrcAlpha};
    premul.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::One, wgpu::BlendFactor::OneMinusSrcAlpha};
    wgpu::BlendState additive;
    additive.color = {wgpu::BlendOperation::Add, wgpu::BlendFactor::SrcAlpha, wgpu::BlendFactor::One};
    additive.alpha = {wgpu::BlendOperation::Add, wgpu::BlendFactor::Zero, wgpu::BlendFactor::One};

    wgpu::RenderPipelineDescriptor d;
    d.label = s.label;
    d.layout = *s.layout;
    d.vertex.module = *s.module;
    d.vertex.entryPoint = s.vs;
    d.vertex.bufferCount = s.vertex ? 1 : 0;
    d.vertex.buffers = s.vertex;
    d.primitive.topology = s.topology;
    d.primitive.cullMode = s.cull == CullMode::Back    ? wgpu::CullMode::Back
                           : s.cull == CullMode::Front ? wgpu::CullMode::Front
                                                       : wgpu::CullMode::None;
    d.primitive.frontFace = wgpu::FrontFace::CCW;
    d.multisample.count = s.samples;
    wgpu::DepthStencilState ds;
    ds.format = kDepthFormat;
    ds.depthWriteEnabled = s.depth_write ? wgpu::OptionalBool::True : wgpu::OptionalBool::False;
    ds.depthCompare = s.compare;
    if (s.depth)
    {
        d.depthStencil = &ds;
    }
    wgpu::ColorTargetState target;
    target.format = s.color;
    if (s.blend == BlendMode::Alpha)
    {
        target.blend = &alpha;
    }
    if (s.blend == BlendMode::Additive)
    {
        target.blend = &additive;
    }
    if (s.blend == BlendMode::Premultiplied)
    {
        target.blend = &premul;
    }
    wgpu::FragmentState fs;
    fs.module = *s.module;
    fs.entryPoint = s.fs;
    fs.targetCount = 1;
    fs.targets = &target;
    if (s.fs)
    {
        d.fragment = &fs;
    }
    return device.CreateRenderPipeline(&d);
}

wgpu::VertexAttribute attr(wgpu::VertexFormat f, uint64_t offset, uint32_t loc)
{
    wgpu::VertexAttribute a;
    a.format = f;
    a.offset = offset;
    a.shaderLocation = loc;
    return a;
}

wgpu::VertexBufferLayout vbl(const wgpu::VertexAttribute* a, size_t n, uint64_t stride)
{
    wgpu::VertexBufferLayout l;
    l.arrayStride = stride;
    l.attributeCount = n;
    l.attributes = a;
    return l;
}

using VF = wgpu::VertexFormat;
const wgpu::VertexAttribute kMeshAttrs[] = {
    attr(VF::Float32x3, offsetof(MeshVertex, px), 0), attr(VF::Float32x3, offsetof(MeshVertex, nx), 1),
    attr(VF::Float32x2, offsetof(MeshVertex, u), 2), attr(VF::Unorm8x4, offsetof(MeshVertex, rgba), 5)};

} // namespace

bool Renderer::build_pipelines(std::string* error)
{
    std::string err;
    const char* names[] = {"mesh.wgsl", "shadow.wgsl", "sprite.wgsl", "line.wgsl",
                           "fx.wgsl",   "blit.wgsl",   "post.wgsl",   "ui.wgsl"};
    wgpu::ShaderModule mods[8];
    for (int i = 0; i < 8; ++i)
    {
        std::string src = load_shader_source(names[i], &err);
        if (!src.empty())
        {
            mods[i] = compile(src, std::string("engine/shaders/") + names[i], 0, &err);
        }
        if (!mods[i])
        {
            if (error)
            {
                *error = err;
            }
            return false;
        }
    }
    const wgpu::ShaderModule &m_mesh = mods[0], &m_shadow = mods[1], &m_sprite = mods[2], &m_line = mods[3],
                             &m_fx = mods[4], &m_blit = mods[5], &m_post = mods[6], &m_ui = mods[7];

    auto pipeline_layout = [&](std::initializer_list<wgpu::BindGroupLayout> groups)
    {
        std::vector<wgpu::BindGroupLayout> v(groups);
        wgpu::PipelineLayoutDescriptor d;
        d.bindGroupLayoutCount = v.size();
        d.bindGroupLayouts = v.data();
        return device_.CreatePipelineLayout(&d);
    };
    const wgpu::PipelineLayout pl_mesh = pipeline_layout({bgl_frame_, bgl_object_, bgl_material_});
    const wgpu::PipelineLayout pl_shadow = pipeline_layout({bgl_frame_, bgl_object_});
    const wgpu::PipelineLayout pl_sprite = pipeline_layout({bgl_camera_, bgl_texture_});
    const wgpu::PipelineLayout pl_line = pipeline_layout({bgl_camera_});
    const wgpu::PipelineLayout pl_blit = pipeline_layout({bgl_texture_});
    const wgpu::PipelineLayout pl_post = pipeline_layout({bgl_post_});
    const wgpu::PipelineLayout pl_ui = pipeline_layout({bgl_ui_, bgl_texture_});

    const wgpu::VertexAttribute skin_attrs[] = {attr(VF::Float32x3, offsetof(SkinnedVertex, px), 0),
                                                attr(VF::Float32x3, offsetof(SkinnedVertex, nx), 1),
                                                attr(VF::Float32x2, offsetof(SkinnedVertex, u), 2),
                                                attr(VF::Uint8x4, offsetof(SkinnedVertex, joints), 3),
                                                attr(VF::Float32x4, offsetof(SkinnedVertex, weights), 4),
                                                attr(VF::Unorm8x4, offsetof(SkinnedVertex, color), 5)};
    const wgpu::VertexAttribute skin_shadow_attrs[] = {
        attr(VF::Float32x3, offsetof(SkinnedVertex, px), 0),
        attr(VF::Uint8x4, offsetof(SkinnedVertex, joints), 3),
        attr(VF::Float32x4, offsetof(SkinnedVertex, weights), 4)};
    const wgpu::VertexAttribute sprite_attrs[] = {attr(VF::Float32x3, offsetof(SpriteVertex, x), 0),
                                                  attr(VF::Float32x2, offsetof(SpriteVertex, u), 1),
                                                  attr(VF::Unorm8x4, offsetof(SpriteVertex, rgba), 2)};
    const wgpu::VertexAttribute line_attrs[] = {attr(VF::Float32x3, offsetof(LineVertex, x), 0),
                                                attr(VF::Unorm8x4, offsetof(LineVertex, rgba), 1)};
    const wgpu::VertexAttribute fx_attrs[] = {attr(VF::Float32x3, offsetof(FxVertex, x), 0),
                                              attr(VF::Float32x2, offsetof(FxVertex, u), 1),
                                              attr(VF::Float32x4, offsetof(FxVertex, r), 2)};
    const wgpu::VertexBufferLayout vb_mesh = vbl(kMeshAttrs, 4, sizeof(MeshVertex));
    const wgpu::VertexBufferLayout vb_mesh_pos = vbl(kMeshAttrs, 1, sizeof(MeshVertex));
    const wgpu::VertexBufferLayout vb_skin = vbl(skin_attrs, 6, sizeof(SkinnedVertex));
    const wgpu::VertexBufferLayout vb_skin_shadow = vbl(skin_shadow_attrs, 3, sizeof(SkinnedVertex));
    const wgpu::VertexBufferLayout vb_sprite = vbl(sprite_attrs, 3, sizeof(SpriteVertex));
    const wgpu::VertexBufferLayout vb_line = vbl(line_attrs, 2, sizeof(LineVertex));
    const wgpu::VertexBufferLayout vb_fx = vbl(fx_attrs, 3, sizeof(FxVertex));
    const wgpu::VertexAttribute ui_attrs[] = {attr(VF::Float32x2, offsetof(UiVertex, x), 0),
                                              attr(VF::Unorm8x4, offsetof(UiVertex, rgba), 1),
                                              attr(VF::Float32x2, offsetof(UiVertex, u), 2)};
    const wgpu::VertexBufferLayout vb_ui = vbl(ui_attrs, 3, sizeof(UiVertex));

    using T = wgpu::PrimitiveTopology;
    using C = wgpu::CompareFunction;
    using B = BlendMode;
    const auto hdr = kSceneFormat;
    const auto ldr = kOutputFormat;
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);
    Pipelines p;
    auto mk = [&](const PipeSpec& s)
    {
        return make_pipeline(device_, s);
    };
    const auto samples = static_cast<uint32_t>(msaa_);
    auto mk_scene = [&](PipeSpec s) {   // drawn in the (MSAA, reversed-Z) scene pass
        s.samples = samples;
        if (s.compare == C::LessEqual){ s.compare = C::GreaterEqual;
}
        return make_pipeline(device_, s);
    };
    p.mesh = mk_scene({"mesh", &m_mesh, "vs_main", "fs_main", &vb_mesh, &pl_mesh, T::TriangleList, B::Opaque,
                       true, C::LessEqual, true, hdr});
    p.mesh_skinned = mk_scene({"mesh_skinned", &m_mesh, "vs_skinned", "fs_main", &vb_skin, &pl_mesh,
                               T::TriangleList, B::Opaque, true, C::LessEqual, true, hdr});
    p.shadow = mk({"shadow", &m_shadow, "vs_main", nullptr, &vb_mesh_pos, &pl_shadow, T::TriangleList,
                   B::Opaque, true, C::LessEqual, true, hdr});
    p.shadow_skinned = mk({"shadow_skinned", &m_shadow, "vs_skinned", nullptr, &vb_skin_shadow, &pl_shadow,
                           T::TriangleList, B::Opaque, true, C::LessEqual, true, hdr});
    p.sprite_world = mk_scene({"sprite_world", &m_sprite, "vs_main", "fs_main", &vb_sprite, &pl_sprite,
                               T::TriangleList, B::Alpha, true, C::LessEqual, false, hdr});
    p.line = mk_scene({"line", &m_line, "vs_main", "fs_main", &vb_line, &pl_line, T::LineList, B::Alpha, true,
                       C::LessEqual, false, hdr});
    p.fx_alpha = mk_scene({"fx_alpha", &m_fx, "vs_main", "fs_main", &vb_fx, &pl_sprite, T::TriangleList,
                           B::Alpha, true, C::LessEqual, false, hdr});
    p.fx_add = mk_scene({"fx_add", &m_fx, "vs_main", "fs_main", &vb_fx, &pl_sprite, T::TriangleList,
                         B::Additive, true, C::LessEqual, false, hdr});
    p.screen_alpha = mk({"screen_alpha", &m_sprite, "vs_main", "fs_main", &vb_sprite, &pl_sprite,
                         T::TriangleList, B::Alpha, false, C::Always, false, ldr});
    p.screen_add = mk({"screen_add", &m_sprite, "vs_main", "fs_main", &vb_sprite, &pl_sprite, T::TriangleList,
                       B::Additive, false, C::Always, false, ldr});
    p.prefilter = mk({"bloom prefilter", &m_post, "vs_main", "fs_prefilter", nullptr, &pl_post,
                      T::TriangleList, B::Opaque, false, C::Always, false, hdr});
    p.downsample = mk({"bloom down", &m_post, "vs_main", "fs_downsample", nullptr, &pl_post, T::TriangleList,
                       B::Opaque, false, C::Always, false, hdr});
    p.upsample = mk({"bloom up", &m_post, "vs_main", "fs_upsample", nullptr, &pl_post, T::TriangleList,
                     B::Additive, false, C::Always, false, hdr});
    p.composite = mk({"composite", &m_post, "vs_main", "fs_composite", nullptr, &pl_post, T::TriangleList,
                      B::Opaque, false, C::Always, false, ldr});
    p.ui = mk({"ui", &m_ui, "vs_main", "fs_main", &vb_ui, &pl_ui, T::TriangleList, B::Premultiplied, false,
               C::Always, false, ldr});
    if (surface_)
    {
        p.blit = mk({"blit", &m_blit, "vs_main", "fs_main", nullptr, &pl_blit, T::TriangleList, B::Opaque,
                     false, C::Always, false, surface_format_});
    }
    bool ok = true;
    wait(device_.PopErrorScope(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView msg)
    {
        if (status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError)
        {
            ok = false;
            err = to_string(msg);
        }
    }));
    if (!ok)
    {
        if (error)
        {
            *error = "pipeline error: " + err;
        }
        return false;
    }
    pipes_ = std::move(p);
    shader_files_.clear();
    for (const char* name : kEngineShaders)
    {
        shader_files_.push_back({name, mtime_of((std::filesystem::path(shader_dir_) / name).string())});
    }
    return true;
}

bool Renderer::build_material(GpuMaterial& m, std::string* error)
{
    const MaterialDesc& d = m.desc;
    m.mtime = mtime_of(d.shader_path);
    std::string err;
    const std::string prelude = load_shader_source(d.post ? "post_material.wgsl" : "material.wgsl", &err);
    const std::string body = read_file(d.shader_path);
    if (prelude.empty() || body.empty())
    {
        if (error)
        {
            *error = body.empty() ? "material " + d.name + ": cannot read shader " + d.shader_path : err;
        }
        return false;
    }
    std::string src = prelude + body;
    if (d.post)
    {
        src += R"(
struct GamicPostVSOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f };
@vertex fn gamic_post_vs(@builtin(vertex_index) i: u32) -> GamicPostVSOut {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return GamicPostVSOut(vec4f(p * 2.0 - 1.0, 0.0, 1.0), vec2f(p.x, 1.0 - p.y));
}
@fragment fn gamic_post_fs(i: GamicPostVSOut) -> @location(0) vec4f { return post(i.uv); }
)";
    }
    const wgpu::ShaderModule mod = compile(src, d.shader_path, count_lines(prelude), &err);
    if (!mod)
    {
        if (error)
        {
            *error = err;
        }
        return false;
    }
    auto pipeline_layout = [&](std::initializer_list<wgpu::BindGroupLayout> groups)
    {
        std::vector<wgpu::BindGroupLayout> v(groups);
        wgpu::PipelineLayoutDescriptor pd;
        pd.bindGroupLayoutCount = v.size();
        pd.bindGroupLayouts = v.data();
        return device_.CreatePipelineLayout(&pd);
    };
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);
    wgpu::RenderPipeline pipe;
    if (d.post)
    {
        const wgpu::PipelineLayout pl = pipeline_layout({bgl_post_mat_, bgl_globals_});
        pipe = make_pipeline(device_, {d.name.c_str(), &mod, "gamic_post_vs", "gamic_post_fs", nullptr, &pl,
                                       wgpu::PrimitiveTopology::TriangleList, BlendMode::Opaque, false,
                                       wgpu::CompareFunction::Always, false, kOutputFormat});
    }
    else
    {
        const wgpu::PipelineLayout pl = pipeline_layout({bgl_frame_, bgl_object_, bgl_material_});
        const wgpu::VertexBufferLayout vb = vbl(kMeshAttrs, 4, sizeof(MeshVertex));
        pipe = make_pipeline(
            device_, {d.name.c_str(), &mod, "vs_main", "fs_main", &vb, &pl,
                      wgpu::PrimitiveTopology::TriangleList, d.blend, true,
                      d.depth_test ? wgpu::CompareFunction::GreaterEqual : wgpu::CompareFunction::Always,
                      d.depth_write, kSceneFormat, d.cull, static_cast<uint32_t>(msaa_)});
        build_material_skinned(m, body, pl);
    }
    bool ok = true;
    wait(device_.PopErrorScope(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView msg)
    {
        if (status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError)
        {
            ok = false;
            err = to_string(msg);
        }
    }));
    if (!ok)
    {
        if (error)
        {
            *error =
                "material " + d.name + " (" + d.shader_path + "): " + err +
                (d.post ? " (post materials define fn post(uv: vec2f) -> vec4f)"
                        : " (mesh materials define vs_main(v: VertexIn) and fs_main; see docs/MATERIALS.md)");
        }
        return false;
    }
    m.pipeline = std::move(pipe);
    m.ok = true;
    return true;
}

// The skinned variant of a mesh material: the same body over material_skinned.wgsl. A failure only
// costs that variant (skinned draws fall back to the built-in look) and is logged.
void Renderer::build_material_skinned(GpuMaterial& m, const std::string& body, const wgpu::PipelineLayout& pl)
{
    const MaterialDesc& d = m.desc;
    m.skinned_ok = false;
    std::string err;
    const std::string prelude = load_shader_source("material_skinned.wgsl", &err);
    if (prelude.empty())
    {
        return;
    }
    const wgpu::ShaderModule mod =
        compile(prelude + body, d.shader_path + " (skinned)", count_lines(prelude), &err);
    if (!mod)
    {
        GAMIC_WARN("render", "material %s on skinned meshes: %s", d.name.c_str(), err.c_str());
        return;
    }
    const wgpu::VertexAttribute attrs[] = {
        attr(wgpu::VertexFormat::Float32x3, offsetof(SkinnedVertex, px), 0),
        attr(wgpu::VertexFormat::Float32x3, offsetof(SkinnedVertex, nx), 1),
        attr(wgpu::VertexFormat::Float32x2, offsetof(SkinnedVertex, u), 2),
        attr(wgpu::VertexFormat::Uint8x4, offsetof(SkinnedVertex, joints), 3),
        attr(wgpu::VertexFormat::Float32x4, offsetof(SkinnedVertex, weights), 4),
        attr(wgpu::VertexFormat::Unorm8x4, offsetof(SkinnedVertex, color), 5)};
    const wgpu::VertexBufferLayout vb = vbl(attrs, 6, sizeof(SkinnedVertex));
    device_.PushErrorScope(wgpu::ErrorFilter::Validation);
    wgpu::RenderPipeline pipe = make_pipeline(
        device_,
        {d.name.c_str(), &mod, "vs_main", "fs_main", &vb, &pl, wgpu::PrimitiveTopology::TriangleList, d.blend,
         true, d.depth_test ? wgpu::CompareFunction::GreaterEqual : wgpu::CompareFunction::Always,
         d.depth_write, kSceneFormat, d.cull, static_cast<uint32_t>(msaa_)});
    bool ok = true;
    wait(device_.PopErrorScope(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView msg)
    {
        if (status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError)
        {
            ok = false;
            err = to_string(msg);
        }
    }));
    if (!ok)
    {
        GAMIC_WARN("render", "material %s on skinned meshes: %s", d.name.c_str(), err.c_str());
        return;
    }
    m.pipeline_skinned = std::move(pipe);
    m.skinned_ok = true;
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
    GpuMaterial& m = materials_[id];
    m.desc = desc;
    m.ok = false;
    std::string err;
    if (build_material(m, &err))
    {
        return true;
    }
    GAMIC_ERROR("render", "%s", err.c_str());
    if (error)
    {
        *error = err;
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
    for (const auto& f : shader_files_)
    {
        if (mtime_of((std::filesystem::path(shader_dir_) / f.name).string()) != f.mtime)
        {
            engine_changed = true;
        }
    }
    if (engine_changed)
    {
        std::string err;
        if (build_pipelines(&err))
        {
            GAMIC_INFO("render", "engine shaders reloaded");
        }
        else
        {
            GAMIC_ERROR("render", "shader reload failed (keeping previous shaders): %s", err.c_str());
            for (auto& f : shader_files_)
            {
                f.mtime = mtime_of((std::filesystem::path(shader_dir_) / f.name).string());
            }
        }
    }
    for (size_t id = 1; id < materials_.size(); ++id)
    {
        GpuMaterial& m = materials_[id];
        if (m.desc.shader_path.empty() || (!engine_changed && mtime_of(m.desc.shader_path) == m.mtime))
        {
            continue;
        }
        GpuMaterial next = m;
        std::string err;
        if (build_material(next, &err))
        {
            m = std::move(next);
            GAMIC_INFO("render", "material %s reloaded", m.desc.name.c_str());
        }
        else
        {
            m.mtime = mtime_of(m.desc.shader_path); // don't retry until it changes again
            GAMIC_ERROR("render", "material reload failed (keeping the previous version): %s", err.c_str());
        }
    }
}

} // namespace gamic
