// Renderer: frame building (draw lists) and submission. Device/resources/pipelines: renderer_device.cpp.
#include "render/renderer.h"
#include "render/renderer_internal.h"

#include "core/log.h"

#include <stb_image_write.h>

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

namespace gamic {
namespace {

uint32_t pack_color(GamicColor c) {
    auto to8 = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return to8(c.r) | (to8(c.g) << 8) | (to8(c.b) << 16) | (to8(c.a) << 24);
}

// Inverse-transpose of the upper 3x3 (up to scale; the shader renormalizes).
Mat4 normal_matrix(const Mat4& m) {
    float a = m.at(0, 0), b = m.at(0, 1), c = m.at(0, 2);
    float d = m.at(1, 0), e = m.at(1, 1), f = m.at(1, 2);
    float g = m.at(2, 0), h = m.at(2, 1), i = m.at(2, 2);
    Mat4 r;
    r.at(0, 0) = e * i - f * h; r.at(0, 1) = -(d * i - f * g); r.at(0, 2) = d * h - e * g;
    r.at(1, 0) = -(b * i - c * h); r.at(1, 1) = a * i - c * g; r.at(1, 2) = -(a * h - b * g);
    r.at(2, 0) = b * f - c * e; r.at(2, 1) = -(a * f - c * d); r.at(2, 2) = a * e - b * d;
    return r;
}

bool write_png(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba) {
    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    return stbi_write_png(path.c_str(), w, h, 4, rgba.data(), w * 4) != 0;
}

} // namespace

// ---- Resources by asset id --------------------------------------------------------------------
void Renderer::set_texture(uint32_t id, const uint8_t* rgba, int w, int h) {
    if (!device_ || id == 0) return;
    create_texture(id, rgba, w, h);
}

void Renderer::set_mesh(uint32_t id, const MeshData& mesh) {
    if (!device_ || id == 0 || mesh.vertices.empty() || mesh.indices.empty()) return;
    if (meshes_.size() <= id) meshes_.resize(id + 1);
    GpuMesh& g = meshes_[id];
    g.vb = create_buffer(wgpu::BufferUsage::Vertex, mesh.vertices.data(), mesh.vertices.size() * sizeof(MeshVertex), "mesh vb");
    g.ib = create_buffer(wgpu::BufferUsage::Index, mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t), "mesh ib");
    g.index_count = static_cast<uint32_t>(mesh.indices.size());
    g.skinned = false;
}

void Renderer::set_skinned_mesh(uint32_t id, const SkinnedMeshData& mesh) {
    if (!device_ || id == 0 || mesh.vertices.empty() || mesh.indices.empty()) return;
    if (meshes_.size() <= id) meshes_.resize(id + 1);
    GpuMesh& g = meshes_[id];
    g.vb = create_buffer(wgpu::BufferUsage::Vertex, mesh.vertices.data(), mesh.vertices.size() * sizeof(SkinnedVertex),
                         "skinned vb");
    g.ib = create_buffer(wgpu::BufferUsage::Index, mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t), "skinned ib");
    g.index_count = static_cast<uint32_t>(mesh.indices.size());
    g.skinned = true;
}

const Renderer::GpuTexture& Renderer::texture_or_white(uint32_t id) const {
    return id < textures_.size() && textures_[id].texture ? textures_[id] : textures_[0];
}

// ---- Frame building ---------------------------------------------------------------------------
void Renderer::begin_frame(const FrameParams& params) {
    frame_ = params;
    mesh_cmds_.clear();
    joint_data_.clear();
    sprite_cmds_.clear();
    lines_.clear();
    screen_vertices_.clear();
    screen_batches_.clear();
    sprite_seq_ = 0;
}

void Renderer::draw_mesh(uint32_t mesh, const Mat4& model, GamicColor color, uint32_t texture, float emissive,
                         bool cast_shadows, const std::vector<Mat4>* joints) {
    if (mesh == 0) return;
    int32_t slot = -1;
    if (mesh < meshes_.size() && meshes_[mesh].skinned) {
        slot = static_cast<int32_t>(joint_data_.size() / kMaxJoints);
        joint_data_.resize(joint_data_.size() + kMaxJoints, Mat4{});
        if (joints)
            std::copy_n(joints->begin(), std::min<size_t>(joints->size(), kMaxJoints), joint_data_.begin() + slot * kMaxJoints);
    }
    mesh_cmds_.push_back({mesh, model, color, texture, emissive, cast_shadows, slot});
}

