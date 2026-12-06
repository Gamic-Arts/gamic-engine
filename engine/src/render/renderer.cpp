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

uint32_t pack_color(GamicColor color)
{
    auto to8 = [](float v)
    {
        return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return to8(color.r) | (to8(color.g) << 8) | (to8(color.b) << 16) | (to8(color.a) << 24);
}

// Inverse-transpose of the upper 3x3 (up to scale; the shader renormalizes).
Mat4 normal_matrix(const Mat4& model)
{
    const float m00 = model.at(0, 0);
    const float m01 = model.at(0, 1);
    const float m02 = model.at(0, 2);
    const float m10 = model.at(1, 0);
    const float m11 = model.at(1, 1);
    const float m12 = model.at(1, 2);
    const float m20 = model.at(2, 0);
    const float m21 = model.at(2, 1);
    const float m22 = model.at(2, 2);
    Mat4 result;
    result.at(0, 0) = m11 * m22 - m12 * m21;
    result.at(0, 1) = -(m10 * m22 - m12 * m20);
    result.at(0, 2) = m10 * m21 - m11 * m20;
    result.at(1, 0) = -(m01 * m22 - m02 * m21);
    result.at(1, 1) = m00 * m22 - m02 * m20;
    result.at(1, 2) = -(m00 * m21 - m01 * m20);
    result.at(2, 0) = m01 * m12 - m02 * m11;
    result.at(2, 1) = -(m00 * m12 - m02 * m10);
    result.at(2, 2) = m00 * m11 - m01 * m10;
    return result;
}

} // namespace

// ---- Resources by asset id --------------------------------------------------------------------
void Renderer::set_texture(uint32_t id, const uint8_t* rgba, int width, int height)
{
    if (!device_ || id == 0)
    {
        return;
    }
    create_texture(id, rgba, width, height);
}

