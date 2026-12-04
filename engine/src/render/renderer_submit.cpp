// Renderer: end_frame — uploads, shadow + scene passes, post (bloom, composite, game post shader),
// screen UI, window present, screenshots.
#include "render/renderer.h"
#include "render/renderer_internal.h"

#include "core/log.h"

#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace gamic {
namespace {

bool write_png(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba)
{
    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
    }
    return stbi_write_png(path.c_str(), w, h, 4, rgba.data(), w * 4) != 0;
}

wgpu::RenderPassEncoder begin_color_pass(const wgpu::CommandEncoder& enc, const wgpu::TextureView& view,
                                         bool clear, wgpu::Color color = {0, 0, 0, 1})
{
    wgpu::RenderPassColorAttachment ca;
    ca.view = view;
    ca.loadOp = clear ? wgpu::LoadOp::Clear : wgpu::LoadOp::Load;
    ca.storeOp = wgpu::StoreOp::Store;
    ca.clearValue = color;
    wgpu::RenderPassDescriptor rp;
    rp.colorAttachmentCount = 1;
    rp.colorAttachments = &ca;
    return enc.BeginRenderPass(&rp);
}

} // namespace

Renderer::Rect Renderer::display_rect(uint32_t w, uint32_t h) const
{
    if (pw_ <= 0 || ph_ <= 0)
    {
        return {0, 0, 0, 0};
    }
    float scale = std::min(static_cast<float>(w) / static_cast<float>(pw_),
                           static_cast<float>(h) / static_cast<float>(ph_));
    if (pixel_perfect_ && scale >= 1)
    {
        scale = std::floor(scale);
    }
    const float dw = std::floor(static_cast<float>(pw_) * scale),
                dh = std::floor(static_cast<float>(ph_) * scale);
    return {std::floor((static_cast<float>(w) - dw) * 0.5f), std::floor((static_cast<float>(h) - dh) * 0.5f),
            dw, dh};
}

// Letterboxed display image (+ overlay) into a window-sized target.
void Renderer::present(const wgpu::CommandEncoder& enc, const wgpu::TextureView& target, uint32_t w,
                       uint32_t h)
{
    wgpu::RenderPassEncoder pass = begin_color_pass(enc, target, true);
    const Rect r = display_rect(w, h);
    pass.SetViewport(r.x, r.y, r.w, r.h, 0, 1);
    pass.SetPipeline(pipes_.blit);
    pass.SetBindGroup(0, pixel_perfect_ ? output_blit_nearest_group_ : output_blit_group_);
    pass.Draw(3);
    pass.SetViewport(0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1);
    if (overlay_)
    {
        overlay_(pass);
    }
    pass.End();
}