void Renderer::draw_mesh_list(const wgpu::RenderPassEncoder& pass, bool shadow_pass, bool skinned) {
    bool bound = false;
    for (size_t idx = 0; idx < mesh_cmds_.size(); ++idx) {
        const MeshCmd& m = mesh_cmds_[idx];
        if (m.mesh >= meshes_.size() || !meshes_[m.mesh].vb || meshes_[m.mesh].skinned != skinned) continue;
        if (shadow_pass && !m.cast_shadows) continue;
        if (!bound) {
            pass.SetPipeline(shadow_pass ? (skinned ? pipes_.shadow_skinned : pipes_.shadow)
                                         : (skinned ? pipes_.mesh_skinned : pipes_.mesh));
            pass.SetBindGroup(0, frame_group_);
            bound = true;
        }
        const uint32_t offsets[2] = {static_cast<uint32_t>(idx * kUniformStride),
                                     static_cast<uint32_t>(m.joint_slot >= 0 ? m.joint_slot * kJointBlock : 0)};
        pass.SetBindGroup(1, object_group_, 2, offsets);
        if (!shadow_pass) pass.SetBindGroup(2, texture_or_white(m.texture).material_group);
        const GpuMesh& g = meshes_[m.mesh];
        pass.SetVertexBuffer(0, g.vb);
        pass.SetIndexBuffer(g.ib, wgpu::IndexFormat::Uint32);
        pass.DrawIndexed(g.index_count);
        stats_.draw_calls++;
    }
}

void Renderer::draw_sprite(const Mat4& model, Vec2 size, GamicColor color, uint32_t texture, Vec2 uv0, Vec2 uv1,
                           int order) {
    if (uv0.x == uv1.x && uv0.y == uv1.y) uv0 = {0, 0}, uv1 = {1, 1};
    const float hw = size.x * 0.5f, hh = size.y * 0.5f;
    const Vec3 local[4] = {{-hw, hh, 0}, {hw, hh, 0}, {hw, -hh, 0}, {-hw, -hh, 0}};
    const float us[4] = {uv0.x, uv1.x, uv1.x, uv0.x};
    const float vs[4] = {uv0.y, uv0.y, uv1.y, uv1.y};
    SpriteCmd cmd{order, sprite_seq_++, texture, {}};
    uint32_t rgba = pack_color(color);
    for (int i = 0; i < 4; ++i) {
        Vec3 p = transform_point(model, local[i]);
        cmd.v[i] = {p.x, p.y, p.z, us[i], vs[i], rgba};
    }
    sprite_cmds_.push_back(cmd);
}

void Renderer::debug_line(Vec3 a, Vec3 b, GamicColor color) {
    uint32_t rgba = pack_color(color);
    lines_.push_back({a.x, a.y, a.z, rgba});
    lines_.push_back({b.x, b.y, b.z, rgba});
}

void Renderer::push_screen_quad(uint32_t texture, const SpriteVertex q[4]) {
    if (screen_vertices_.size() / 4 >= kMaxQuads) {
        if (!warned_limit_) GAMIC_WARN("render", "screen quad limit (%u) reached; extra quads dropped", kMaxQuads);
        warned_limit_ = true;
        return;
    }
    auto quad = static_cast<uint32_t>(screen_vertices_.size() / 4);
    if (screen_batches_.empty() || screen_batches_.back().texture != texture) screen_batches_.push_back({texture, quad, 0});
    screen_batches_.back().quad_count++;
    screen_vertices_.insert(screen_vertices_.end(), q, q + 4);
}