void Renderer::update_texture(uint32_t id, int x, int y, int width, int height, const uint8_t* rgba,
                              uint32_t row_bytes)
{
    if (!device_ || id >= textures_.size() || !textures_[id].texture || width <= 0 || height <= 0)
    {
        return;
    }
    wgpu::TexelCopyTextureInfo dst;
    dst.texture = textures_[id].texture;
    dst.origin = {static_cast<uint32_t>(x), static_cast<uint32_t>(y), 0};
    wgpu::TexelCopyBufferLayout src;
    src.bytesPerRow = row_bytes;
    src.rowsPerImage = static_cast<uint32_t>(height);
    wgpu::Extent3D size{static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
    queue_.WriteTexture(&dst, rgba, size_t(row_bytes) * size_t(height - 1) + size_t(width) * 4, &src, &size);
}

void Renderer::release_texture(uint32_t id)
{
    if (id > 0 && id < textures_.size())
    {
        textures_[id] = GpuTexture{};
    }
}

uint32_t Renderer::ui_create_geometry(const UiVertex* vertices, uint32_t vertex_count, const int* indices,
                                      uint32_t index_count)
{
    static_assert(sizeof(UiVertex) == 20, "UiVertex must match Rml::Vertex");
    if (!device_ || !vertices || !indices || vertex_count == 0 || index_count == 0)
    {
        return 0;
    }
    uint32_t handle;
    if (!ui_free_.empty())
    {
        handle = ui_free_.back();
        ui_free_.pop_back();
    }
    else
    {
        handle = static_cast<uint32_t>(ui_geometry_.size());
        ui_geometry_.emplace_back();
    }
    UiGeometry& geometry = ui_geometry_[handle];
    geometry.vb = create_buffer(wgpu::BufferUsage::Vertex, vertices,
                                uint64_t(vertex_count) * sizeof(UiVertex), "ui vb");
    geometry.ib =
        create_buffer(wgpu::BufferUsage::Index, indices, uint64_t(index_count) * sizeof(int), "ui ib");
    geometry.index_count = index_count;
    return handle;
}

void Renderer::ui_release_geometry(uint32_t geometry)
{
    if (geometry == 0 || geometry >= ui_geometry_.size() || !ui_geometry_[geometry].vb)
    {
        return;
    }
    ui_geometry_[geometry] = UiGeometry{};
    ui_free_.push_back(geometry);
}

void Renderer::ui_draw(uint32_t geometry, Vec2 translation, uint32_t texture, const Mat4* transform,
                       const int* scissor)
{
    if (!device_ || geometry == 0 || geometry >= ui_geometry_.size() || !ui_geometry_[geometry].vb)
    {
        return;
    }
    UiDraw draw{geometry, translation, texture, transform ? *transform : Mat4{}, scissor != nullptr, 0,
                0,        0,           0};
    if (scissor)
    {
        draw.scissor_x = scissor[0];
        draw.scissor_y = scissor[1];
        draw.scissor_width = scissor[2];
        draw.scissor_height = scissor[3];
    }
    ui_draws_.push_back(draw);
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
    GpuMesh& gpu_mesh = meshes_[id];
    gpu_mesh.vb = create_buffer(wgpu::BufferUsage::Vertex, mesh.vertices.data(),
                                mesh.vertices.size() * sizeof(MeshVertex), "mesh vb");
    gpu_mesh.ib = create_buffer(wgpu::BufferUsage::Index, mesh.indices.data(),
                                mesh.indices.size() * sizeof(uint32_t), "mesh ib");
    gpu_mesh.index_count = static_cast<uint32_t>(mesh.indices.size());
    gpu_mesh.skinned = false;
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
    GpuMesh& gpu_mesh = meshes_[id];
    gpu_mesh.vb = create_buffer(wgpu::BufferUsage::Vertex, mesh.vertices.data(),
                                mesh.vertices.size() * sizeof(SkinnedVertex), "skinned vb");
    gpu_mesh.ib = create_buffer(wgpu::BufferUsage::Index, mesh.indices.data(),
                                mesh.indices.size() * sizeof(uint32_t), "skinned ib");
    gpu_mesh.index_count = static_cast<uint32_t>(mesh.indices.size());
    gpu_mesh.skinned = true;
    gpu_mesh.morph_targets = 0;
    if (mesh.morph_targets > 0)
    {
        // appended (a reloaded mesh leaves its old block unused)
        gpu_mesh.morph_base = static_cast<uint32_t>(morph_data_.size() / 4);
        gpu_mesh.morph_vertices = static_cast<uint32_t>(mesh.vertices.size());
        gpu_mesh.morph_targets = mesh.morph_targets;
        for (const Vec3& delta : mesh.morphs)
        {
            morph_data_.insert(morph_data_.end(), {delta.x, delta.y, delta.z, 0});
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
    lit_vertices_.clear();
    lit_batches_.clear();
    lit_open_ = false;
    lit_frame_ = false;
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
    cmd.draw.joints = nullptr;
    mesh_cmds_.push_back(cmd);
}

void Renderer::draw_sprite(const Mat4& model, Vec2 size, GamicColor color, uint32_t texture, Vec2 uv0,
                           Vec2 uv1, int order)
{
    if (uv0.x == uv1.x && uv0.y == uv1.y)
    {
        uv0 = {0, 0};
        uv1 = {1, 1};
    }
    const float half_width = size.x * 0.5f;
    const float half_height = size.y * 0.5f;
    const Vec3 local[4] = {{-half_width, half_height, 0},
                           {half_width, half_height, 0},
                           {half_width, -half_height, 0},
                           {-half_width, -half_height, 0}};
    const float u_values[4] = {uv0.x, uv1.x, uv1.x, uv0.x};
    const float v_values[4] = {uv0.y, uv0.y, uv1.y, uv1.y};
    SpriteCmd cmd{order, sprite_seq_++, texture, {}};
    uint32_t rgba = pack_color(color);
    for (int i = 0; i < 4; ++i)
    {
        Vec3 corner = transform_point(model, local[i]);
        cmd.vertices[i] = {corner.x, corner.y, corner.z, u_values[i], v_values[i], rgba};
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

void Renderer::push_screen_quad(uint32_t texture, BlendMode blend, bool linear, const SpriteVertex corners[4])
{
    if (lit_open_)
    {
        push_lit_quad(texture, blend, corners); // lit 2D: into the G-buffer (always nearest)
        return;
    }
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
    screen_vertices_.insert(screen_vertices_.end(), corners, corners + 4);
}

void Renderer::draw_rect(Vec2 pos, Vec2 size, GamicColor color, uint32_t texture)
{
    uint32_t rgba = pack_color(color);
    SpriteVertex corners[4] = {{pos.x, pos.y, 0, 0, 0, rgba},
                               {pos.x + size.x, pos.y, 0, 1, 0, rgba},
                               {pos.x + size.x, pos.y + size.y, 0, 1, 1, rgba},
                               {pos.x, pos.y + size.y, 0, 0, 1, rgba}};
    push_screen_quad(texture, BlendMode::Alpha, false, corners);
}

void Renderer::draw_screen_quad(const Vec2 corners[4], const Vec2 uvs[4], GamicColor color, uint32_t texture,
                                BlendMode blend, bool linear)
{
    uint32_t rgba = pack_color(color);
    SpriteVertex vertices[4];
    for (int i = 0; i < 4; ++i)
    {
        vertices[i] = {corners[i].x, corners[i].y, 0, uvs[i].x, uvs[i].y, rgba};
    }
    push_screen_quad(texture, blend == BlendMode::Opaque ? BlendMode::Alpha : blend, linear, vertices);
}

void Renderer::draw_text(Vec2 pos, float scale, GamicColor color, const char* text)
{
    if (!text || !*text)
    {
        return;
    }
    static char buffer[64 * 1024]; // stb_easy_font: 4 verts/quad of {float x,y,z; uint8 rgba[4]}
    unsigned char white[4] = {255, 255, 255, 255};
    int quads = stb_easy_font_print(0, 0, const_cast<char*>(text), white, buffer, sizeof(buffer));
    uint32_t rgba = pack_color(color);
    for (int quad = 0; quad < quads; ++quad)
    {
        SpriteVertex corners[4];
        for (int corner = 0; corner < 4; ++corner)
        {
            float position[2];
            std::memcpy(position, buffer + (quad * 4 + corner) * 16, sizeof(position));
            corners[corner] = {pos.x + position[0] * scale, pos.y + position[1] * scale, 0, 0.5f, 0.5f, rgba};
        }
        push_screen_quad(0, BlendMode::Alpha, false, corners);
    }
}

Vec2 Renderer::measure_text(const char* text, float scale) const
{
    if (!text || !*text)
    {
        return {0, 0};
    }
    char* chars = const_cast<char*>(text);
    return {static_cast<float>(stb_easy_font_width(chars)) * scale,
            static_cast<float>(stb_easy_font_height(chars)) * scale};
}

// Sorts mesh draws by (order, material, mesh, texture, shadows) and groups identical neighbours into
// instanced batches; fills the per-instance storage data in batch order.
void Renderer::build_mesh_batches(std::vector<uint8_t>& instances)
{
    mesh_batches_.clear();
    std::vector<const MeshCmd*> sorted;
    sorted.reserve(mesh_cmds_.size());
    for (const MeshCmd& cmd : mesh_cmds_)
    {
        if (cmd.draw.mesh < meshes_.size() && meshes_[cmd.draw.mesh].vb)
        {
            sorted.push_back(&cmd);
        }
    }
    auto key = [](const MeshCmd* cmd)
    {
        return std::make_tuple(cmd->draw.order, cmd->draw.material, cmd->draw.mesh, cmd->draw.texture,
                               cmd->draw.cast_shadows, cmd->sequence);
    };
    std::sort(sorted.begin(), sorted.end(),
              [&](const MeshCmd* a, const MeshCmd* b) { return key(a) < key(b); });
    instances.resize(sorted.size() * sizeof(InstanceData));
    for (size_t i = 0; i < sorted.size(); ++i)
    {
        const MeshDraw& draw = sorted[i]->draw;
        InstanceData instance{draw.model,
                              normal_matrix(draw.model),
                              {draw.color.r, draw.color.g, draw.color.b, draw.color.a},
                              {draw.emissive, 0, 0, 0},
                              {},
                              {},
                              {}};
        std::copy(std::begin(draw.params), std::end(draw.params), instance.params);
        if (const GpuMesh& gpu_mesh = meshes_[draw.mesh]; gpu_mesh.morph_targets > 0)
        {
            instance.morph[0] = gpu_mesh.morph_base;
            instance.morph[1] = gpu_mesh.morph_vertices;
            instance.morph[2] = gpu_mesh.morph_targets;
            std::copy(std::begin(draw.morph), std::end(draw.morph), instance.weights);
        }
        std::memcpy(instances.data() + i * sizeof(InstanceData), &instance, sizeof(instance));
        const bool skinned = meshes_[draw.mesh].skinned;
        MeshBatch* last = mesh_batches_.empty() ? nullptr : &mesh_batches_.back();
        if (last && !skinned && !last->skinned && last->mesh == draw.mesh &&
            last->material == draw.material && last->texture == draw.texture &&
            last->cast_shadows == draw.cast_shadows && sorted[i - 1]->draw.order == draw.order)
        {
            last->instance_count++;
        }
        else
        {
            mesh_batches_.push_back({draw.mesh, draw.material, draw.texture, skinned, draw.cast_shadows,
                                     sorted[i]->joint_slot, static_cast<uint32_t>(i), 1});
        }
    }
}

void Renderer::draw_mesh_batches(const wgpu::RenderPassEncoder& pass, bool shadow_pass)
{
    const wgpu::RenderPipeline* bound = nullptr;
    for (const MeshBatch& batch : mesh_batches_)
    {
        if (shadow_pass && !batch.cast_shadows)
        {
            continue;
        }
        const wgpu::RenderPipeline* pipe;
        if (shadow_pass)
        {
            pipe = batch.skinned ? &pipes_.shadow_skinned : &pipes_.shadow;
        }
        else if (batch.material)
        {
            const bool ok = batch.material < materials_.size() && materials_[batch.material].ok &&
                            !materials_[batch.material].desc.post &&
                            (!batch.skinned || materials_[batch.material].skinned_ok);
            // broken material: the built-in look (the error is logged)
            if (!ok)
            {
                pipe = batch.skinned ? &pipes_.mesh_skinned : &pipes_.mesh;
            }
            else
            {
                const GpuMaterial& material = materials_[batch.material];
                pipe = batch.skinned ? &material.pipeline_skinned : &material.pipeline;
            }
        }
        else
        {
            pipe = batch.skinned ? &pipes_.mesh_skinned : &pipes_.mesh;
        }
        if (pipe != bound)
        {
            pass.SetPipeline(*pipe);
            pass.SetBindGroup(0, frame_group_);
            bound = pipe;
        }
        const uint32_t joint_offset =
            static_cast<uint32_t>(batch.joint_slot >= 0 ? batch.joint_slot * kJointBlock : 0);
        pass.SetBindGroup(1, object_group_, 1, &joint_offset);
        if (!shadow_pass)
        {
            pass.SetBindGroup(2, texture_or_white(batch.texture).material_group);
        }
        const GpuMesh& gpu_mesh = meshes_[batch.mesh];
        pass.SetVertexBuffer(0, gpu_mesh.vb);
        pass.SetIndexBuffer(gpu_mesh.ib, wgpu::IndexFormat::Uint32);
        pass.DrawIndexed(gpu_mesh.index_count, batch.instance_count, 0, 0, batch.first_instance);
        stats_.draw_calls++;
    }
}

} // namespace gamic