// Scene (HDR) -> [bloom] -> composite (+sRGB) -> [game post shader] -> display image. Everything before the
// last pass is at the scene's size; the last pass (composite or the post shader) draws the full display
// image, scaling up.
void Renderer::run_post(const wgpu::CommandEncoder& enc)
{
    const bool bloom = post_.bloom_strength > 0;
    const bool post_mat = post_.material && post_.material < materials_.size() &&
                          materials_[post_.material].ok && materials_[post_.material].desc.post;
    if (post_.material && !post_mat && post_.material < materials_.size() && materials_[post_.material].ok)
    {
        GAMIC_WARN("render", "PostProcess.material %s is a mesh material (set \"post\": true in its JSON)",
                   materials_[post_.material].desc.name.c_str());
    }

    // One 256-byte uniform slot per post pass.
    std::vector<uint8_t> slots(kUniformStride * 16, 0);
    uint32_t used = 0;
    auto slot = [&](float tw, float th)
    {
        PostUniforms u{{tw, th},
                       post_.bloom_threshold,
                       std::max(0.02f, post_.bloom_threshold * 0.1f),
                       post_.bloom_strength,
                       std::max(0.25f, post_.bloom_radius),
                       post_.output_srgb ? 1.0f : 0.0f,
                       0};
        std::memcpy(slots.data() + used * kUniformStride, &u, sizeof(u));
        return static_cast<uint32_t>(used++ * kUniformStride);
    };
    struct Pass
    {
        const wgpu::RenderPipeline* pipe;
        wgpu::TextureView target;
        wgpu::TextureView src;
        wgpu::TextureView src2;
        uint32_t offset;
        bool clear;
    };
    std::vector<Pass> passes;
    const wgpu::TextureView& unused =
        scene_view_; // second input of passes that only read one (never a target here)
    if (bloom)
    {
        passes.push_back(
            {&pipes_.prefilter, bloom_view_[0], scene_view_, unused, slot(1.0f / sw_, 1.0f / sh_), true});
        for (int i = 0; i + 1 < kBloomLevels; ++i)
        {
            passes.push_back({&pipes_.downsample, bloom_view_[i + 1], bloom_view_[i], unused,
                              slot(1.0f / bloom_w_[i], 1.0f / bloom_h_[i]), true});
        }
        for (int i = kBloomLevels - 2; i >= 0; --i)
        {
            passes.push_back({&pipes_.upsample, bloom_view_[i], bloom_view_[i + 1], unused,
                              slot(1.0f / bloom_w_[i + 1], 1.0f / bloom_h_[i + 1]), false});
        }
    }
    passes.push_back({&pipes_.composite, post_mat ? post_temp_view_ : output_view_, scene_view_,
                      bloom ? bloom_view_[0] : scene_view_, slot(1.0f / sw_, 1.0f / sh_), true});
    queue_.WriteBuffer(post_uniforms_, 0, slots.data(), used * kUniformStride);

    for (const Pass& p : passes)
    {
        wgpu::BindGroupEntry e[4];
        e[0].binding = 0, e[0].textureView = p.src;
        e[1].binding = 1, e[1].textureView = p.src2;
        e[2].binding = 2, e[2].sampler = sampler_linear_;
        e[3].binding = 3, e[3].buffer = post_uniforms_, e[3].size = sizeof(PostUniforms);
        wgpu::BindGroup group = make_group(bgl_post_, {e[0], e[1], e[2], e[3]});
        wgpu::RenderPassEncoder pass = begin_color_pass(enc, p.target, p.clear);
        pass.SetPipeline(*p.pipe);
        pass.SetBindGroup(0, group, 1, &p.offset);
        pass.Draw(3);
        pass.End();
    }

    if (post_mat)
    {
        PostMaterialUniforms u{{1.0f / sw_, 1.0f / sh_}, {0, 0}, {}}; // its input's texels
        std::copy(std::begin(post_.params), std::end(post_.params), u.params);
        queue_.WriteBuffer(post_mat_uniforms_, 0, &u, sizeof(u));
        wgpu::BindGroupEntry e[3];
        e[0].binding = 0, e[0].textureView = post_temp_view_;
        e[1].binding = 1, e[1].sampler = sampler_linear_;
        e[2].binding = 2, e[2].buffer = post_mat_uniforms_, e[2].size = sizeof(PostMaterialUniforms);
        wgpu::BindGroup group = make_group(bgl_post_mat_, {e[0], e[1], e[2]});
        wgpu::RenderPassEncoder pass = begin_color_pass(enc, output_view_, true);
        pass.SetPipeline(materials_[post_.material].pipeline);
        pass.SetBindGroup(0, group);
        pass.SetBindGroup(1, globals_group_);
        pass.Draw(3);
        pass.End();
    }
}

