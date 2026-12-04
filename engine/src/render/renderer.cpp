// Renderer: frame building (draw lists). Submission: renderer_submit.cpp. Device: renderer_device.cpp.
#include "render/renderer.h"
#include "render/renderer_internal.h"

#include "core/log.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wold-style-cast"
#pragma clang diagnostic ignored "-Wconversion"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#pragma clang diagnostic ignored "-Wshadow"
#include <stb_easy_font.h>
#pragma clang diagnostic pop

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <tuple>

namespace gamic {
namespace {

uint32_t pack_color(GamicColor c)
{
    auto to8 = [](float v)
    {
        return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return to8(c.r) | (to8(c.g) << 8) | (to8(c.b) << 16) | (to8(c.a) << 24);
}

// Inverse-transpose of the upper 3x3 (up to scale; the shader renormalizes).
Mat4 normal_matrix(const Mat4& m)
{
    float a = m.at(0, 0), b = m.at(0, 1), c = m.at(0, 2);
    float d = m.at(1, 0), e = m.at(1, 1), f = m.at(1, 2);
    float g = m.at(2, 0), h = m.at(2, 1), i = m.at(2, 2);
    Mat4 r;
    r.at(0, 0) = e * i - f * h;
    r.at(0, 1) = -(d * i - f * g);
    r.at(0, 2) = d * h - e * g;
    r.at(1, 0) = -(b * i - c * h);
    r.at(1, 1) = a * i - c * g;
    r.at(1, 2) = -(a * h - b * g);
    r.at(2, 0) = b * f - c * e;
    r.at(2, 1) = -(a * f - c * d);
    r.at(2, 2) = a * e - b * d;
    return r;
}

} // namespace

// ---- Resources by asset id --------------------------------------------------------------------
void Renderer::set_texture(uint32_t id, const uint8_t* rgba, int w, int h)
{
    if (!device_ || id == 0)
    {
        return;
    }
    create_texture(id, rgba, w, h);
}

void Renderer::update_texture(uint32_t id, int x, int y, int w, int h, const uint8_t* rgba,
                              uint32_t row_bytes)
{
    if (!device_ || id >= textures_.size() || !textures_[id].texture || w <= 0 || h <= 0)
    {
        return;
    }
    wgpu::TexelCopyTextureInfo dst;
    dst.texture = textures_[id].texture;
    dst.origin = {static_cast<uint32_t>(x), static_cast<uint32_t>(y), 0};
    wgpu::TexelCopyBufferLayout src;
    src.bytesPerRow = row_bytes;
    src.rowsPerImage = static_cast<uint32_t>(h);
    wgpu::Extent3D size{static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
    queue_.WriteTexture(&dst, rgba, size_t(row_bytes) * size_t(h - 1) + size_t(w) * 4, &src, &size);
}

void Renderer::release_texture(uint32_t id)
{
    if (id > 0 && id < textures_.size())
    {
        textures_[id] = GpuTexture{};
    }
}

uint32_t Renderer::ui_create_geometry(const UiVertex* v, uint32_t nv, const int* idx, uint32_t ni)
{
    static_assert(sizeof(UiVertex) == 20, "UiVertex must match Rml::Vertex");
    if (!device_ || !v || !idx || nv == 0 || ni == 0)
    {
        return 0;
    }
    uint32_t h;
    if (!ui_free_.empty())
    {
        h = ui_free_.back(), ui_free_.pop_back();
    }
    else
    {
        h = static_cast<uint32_t>(ui_geometry_.size()), ui_geometry_.emplace_back();
    }
    UiGeometry& g = ui_geometry_[h];
    g.vb = create_buffer(wgpu::BufferUsage::Vertex, v, uint64_t(nv) * sizeof(UiVertex), "ui vb");
    g.ib = create_buffer(wgpu::BufferUsage::Index, idx, uint64_t(ni) * sizeof(int), "ui ib");
    g.index_count = ni;
    return h;
}

void Renderer::ui_release_geometry(uint32_t h)
{
    if (h == 0 || h >= ui_geometry_.size() || !ui_geometry_[h].vb)
    {
        return;
    }
    ui_geometry_[h] = UiGeometry{};
    ui_free_.push_back(h);
}

void Renderer::ui_draw(uint32_t geometry, Vec2 translation, uint32_t texture, const Mat4* transform,
                       const int* sc)
{
    if (!device_ || geometry == 0 || geometry >= ui_geometry_.size() || !ui_geometry_[geometry].vb)
    {
        return;
    }
    UiDraw d{geometry, translation, texture, transform ? *transform : Mat4{}, sc != nullptr, 0, 0, 0, 0};
    if (sc)
    {
        d.sx = sc[0], d.sy = sc[1], d.sw = sc[2], d.sh = sc[3];
    }
    ui_draws_.push_back(d);
}

void Renderer::set_mesh(uint32_t id, const MeshData& mesh)
{
    if (!device_ || id == 0 || mesh.vertices.empty() || mesh.indices.empty())
    {
        return;
    }
    if (meshes_.size() <= id)
    {
        meshes_.resize(id + 1);
    }
    GpuMesh& g = meshes_[id];
    g.vb = create_buffer(wgpu::BufferUsage::Vertex, mesh.vertices.data(),
                         mesh.vertices.size() * sizeof(MeshVertex), "mesh vb");
    g.ib = create_buffer(wgpu::BufferUsage::Index, mesh.indices.data(),
                         mesh.indices.size() * sizeof(uint32_t), "mesh ib");
    g.index_count = static_cast<uint32_t>(mesh.indices.size());
    g.skinned = false;
}

void Renderer::set_skinned_mesh(uint32_t id, const SkinnedMeshData& mesh)
{
    if (!device_ || id == 0 || mesh.vertices.empty() || mesh.indices.empty())
    {
        return;
    }
    if (meshes_.size() <= id)
    {
        meshes_.resize(id + 1);
    }
    GpuMesh& g = meshes_[id];
    g.vb = create_buffer(wgpu::BufferUsage::Vertex, mesh.vertices.data(),
                         mesh.vertices.size() * sizeof(SkinnedVertex), "skinned vb");
    g.ib = create_buffer(wgpu::BufferUsage::Index, mesh.indices.data(),
                         mesh.indices.size() * sizeof(uint32_t), "skinned ib");
    g.index_count = static_cast<uint32_t>(mesh.indices.size());
    g.skinned = true;
    g.morph_targets = 0;
    if (mesh.morph_targets > 0)
    {
        // appended (a reloaded mesh leaves its old block unused)
        g.morph_base = static_cast<uint32_t>(morph_data_.size() / 4);
        g.morph_vertices = static_cast<uint32_t>(mesh.vertices.size());
        g.morph_targets = mesh.morph_targets;
        for (const Vec3& d : mesh.morphs)
        {
            morph_data_.insert(morph_data_.end(), {d.x, d.y, d.z, 0});
        }
        morphs_dirty_ = true;
    }
}

const Renderer::GpuTexture& Renderer::texture_or_white(uint32_t id) const
{
    return id < textures_.size() && textures_[id].texture ? textures_[id] : textures_[0];
}

// ---- Frame building ---------------------------------------------------------------------------
void Renderer::begin_frame(const FrameParams& params)
{
    frame_ = params;
    post_ = {};
    mesh_cmds_.clear();
    joint_data_.clear();
    sprite_cmds_.clear();
    lines_.clear();
    fx_vertices_.clear();
    fx_batches_.clear();
    screen_vertices_.clear();
    screen_batches_.clear();
    ui_draws_.clear();
    sprite_seq_ = mesh_seq_ = 0;
}

void Renderer::set_globals(const float* values, uint32_t count)
{
    std::fill(std::begin(globals_), std::end(globals_), 0.0f);
    if (values)
    {
        std::copy_n(values, std::min<uint32_t>(count, 64), globals_);
    }
}

void Renderer::draw_mesh(const MeshDraw& draw)
{
    if (draw.mesh == 0)
    {
        return;
    }
    int32_t slot = -1;
    if (draw.mesh < meshes_.size() && meshes_[draw.mesh].skinned)
    {
        slot = static_cast<int32_t>(joint_data_.size() / kMaxJoints);
        joint_data_.resize(joint_data_.size() + kMaxJoints, Mat4{});
        if (draw.joints)
        {
            std::copy_n(draw.joints->begin(), std::min<size_t>(draw.joints->size(), kMaxJoints),
                        joint_data_.begin() + slot * kMaxJoints);
        }
    }
    MeshCmd cmd{draw, slot, mesh_seq_++};
    cmd.d.joints = nullptr;
    mesh_cmds_.push_back(cmd);
}

void Renderer::draw_sprite(const Mat4& model, Vec2 size, GamicColor color, uint32_t texture, Vec2 uv0,
                           Vec2 uv1, int order)
{
    if (uv0.x == uv1.x && uv0.y == uv1.y)
    {
        uv0 = {0, 0}, uv1 = {1, 1};
    }
    const float hw = size.x * 0.5f;
    const float hh = size.y * 0.5f;
    const Vec3 local[4] = {{-hw, hh, 0}, {hw, hh, 0}, {hw, -hh, 0}, {-hw, -hh, 0}};
    const float us[4] = {uv0.x, uv1.x, uv1.x, uv0.x};
    const float vs[4] = {uv0.y, uv0.y, uv1.y, uv1.y};
    SpriteCmd cmd{order, sprite_seq_++, texture, {}};
    uint32_t rgba = pack_color(color);
    for (int i = 0; i < 4; ++i)
    {
        Vec3 p = transform_point(model, local[i]);
        cmd.v[i] = {p.x, p.y, p.z, us[i], vs[i], rgba};
    }
    sprite_cmds_.push_back(cmd);
}

void Renderer::debug_line(Vec3 a, Vec3 b, GamicColor color)
{
    uint32_t rgba = pack_color(color);
    lines_.push_back({a.x, a.y, a.z, rgba});
    lines_.push_back({b.x, b.y, b.z, rgba});
}

void Renderer::draw_fx_quads(const FxVertex* vertices, uint32_t quads, uint32_t texture, BlendMode blend)
{
    if (!vertices || quads == 0)
    {
        return;
    }
    if (fx_vertices_.size() / 4 + quads > kMaxQuads)
    {
        if (!warned_limit_)
        {
            GAMIC_WARN("render", "effect quad limit (%u) reached; extra quads dropped", kMaxQuads);
        }
        warned_limit_ = true;
        return;
    }
    const auto first = static_cast<uint32_t>(fx_vertices_.size() / 4);
    if (fx_batches_.empty() || fx_batches_.back().texture != texture || fx_batches_.back().blend != blend)
    {
        fx_batches_.push_back({texture, blend, true, first, 0});
    }
    fx_batches_.back().quad_count += quads;
    fx_vertices_.insert(fx_vertices_.end(), vertices, vertices + size_t(quads) * 4);
}

void Renderer::push_screen_quad(uint32_t texture, BlendMode blend, bool linear, const SpriteVertex q[4])
{
    if (screen_vertices_.size() / 4 >= kMaxQuads)
    {
        if (!warned_limit_)
        {
            GAMIC_WARN("render", "screen quad limit (%u) reached; extra quads dropped", kMaxQuads);
        }
        warned_limit_ = true;
        return;
    }
    auto quad = static_cast<uint32_t>(screen_vertices_.size() / 4);
    const QuadBatch* last = screen_batches_.empty() ? nullptr : &screen_batches_.back();
    if (!last || last->texture != texture || last->blend != blend || last->linear != linear)
    {
        screen_batches_.push_back({texture, blend, linear, quad, 0});
    }
    screen_batches_.back().quad_count++;
    screen_vertices_.insert(screen_vertices_.end(), q, q + 4);
}

void Renderer::draw_rect(Vec2 pos, Vec2 size, GamicColor color, uint32_t texture)
{
    uint32_t c = pack_color(color);
    SpriteVertex q[4] = {{pos.x, pos.y, 0, 0, 0, c},
                         {pos.x + size.x, pos.y, 0, 1, 0, c},
                         {pos.x + size.x, pos.y + size.y, 0, 1, 1, c},
                         {pos.x, pos.y + size.y, 0, 0, 1, c}};
    push_screen_quad(texture, BlendMode::Alpha, false, q);
}

void Renderer::draw_screen_quad(const Vec2 p[4], const Vec2 uv[4], GamicColor color, uint32_t texture,
                                BlendMode blend, bool linear)
{
    uint32_t c = pack_color(color);
    SpriteVertex q[4];
    for (int i = 0; i < 4; ++i)
    {
        q[i] = {p[i].x, p[i].y, 0, uv[i].x, uv[i].y, c};
    }
    push_screen_quad(texture, blend == BlendMode::Opaque ? BlendMode::Alpha : blend, linear, q);
}

void Renderer::draw_text(Vec2 pos, float scale, GamicColor color, const char* text)
{
    if (!text || !*text)
    {
        return;
    }
    static char buffer[64 * 1024]; // stb_easy_font: 4 verts/quad of {float x,y,z; uint8 rgba[4]}
    unsigned char col[4] = {255, 255, 255, 255};
    int quads = stb_easy_font_print(0, 0, const_cast<char*>(text), col, buffer, sizeof(buffer));
    uint32_t rgba = pack_color(color);
    for (int qi = 0; qi < quads; ++qi)
    {
        SpriteVertex q[4];
        for (int v = 0; v < 4; ++v)
        {
            float f[2];
            std::memcpy(f, buffer + (qi * 4 + v) * 16, sizeof(f));
            q[v] = {pos.x + f[0] * scale, pos.y + f[1] * scale, 0, 0.5f, 0.5f, rgba};
        }
        push_screen_quad(0, BlendMode::Alpha, false, q);
    }
}

Vec2 Renderer::measure_text(const char* text, float scale) const
{
    if (!text || !*text)
    {
        return {0, 0};
    }
    char* t = const_cast<char*>(text);
    return {static_cast<float>(stb_easy_font_width(t)) * scale,
            static_cast<float>(stb_easy_font_height(t)) * scale};
}

// Sorts mesh draws by (order, material, mesh, texture, shadows) and groups identical neighbours into
// instanced batches; fills the per-instance storage data in batch order.
void Renderer::build_mesh_batches(std::vector<uint8_t>& instances)
{
    mesh_batches_.clear();
    std::vector<const MeshCmd*> sorted;
    sorted.reserve(mesh_cmds_.size());
    for (const MeshCmd& c : mesh_cmds_)
    {
        if (c.d.mesh < meshes_.size() && meshes_[c.d.mesh].vb)
        {
            sorted.push_back(&c);
        }
    }
    auto key = [](const MeshCmd* c)
    {
        return std::make_tuple(c->d.order, c->d.material, c->d.mesh, c->d.texture, c->d.cast_shadows, c->seq);
    };
    std::sort(sorted.begin(), sorted.end(),
              [&](const MeshCmd* a, const MeshCmd* b) { return key(a) < key(b); });
    instances.resize(sorted.size() * sizeof(InstanceData));
    for (size_t i = 0; i < sorted.size(); ++i)
    {
        const MeshDraw& d = sorted[i]->d;
        InstanceData inst{d.model,
                          normal_matrix(d.model),
                          {d.color.r, d.color.g, d.color.b, d.color.a},
                          {d.emissive, 0, 0, 0},
                          {},
                          {},
                          {}};
        std::copy(std::begin(d.params), std::end(d.params), inst.params);
        if (const GpuMesh& gm = meshes_[d.mesh]; gm.morph_targets > 0)
        {
            inst.morph[0] = gm.morph_base, inst.morph[1] = gm.morph_vertices,
            inst.morph[2] = gm.morph_targets;
            std::copy(std::begin(d.morph), std::end(d.morph), inst.weights);
        }
        std::memcpy(instances.data() + i * sizeof(InstanceData), &inst, sizeof(inst));
        const bool skinned = meshes_[d.mesh].skinned;
        MeshBatch* last = mesh_batches_.empty() ? nullptr : &mesh_batches_.back();
        if (last && !skinned && !last->skinned && last->mesh == d.mesh && last->material == d.material &&
            last->texture == d.texture && last->cast_shadows == d.cast_shadows &&
            sorted[i - 1]->d.order == d.order)
        {
            last->instance_count++;
        }
        else
        {
            mesh_batches_.push_back({d.mesh, d.material, d.texture, skinned, d.cast_shadows,
                                     sorted[i]->joint_slot, static_cast<uint32_t>(i), 1});
        }
    }
}

void Renderer::draw_mesh_batches(const wgpu::RenderPassEncoder& pass, bool shadow_pass)
{
    const wgpu::RenderPipeline* bound = nullptr;
    for (const MeshBatch& b : mesh_batches_)
    {
        if (shadow_pass && !b.cast_shadows)
        {
            continue;
        }
        const wgpu::RenderPipeline* pipe;
        if (shadow_pass)
        {
            pipe = b.skinned ? &pipes_.shadow_skinned : &pipes_.shadow;
        }
        else if (b.material)
        {
            const bool ok = b.material < materials_.size() && materials_[b.material].ok &&
                            !materials_[b.material].desc.post &&
                            (!b.skinned || materials_[b.material].skinned_ok);
            // broken material: the built-in look (the error is logged)
            pipe =
                ok ? (b.skinned ? &materials_[b.material].pipeline_skinned : &materials_[b.material].pipeline)
                   : (b.skinned ? &pipes_.mesh_skinned : &pipes_.mesh);
        }
        else
        {
            pipe = b.skinned ? &pipes_.mesh_skinned : &pipes_.mesh;
        }
        if (pipe != bound)
        {
            pass.SetPipeline(*pipe);
            pass.SetBindGroup(0, frame_group_);
            bound = pipe;
        }
        const uint32_t joint_offset =
            static_cast<uint32_t>(b.joint_slot >= 0 ? b.joint_slot * kJointBlock : 0);
        pass.SetBindGroup(1, object_group_, 1, &joint_offset);
        if (!shadow_pass)
        {
            pass.SetBindGroup(2, texture_or_white(b.texture).material_group);
        }
        const GpuMesh& g = meshes_[b.mesh];
        pass.SetVertexBuffer(0, g.vb);
        pass.SetIndexBuffer(g.ib, wgpu::IndexFormat::Uint32);
        pass.DrawIndexed(g.index_count, b.instance_count, 0, 0, b.first_instance);
        stats_.draw_calls++;
    }
}

} // namespace gamic