void Renderer::draw_rect(Vec2 pos, Vec2 size, GamicColor color, uint32_t texture) {
    uint32_t c = pack_color(color);
    SpriteVertex q[4] = {{pos.x, pos.y, 0, 0, 0, c},
                         {pos.x + size.x, pos.y, 0, 1, 0, c},
                         {pos.x + size.x, pos.y + size.y, 0, 1, 1, c},
                         {pos.x, pos.y + size.y, 0, 0, 1, c}};
    push_screen_quad(texture, q);
}

void Renderer::draw_text(Vec2 pos, float scale, GamicColor color, const char* text) {
    if (!text || !*text) return;
    static char buffer[64 * 1024]; // stb_easy_font: 4 verts/quad of {float x,y,z; uint8 rgba[4]}
    unsigned char col[4] = {255, 255, 255, 255};
    int quads = stb_easy_font_print(0, 0, const_cast<char*>(text), col, buffer, sizeof(buffer));
    uint32_t rgba = pack_color(color);
    for (int qi = 0; qi < quads; ++qi) {
        SpriteVertex q[4];
        for (int v = 0; v < 4; ++v) {
            float f[2];
            std::memcpy(f, buffer + (qi * 4 + v) * 16, sizeof(f));
            q[v] = {pos.x + f[0] * scale, pos.y + f[1] * scale, 0, 0.5f, 0.5f, rgba};
        }
        push_screen_quad(0, q);
    }
}

Vec2 Renderer::measure_text(const char* text, float scale) const {
    if (!text || !*text) return {0, 0};
    char* t = const_cast<char*>(text);
    return {static_cast<float>(stb_easy_font_width(t)) * scale, static_cast<float>(stb_easy_font_height(t)) * scale};
}

// ---- Submission ---------------------------------------------------------------------------------
// Letterboxed game image (+ overlay) into a window-sized target.
void Renderer::present(const wgpu::CommandEncoder& enc, const wgpu::TextureView& target, uint32_t w, uint32_t h) {
    wgpu::RenderPassColorAttachment ca;
    ca.view = target;
    ca.loadOp = wgpu::LoadOp::Clear;
    ca.storeOp = wgpu::StoreOp::Store;
    ca.clearValue = {0, 0, 0, 1};
    wgpu::RenderPassDescriptor rp;
    rp.colorAttachmentCount = 1;
    rp.colorAttachments = &ca;
    wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);
    const float scale = std::min(static_cast<float>(w) / static_cast<float>(width_), static_cast<float>(h) / static_cast<float>(height_));
    const float dw = std::floor(static_cast<float>(width_) * scale), dh = std::floor(static_cast<float>(height_) * scale);
    pass.SetViewport(std::floor((static_cast<float>(w) - dw) * 0.5f), std::floor((static_cast<float>(h) - dh) * 0.5f), dw, dh, 0, 1);
    pass.SetPipeline(pipes_.blit);
    pass.SetBindGroup(0, color_blit_group_);
    pass.Draw(3);
    pass.SetViewport(0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1);
    if (overlay_) overlay_(pass);
    pass.End();
}