bool Renderer::end_frame(const std::string& screenshot_path)
{
    stats_ = {};
    stats_.meshes = static_cast<uint32_t>(mesh_cmds_.size());
    stats_.sprites = static_cast<uint32_t>(sprite_cmds_.size());
    stats_.lines = static_cast<uint32_t>(lines_.size() / 2);
    stats_.fx_quads = static_cast<uint32_t>(fx_vertices_.size() / 4);
    if (!device_)
    {
        if (!screenshot_path.empty())
        {
            GAMIC_WARN("render", "screenshot \"%s\" skipped: no GPU (null renderer)",
                       screenshot_path.c_str());
        }
        window_capture_path_.clear();
        return true;
    }
    instance_.ProcessEvents();

    // World sprites: sort by (order, submission), then batch by texture.
    std::stable_sort(sprite_cmds_.begin(), sprite_cmds_.end(),
                     [](const SpriteCmd& a, const SpriteCmd& b) { return a.order < b.order; });
    if (sprite_cmds_.size() > kMaxQuads)
    {
        sprite_cmds_.resize(kMaxQuads);
    }
    std::vector<SpriteVertex> world_vertices;
    std::vector<QuadBatch> world_batches;
    world_vertices.reserve(sprite_cmds_.size() * 4);
    for (const SpriteCmd& c : sprite_cmds_)
    {
        auto quad = static_cast<uint32_t>(world_vertices.size() / 4);
        if (world_batches.empty() || world_batches.back().texture != c.texture)
        {
            world_batches.push_back({c.texture, BlendMode::Alpha, false, quad, 0});
        }
        world_batches.back().quad_count++;
        world_vertices.insert(world_vertices.end(), c.v, c.v + 4);
    }

    // ---- uploads: vertices (world sprites | screen | lines | fx), uniforms, instances
    const uint64_t world_bytes = world_vertices.size() * sizeof(SpriteVertex);
    const uint64_t screen_bytes = screen_vertices_.size() * sizeof(SpriteVertex);
    const uint64_t line_bytes = lines_.size() * sizeof(LineVertex);
    const uint64_t fx_bytes = fx_vertices_.size() * sizeof(FxVertex);
    const uint64_t screen_off = world_bytes, line_off = screen_off + screen_bytes,
                   fx_off = (line_off + line_bytes + 15) & ~uint64_t{15};
    const uint64_t vtx_total = fx_off + fx_bytes;
    if (vtx_total > 0)
    {
        ensure_buffer(vertex_buffer_, vertex_capacity_, vtx_total, wgpu::BufferUsage::Vertex,
                      "dynamic vertices");
        // (sizes as size_t: 32-bit on the web)
        const size_t padded =
            static_cast<size_t>((vtx_total + 3) & ~uint64_t{3}); // WriteBuffer takes whole words
        std::vector<uint8_t> staging(padded, 0);
        std::memcpy(staging.data(), world_vertices.data(), static_cast<size_t>(world_bytes));
        std::memcpy(staging.data() + screen_off, screen_vertices_.data(), static_cast<size_t>(screen_bytes));
        std::memcpy(staging.data() + line_off, lines_.data(), static_cast<size_t>(line_bytes));
        std::memcpy(staging.data() + fx_off, fx_vertices_.data(), static_cast<size_t>(fx_bytes));
        queue_.WriteBuffer(vertex_buffer_, 0, staging.data(), padded);
    }

    // Reversed Z for the scene: depth 1 at the near plane, 0 far (z' = w - z), which with the float depth
    // buffer keeps precision nearly even out to the far plane (no z-fighting between a facade and the sign on
    // it).
    Mat4 reverse_z; // identity
    reverse_z.m[10] = -1, reverse_z.m[14] = 1;
    const Mat4 view_proj = reverse_z * frame_.proj * frame_.view;
    Mat4 light_vp;
    bool shadows = false;
    if (frame_.has_light)
    {
        const float E = std::max(frame_.shadow_extent, 1.0f);
        Vec3 dir = normalize_or_zero(frame_.light_dir);
        if (dot(dir, dir) < 1e-6f)
        {
            dir = {0, -1, 0};
        }
        Vec3 up = std::fabs(dir.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        Vec3 focus = frame_.camera_pos + frame_.camera_forward * (E * 0.5f);
        Mat4 light_view = mat4_look_at({0, 0, 0}, dir, up);
        Vec3 lp = transform_point(light_view, focus);
        const float texel = 2 * E / static_cast<float>(shadow_size_);
        lp.x = std::floor(lp.x / texel) * texel;
        lp.y = std::floor(lp.y / texel) * texel;
        Mat4 light_proj = mat4_ortho(lp.x - E, lp.x + E, lp.y - E, lp.y + E, -lp.z - 3 * E, -lp.z + 3 * E);
        light_vp = light_proj * light_view;
        for (const MeshCmd& m : mesh_cmds_)
        {
            shadows = shadows || m.d.cast_shadows;
        }
        shadows = shadows && shadow_quality_ > 0;
    }
    {
        Vec3 ld = normalize_or_zero(frame_.light_dir);
        const float li = frame_.light_intensity;
        FrameUniforms fu{view_proj,
                         light_vp,
                         {ld.x, ld.y, ld.z, 0},
                         {frame_.light_color.r * li, frame_.light_color.g * li, frame_.light_color.b * li, 1},
                         {frame_.ambient.r, frame_.ambient.g, frame_.ambient.b, 1},
                         {frame_.camera_pos.x, frame_.camera_pos.y, frame_.camera_pos.z, frame_.time},
                         {clear_color_.r, clear_color_.g, clear_color_.b, frame_.fog_density},
                         {shadows ? 1.0f : 0.0f, 1.0f / static_cast<float>(shadow_size_), 0, 0}};
        queue_.WriteBuffer(frame_uniforms_, 0, &fu, sizeof(fu));
        queue_.WriteBuffer(globals_uniforms_, 0, globals_, sizeof(globals_));
    }
    {
        std::vector<uint8_t> instances;
        build_mesh_batches(instances);
        stats_.mesh_batches = static_cast<uint32_t>(mesh_batches_.size());
        const uint64_t inst_bytes = std::max<uint64_t>(instances.size(), sizeof(InstanceData));
        const uint64_t joint_bytes = std::max<uint64_t>(1, joint_data_.size() / kMaxJoints) * kJointBlock;
        bool regroup = !object_group_ || inst_bytes > instance_capacity_ || joint_bytes > joint_capacity_;
        if (morphs_dirty_)
        {
            // a new skinned mesh with morph targets: re-upload them all
            morph_buffer_ = create_buffer(wgpu::BufferUsage::Storage, morph_data_.data(),
                                          morph_data_.size() * sizeof(float), "morphs");
            morphs_dirty_ = false;
            regroup = true;
        }
        ensure_buffer(instance_buffer_, instance_capacity_, inst_bytes, wgpu::BufferUsage::Storage,
                      "instances");
        ensure_buffer(joint_uniforms_, joint_capacity_, joint_bytes, wgpu::BufferUsage::Uniform,
                      "joint uniforms");
        if (regroup)
        {
            wgpu::BindGroupEntry e[3];
            e[0].binding = 0, e[0].buffer = instance_buffer_, e[0].size = instance_capacity_;
            e[1].binding = 1, e[1].buffer = joint_uniforms_, e[1].size = kJointBlock;
            e[2].binding = 2, e[2].buffer = morph_buffer_, e[2].size = morph_data_.size() * sizeof(float);
            object_group_ = make_group(bgl_object_, {e[0], e[1], e[2]});
        }
        if (!instances.empty())
        {
            queue_.WriteBuffer(instance_buffer_, 0, instances.data(), instances.size());
        }
        if (!joint_data_.empty())
        {
            queue_.WriteBuffer(joint_uniforms_, 0, joint_data_.data(), joint_data_.size() * sizeof(Mat4));
        }
    }
    {
        const Mat4 screen = mat4_ortho(0, static_cast<float>(width_), static_cast<float>(height_), 0, -1, 1);
        queue_.WriteBuffer(camera_uniforms_, 0, &view_proj, sizeof(Mat4));
        queue_.WriteBuffer(camera_uniforms_, kUniformStride, &screen, sizeof(Mat4));
    }

    wgpu::CommandEncoder enc = device_.CreateCommandEncoder();

    // ---- shadow pass
    if (shadows)
    {
        wgpu::RenderPassDepthStencilAttachment da;
        da.view = shadow_view_;
        da.depthLoadOp = wgpu::LoadOp::Clear;
        da.depthStoreOp = wgpu::StoreOp::Store;
        da.depthClearValue = 1.0f;
        wgpu::RenderPassDescriptor rp;
        rp.depthStencilAttachment = &da;
        wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);
        draw_mesh_batches(pass, true);
        pass.End();
    }

    auto draw_quads = [&](const wgpu::RenderPassEncoder& pass, const std::vector<QuadBatch>& batches,
                          uint64_t offset, uint64_t bytes, uint32_t camera_offset,
                          const wgpu::RenderPipeline& alpha, const wgpu::RenderPipeline& add)
    {
        if (batches.empty())
        {
            return;
        }
        pass.SetBindGroup(0, camera_group_, 1, &camera_offset);
        pass.SetVertexBuffer(0, vertex_buffer_, offset, bytes);
        pass.SetIndexBuffer(quad_index_buffer_, wgpu::IndexFormat::Uint32);
        const wgpu::RenderPipeline* bound = nullptr;
        for (const QuadBatch& b : batches)
        {
            const wgpu::RenderPipeline* pipe = b.blend == BlendMode::Additive ? &add : &alpha;
            if (pipe != bound)
            {
                pass.SetPipeline(*pipe), bound = pipe;
            }
            const GpuTexture& t = texture_or_white(b.texture);
            pass.SetBindGroup(1, b.linear ? t.linear_group : t.nearest_group);
            pass.DrawIndexed(b.quad_count * 6, 1, b.first_quad * 6, 0, 0);
            stats_.draw_calls++;
        }
    };

    // ---- scene pass (HDR): meshes, world sprites, debug lines, effects
    {
        wgpu::RenderPassColorAttachment ca;
        ca.view = msaa_ > 1 ? scene_msaa_view_ : scene_view_;
        if (msaa_ > 1)
        {
            ca.resolveTarget = scene_view_;
        }
        ca.loadOp = wgpu::LoadOp::Clear;
        ca.storeOp = msaa_ > 1 ? wgpu::StoreOp::Discard : wgpu::StoreOp::Store;
        ca.clearValue = {clear_color_.r, clear_color_.g, clear_color_.b, clear_color_.a};
        wgpu::RenderPassDepthStencilAttachment da;
        da.view = depth_view_;
        da.depthLoadOp = wgpu::LoadOp::Clear;
        da.depthStoreOp = wgpu::StoreOp::Discard;
        da.depthClearValue = 0.0f; // reversed Z
        wgpu::RenderPassDescriptor rp;
        rp.colorAttachmentCount = 1;
        rp.colorAttachments = &ca;
        rp.depthStencilAttachment = &da;
        wgpu::RenderPassEncoder pass = enc.BeginRenderPass(&rp);
        draw_mesh_batches(pass, false);
        draw_quads(pass, world_batches, 0, world_bytes, 0, pipes_.sprite_world, pipes_.sprite_world);
        if (!lines_.empty())
        {
            const uint32_t cam = 0;
            pass.SetPipeline(pipes_.line);
            pass.SetBindGroup(0, camera_group_, 1, &cam);
            pass.SetVertexBuffer(0, vertex_buffer_, line_off, line_bytes);
            pass.Draw(static_cast<uint32_t>(lines_.size()));
            stats_.draw_calls++;
        }
        draw_quads(pass, fx_batches_, fx_off, fx_bytes, 0, pipes_.fx_alpha, pipes_.fx_add);
        pass.End();
    }

    // ---- post into the display image, then screen-space UI on top
    run_post(enc);
    if (!ui_draws_.empty())
    {
        // per-draw uniforms for retained UI geometry
        const uint64_t bytes = ui_draws_.size() * kUniformStride;
        if (!ui_uniforms_ || bytes > ui_uniform_capacity_)
        {
            ensure_buffer(ui_uniforms_, ui_uniform_capacity_, bytes, wgpu::BufferUsage::Uniform,
                          "ui uniforms");
            wgpu::BindGroupEntry e;
            e.binding = 0, e.buffer = ui_uniforms_, e.size = 80;
            ui_group_ = make_group(bgl_ui_, {e});
        }
        std::vector<uint8_t> slots(static_cast<size_t>(bytes), 0);
        const Mat4 screen = mat4_ortho(0, static_cast<float>(pw_), static_cast<float>(ph_), 0, -1,
                                       1); // UI geometry is in render pixels
        for (size_t i = 0; i < ui_draws_.size(); ++i)
        {
            const Mat4 m = screen * ui_draws_[i].transform;
            const float t[4] = {ui_draws_[i].translation.x, ui_draws_[i].translation.y, 0, 0};
            std::memcpy(slots.data() + i * kUniformStride, m.m, sizeof(m.m));
            std::memcpy(slots.data() + i * kUniformStride + 64, t, sizeof(t));
        }
        queue_.WriteBuffer(ui_uniforms_, 0, slots.data(), static_cast<size_t>(bytes));
    }
    if (!screen_batches_.empty() || !ui_draws_.empty())
    {
        wgpu::RenderPassEncoder pass = begin_color_pass(enc, output_view_, false);
        draw_quads(pass, screen_batches_, screen_off, screen_bytes, static_cast<uint32_t>(kUniformStride),
                   pipes_.screen_alpha, pipes_.screen_add);
        if (!ui_draws_.empty())
        {
            pass.SetPipeline(pipes_.ui);
        }
        for (size_t i = 0; i < ui_draws_.size(); ++i)
        {
            const UiDraw& d = ui_draws_[i];
            const UiGeometry& g = ui_geometry_[d.geometry];
            if (!g.vb)
            {
                continue;
            }
            const auto offset = static_cast<uint32_t>(i * kUniformStride);
            pass.SetBindGroup(0, ui_group_, 1, &offset);
            const GpuTexture& ut = texture_or_white(d.texture);
            pass.SetBindGroup(1, ui_nearest_ ? ut.ui_nearest_group : ut.ui_group);
            int x0 = 0, y0 = 0, x1 = pw_,
                y1 = ph_; // RmlUi works in render pixels (its dp ratio is the render scale)
            if (d.scissor)
            {
                x0 = std::clamp(d.sx, 0, pw_), y0 = std::clamp(d.sy, 0, ph_);
                x1 = std::clamp(d.sx + d.sw, 0, pw_), y1 = std::clamp(d.sy + d.sh, 0, ph_);
            }
            if (x1 <= x0 || y1 <= y0)
            {
                continue;
            }
            pass.SetScissorRect(static_cast<uint32_t>(x0), static_cast<uint32_t>(y0),
                                static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0));
            pass.SetVertexBuffer(0, g.vb);
            pass.SetIndexBuffer(g.ib, wgpu::IndexFormat::Uint32);
            pass.DrawIndexed(g.index_count);
            stats_.draw_calls++;
        }
        pass.End();
    }

    // ---- window: letterboxed blit + overlay (and an offscreen copy when a window capture was requested)
    [[maybe_unused]] bool presented = false; // (the browser presents on its own)
    wgpu::Texture capture;
    uint32_t cap_w = 0;
    uint32_t cap_h = 0;
    if (surface_lost_)
    {
        recreate_surface();
    }
    if (surface_)
    {
        configure_surface();
        wgpu::SurfaceTexture st;
        surface_.GetCurrentTexture(&st);
        if (st.status == wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal ||
            st.status == wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal)
        {
            present(enc, st.texture.CreateView(), surface_w_, surface_h_);
            presented = true;
            if (!window_capture_path_.empty())
            {
                wgpu::TextureDescriptor td;
                td.size = {surface_w_, surface_h_, 1};
                td.format = surface_format_;
                td.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
                capture = device_.CreateTexture(&td);
                cap_w = surface_w_, cap_h = surface_h_;
                present(enc, capture.CreateView(), cap_w, cap_h);
            }
        }
        else if (st.status == wgpu::SurfaceGetCurrentTextureStatus::Outdated ||
                 st.status == wgpu::SurfaceGetCurrentTextureStatus::Lost)
        {
            surface_w_ = surface_h_ = 0; // reconfigure next frame
#ifdef __ANDROID__
            if (st.status == wgpu::SurfaceGetCurrentTextureStatus::Lost)
            {
                surface_lost_ = true; // a new native window
            }
#endif
        }
    }
    wgpu::CommandBuffer cb = enc.Finish();
    queue_.Submit(1, &cb);