bool Renderer::end_frame(const std::string& screenshot_path) {
    stats_ = {};
    stats_.meshes = static_cast<uint32_t>(mesh_cmds_.size());
    stats_.sprites = static_cast<uint32_t>(sprite_cmds_.size());
    stats_.lines = static_cast<uint32_t>(lines_.size() / 2);
    if (!device_) {
        if (!screenshot_path.empty())
            GAMIC_WARN("render", "screenshot \"%s\" skipped: no GPU (null renderer)", screenshot_path.c_str());
        window_capture_path_.clear();
        return true;
    }
    instance_.ProcessEvents();

    // World sprites: sort by (order, submission), then batch by texture.
    std::stable_sort(sprite_cmds_.begin(), sprite_cmds_.end(),
                     [](const SpriteCmd& a, const SpriteCmd& b) { return a.order < b.order; });
    if (sprite_cmds_.size() > kMaxQuads) sprite_cmds_.resize(kMaxQuads);
    std::vector<SpriteVertex> world_vertices;
    std::vector<Batch> world_batches;
    world_vertices.reserve(sprite_cmds_.size() * 4);
    for (const SpriteCmd& c : sprite_cmds_) {
        auto quad = static_cast<uint32_t>(world_vertices.size() / 4);
        if (world_batches.empty() || world_batches.back().texture != c.texture) world_batches.push_back({c.texture, quad, 0});
        world_batches.back().quad_count++;
        world_vertices.insert(world_vertices.end(), c.v, c.v + 4);
    }

    // ---- uploads: vertices, frame / object / joint / camera uniforms
    const uint64_t world_bytes = world_vertices.size() * sizeof(SpriteVertex);
    const uint64_t screen_bytes = screen_vertices_.size() * sizeof(SpriteVertex);
    const uint64_t line_bytes = lines_.size() * sizeof(LineVertex);
    const uint64_t screen_off = world_bytes, line_off = world_bytes + screen_bytes;
    const uint64_t vtx_total = world_bytes + screen_bytes + line_bytes;
    if (vtx_total > 0) {
        ensure_buffer(vertex_buffer_, vertex_capacity_, vtx_total, wgpu::BufferUsage::Vertex, "dynamic vertices");
        std::vector<uint8_t> staging(vtx_total);
        std::memcpy(staging.data(), world_vertices.data(), world_bytes);
        std::memcpy(staging.data() + screen_off, screen_vertices_.data(), screen_bytes);
        std::memcpy(staging.data() + line_off, lines_.data(), line_bytes);
        queue_.WriteBuffer(vertex_buffer_, 0, staging.data(), (vtx_total + 3) & ~uint64_t{3});
    }

    const Mat4 view_proj = frame_.proj * frame_.view;
    Mat4 light_vp;
    bool shadows = false;
    if (frame_.has_light) {
        const float E = std::max(frame_.shadow_extent, 1.0f);
        Vec3 dir = normalize_or_zero(frame_.light_dir);
        if (dot(dir, dir) < 1e-6f) dir = {0, -1, 0};
        Vec3 up = std::fabs(dir.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        Vec3 focus = frame_.camera_pos + frame_.camera_forward * (E * 0.5f);
        Mat4 light_view = mat4_look_at({0, 0, 0}, dir, up);
        Vec3 lp = transform_point(light_view, focus);
        const float texel = 2 * E / static_cast<float>(kShadowSize);
        lp.x = std::floor(lp.x / texel) * texel;
        lp.y = std::floor(lp.y / texel) * texel;
        Mat4 light_proj = mat4_ortho(lp.x - E, lp.x + E, lp.y - E, lp.y + E, -lp.z - 3 * E, -lp.z + 3 * E);
        light_vp = light_proj * light_view;
        for (const MeshCmd& m : mesh_cmds_) shadows = shadows || m.cast_shadows;
    }
    {
        Vec3 ld = normalize_or_zero(frame_.light_dir);
        const float li = frame_.light_intensity;
        FrameUniforms fu{view_proj,
                         light_vp,
                         {ld.x, ld.y, ld.z, 0},
                         {frame_.light_color.r * li, frame_.light_color.g * li, frame_.light_color.b * li, 1},
                         {frame_.ambient.r, frame_.ambient.g, frame_.ambient.b, 1},
                         {frame_.camera_pos.x, frame_.camera_pos.y, frame_.camera_pos.z, 1},
                         {clear_color_.r, clear_color_.g, clear_color_.b, frame_.fog_density},
                         {shadows ? 1.0f : 0.0f, 1.0f / static_cast<float>(kShadowSize), 0, 0}};
        queue_.WriteBuffer(frame_uniforms_, 0, &fu, sizeof(fu));
    }
    {
        const uint64_t obj_bytes = std::max<uint64_t>(1, mesh_cmds_.size()) * kUniformStride;
        const uint64_t joint_bytes = std::max<uint64_t>(1, joint_data_.size() / kMaxJoints) * kJointBlock;
        bool regroup = !object_group_;
        if (!object_uniforms_ || obj_bytes > object_capacity_) regroup = true;
        if (!joint_uniforms_ || joint_bytes > joint_capacity_) regroup = true;
        ensure_buffer(object_uniforms_, object_capacity_, obj_bytes, wgpu::BufferUsage::Uniform, "object uniforms");
        ensure_buffer(joint_uniforms_, joint_capacity_, joint_bytes, wgpu::BufferUsage::Uniform, "joint uniforms");
        if (regroup) {
            wgpu::BindGroupEntry e[2];
            e[0].binding = 0;
            e[0].buffer = object_uniforms_;
            e[0].size = sizeof(ObjectUniforms);
            e[1].binding = 1;
            e[1].buffer = joint_uniforms_;
            e[1].size = kJointBlock;
            wgpu::BindGroupDescriptor d;
            d.layout = bgl_object_;
            d.entryCount = 2;
            d.entries = e;
            object_group_ = device_.CreateBindGroup(&d);
        }
        if (!mesh_cmds_.empty()) {
            std::vector<uint8_t> objs(mesh_cmds_.size() * kUniformStride);
            for (size_t i = 0; i < mesh_cmds_.size(); ++i) {
                const MeshCmd& m = mesh_cmds_[i];
                ObjectUniforms o{m.model, normal_matrix(m.model), {m.color.r, m.color.g, m.color.b, m.color.a}, {m.emissive, 0, 0, 0}};
                std::memcpy(objs.data() + i * kUniformStride, &o, sizeof(o));
            }
            queue_.WriteBuffer(object_uniforms_, 0, objs.data(), objs.size());
        }
        if (!joint_data_.empty()) queue_.WriteBuffer(joint_uniforms_, 0, joint_data_.data(), joint_data_.size() * sizeof(Mat4));
    }
    {
        uint64_t cap = camera_uniforms_ ? 2 * kUniformStride : 0;
        if (!camera_uniforms_) {
            ensure_buffer(camera_uniforms_, cap, 2 * kUniformStride, wgpu::BufferUsage::Uniform, "camera uniforms");
            wgpu::BindGroupEntry e;
            e.binding = 0;
            e.buffer = camera_uniforms_;
            e.size = sizeof(Mat4);
            wgpu::BindGroupDescriptor d;
            d.layout = bgl_camera_;
            d.entryCount = 1;
            d.entries = &e;
            camera_group_ = device_.CreateBindGroup(&d);
        }
        const Mat4 screen = mat4_ortho(0, static_cast<float>(width_), static_cast<float>(height_), 0, -1, 1);
        queue_.WriteBuffer(camera_uniforms_, 0, &view_proj, sizeof(Mat4));
        queue_.WriteBuffer(camera_uniforms_, kUniformStride, &screen, sizeof(Mat4));
    }

    wgpu::CommandEncoder enc = device_.CreateCommandEncoder();

    // ---- shadow pass
    if (shadows) {
        wgpu::RenderPassDepthStencilAttachment da;
        da.view = shadow_view_;
        da.depthLoadOp = wgpu::LoadOp::Clear;
        da.depthStoreOp = wgpu::StoreOp::Store;
        da.depthClearValue = 1.0f;
        wgpu::RenderPassDescriptor rp;
        rp.depthStencilAttachment = &da;
        wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);
        draw_mesh_list(pass, true, false);
        draw_mesh_list(pass, true, true);
        pass.End();
    }

    // ---- main pass
    {
        wgpu::RenderPassColorAttachment ca;
        ca.view = color_view_;
        ca.loadOp = wgpu::LoadOp::Clear;
        ca.storeOp = wgpu::StoreOp::Store;
        ca.clearValue = {clear_color_.r, clear_color_.g, clear_color_.b, clear_color_.a};
        wgpu::RenderPassDepthStencilAttachment da;
        da.view = depth_view_;
        da.depthLoadOp = wgpu::LoadOp::Clear;
        da.depthStoreOp = wgpu::StoreOp::Discard;
        da.depthClearValue = 1.0f;
        wgpu::RenderPassDescriptor rp;
        rp.colorAttachmentCount = 1;
        rp.colorAttachments = &ca;
        rp.depthStencilAttachment = &da;
        wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);

        draw_mesh_list(pass, false, false);
        draw_mesh_list(pass, false, true);

        auto draw_quads = [&](const wgpu::RenderPipeline& pipe, uint64_t offset, uint64_t bytes,
                              const std::vector<Batch>& batches, uint32_t camera_offset) {
            if (batches.empty()) return;
            pass.SetPipeline(pipe);
            pass.SetBindGroup(0, camera_group_, 1, &camera_offset);
            pass.SetVertexBuffer(0, vertex_buffer_, offset, bytes);
            pass.SetIndexBuffer(quad_index_buffer_, wgpu::IndexFormat::Uint32);
            for (const Batch& b : batches) {
                pass.SetBindGroup(1, texture_or_white(b.texture).sprite_group);
                pass.DrawIndexed(b.quad_count * 6, 1, b.first_quad * 6, 0, 0);
                stats_.draw_calls++;
            }
        };
        draw_quads(pipes_.sprite_world, 0, world_bytes, world_batches, 0);
        if (!lines_.empty()) {
            const uint32_t cam = 0;
            pass.SetPipeline(pipes_.line);
            pass.SetBindGroup(0, camera_group_, 1, &cam);
            pass.SetVertexBuffer(0, vertex_buffer_, line_off, line_bytes);
            pass.Draw(static_cast<uint32_t>(lines_.size()));
            stats_.draw_calls++;
        }
        draw_quads(pipes_.sprite_screen, screen_off, screen_bytes, screen_batches_, static_cast<uint32_t>(kUniformStride));
        pass.End();
    }

    // ---- window: letterboxed blit + overlay (and an offscreen copy when a window capture was requested)
    bool presented = false;
    wgpu::Texture capture;
    uint32_t cap_w = 0, cap_h = 0;
    if (surface_) {
        configure_surface();
        wgpu::SurfaceTexture st;
        surface_.GetCurrentTexture(&st);
        if (st.status == wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal ||
            st.status == wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal) {
            present(enc, st.texture.CreateView(), surface_w_, surface_h_);
            presented = true;
            if (!window_capture_path_.empty()) {
                wgpu::TextureDescriptor td;
                td.size = {surface_w_, surface_h_, 1};
                td.format = surface_format_;
                td.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
                capture = device_.CreateTexture(&td);
                cap_w = surface_w_, cap_h = surface_h_;
                present(enc, capture.CreateView(), cap_w, cap_h);
            }
        } else if (st.status == wgpu::SurfaceGetCurrentTextureStatus::Outdated ||
                   st.status == wgpu::SurfaceGetCurrentTextureStatus::Lost) {
            surface_w_ = surface_h_ = 0; // reconfigure next frame
        }
    }
    wgpu::CommandBuffer cb = enc.Finish();
    queue_.Submit(1, &cb);
    if (presented) surface_.Present();

    bool ok = true;
    if (!screenshot_path.empty()) {
        std::vector<uint8_t> rgba;
        if (read_texture(color_target_, static_cast<uint32_t>(width_), static_cast<uint32_t>(height_), rgba) &&
            write_png(screenshot_path, width_, height_, rgba)) {
            GAMIC_INFO("render", "screenshot written: %s", screenshot_path.c_str());
        } else {
            GAMIC_ERROR("render", "failed to write screenshot %s", screenshot_path.c_str());
            ok = false;
        }
    }
    std::string window_capture_path;
    window_capture_path.swap(window_capture_path_);
    if (!window_capture_path.empty()) {
        std::vector<uint8_t> rgba;
        if (capture && read_texture(capture, cap_w, cap_h, rgba)) {
            if (surface_format_ == wgpu::TextureFormat::BGRA8Unorm || surface_format_ == wgpu::TextureFormat::BGRA8UnormSrgb)
                for (size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]);
            for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
            bool wrote = write_png(window_capture_path, static_cast<int>(cap_w), static_cast<int>(cap_h), rgba);
            if (wrote) GAMIC_INFO("render", "window capture written: %s (%ux%u)", window_capture_path.c_str(), cap_w, cap_h);
            else GAMIC_ERROR("render", "failed to write window capture %s", window_capture_path.c_str());
            ok = ok && wrote;
        } else {
            GAMIC_ERROR("render", "window capture %s failed (no window/swapchain this frame)", window_capture_path.c_str());
            ok = false;
        }
    }
    return ok;
}

} // namespace gamic