#ifndef __EMSCRIPTEN__ // the browser presents the canvas after each animation frame by itself
    if (presented)
    {
        surface_.Present();
    }
#endif

    bool ok = true;
    if (!screenshot_path.empty())
    {
        std::vector<uint8_t> rgba;
        if (read_texture(output_, static_cast<uint32_t>(pw_), static_cast<uint32_t>(ph_), rgba) &&
            write_png(screenshot_path, pw_, ph_, rgba))
        {
            GAMIC_INFO("render", "screenshot written: %s", screenshot_path.c_str());
        }
        else
        {
            GAMIC_ERROR("render", "failed to write screenshot %s", screenshot_path.c_str());
            ok = false;
        }
    }
    std::string window_capture_path;
    window_capture_path.swap(window_capture_path_);
    if (!window_capture_path.empty())
    {
        std::vector<uint8_t> rgba;
        if (capture && read_texture(capture, cap_w, cap_h, rgba))
        {
            if (surface_format_ == wgpu::TextureFormat::BGRA8Unorm ||
                surface_format_ == wgpu::TextureFormat::BGRA8UnormSrgb)
            {
                for (size_t i = 0; i < rgba.size(); i += 4)
                {
                    std::swap(rgba[i], rgba[i + 2]);
                }
            }
            for (size_t i = 3; i < rgba.size(); i += 4)
            {
                rgba[i] = 255;
            }
            bool wrote =
                write_png(window_capture_path, static_cast<int>(cap_w), static_cast<int>(cap_h), rgba);
            if (wrote)
            {
                GAMIC_INFO("render", "window capture written: %s (%ux%u)", window_capture_path.c_str(), cap_w,
                           cap_h);
            }
            else
            {
                GAMIC_ERROR("render", "failed to write window capture %s", window_capture_path.c_str());
            }
            ok = ok && wrote;
        }
        else
        {
            GAMIC_ERROR("render", "window capture %s failed (no window/swapchain this frame)",
                        window_capture_path.c_str());
            ok = false;
        }
    }
    return ok;
}

} // namespace gamic
