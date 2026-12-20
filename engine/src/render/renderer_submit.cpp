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

bool write_png(const std::string& path, int width, int height, const std::vector<uint8_t>& rgba)
{
    std::error_code ignored;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
    {
        std::filesystem::create_directories(parent, ignored);
    }
    return stbi_write_png(path.c_str(), width, height, 4, rgba.data(), width * 4) != 0;
}

wgpu::RenderPassEncoder begin_color_pass(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& view,
                                         bool clear, wgpu::Color color = {0, 0, 0, 1})
{
    wgpu::RenderPassColorAttachment attachment;
    attachment.view = view;
    attachment.loadOp = clear ? wgpu::LoadOp::Clear : wgpu::LoadOp::Load;
    attachment.storeOp = wgpu::StoreOp::Store;
    attachment.clearValue = color;
    wgpu::RenderPassDescriptor pass_desc;
    pass_desc.colorAttachmentCount = 1;
    pass_desc.colorAttachments = &attachment;
    return encoder.BeginRenderPass(&pass_desc);
}

wgpu::BindGroupEntry texture_binding(uint32_t binding, const wgpu::TextureView& view)
{
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.textureView = view;
    return entry;
}

wgpu::BindGroupEntry sampler_binding(uint32_t binding, const wgpu::Sampler& sampler)
{
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.sampler = sampler;
    return entry;
}

wgpu::BindGroupEntry buffer_binding(uint32_t binding, const wgpu::Buffer& buffer, uint64_t size)
{
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.buffer = buffer;
    entry.size = size;
    return entry;
}

// Reversed Z for the scene: depth 1 at the near plane, 0 far (z' = w - z), which with the float depth
// buffer keeps precision nearly even out to the far plane (no z-fighting between a facade and the sign on
// it).
Mat4 reverse_z()
{
    Mat4 result; // identity
    result.m[10] = -1;
    result.m[14] = 1;
    return result;
}

} // namespace

Renderer::Rect Renderer::display_rect(uint32_t window_width, uint32_t window_height) const
{
    if (output_width_ <= 0 || output_height_ <= 0)
    {
        return {0, 0, 0, 0};
    }
    const auto window_w = static_cast<float>(window_width);
    const auto window_h = static_cast<float>(window_height);
    float scale =
        std::min(window_w / static_cast<float>(output_width_), window_h / static_cast<float>(output_height_));
    if (pixel_perfect_ && !pixel_fill_ && scale >= 1)
    {
        scale = std::floor(scale);
    }
    const float shown_width = std::floor(static_cast<float>(output_width_) * scale);
    const float shown_height = std::floor(static_cast<float>(output_height_) * scale);
    return {std::floor((window_w - shown_width) * 0.5f), std::floor((window_h - shown_height) * 0.5f),
            shown_width, shown_height};
}

// Letterboxed display image (+ overlay) into a window-sized target.
void Renderer::present(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& target, uint32_t width,
                       uint32_t height)
{
    wgpu::RenderPassEncoder pass = begin_color_pass(encoder, target, true);
    const Rect rect = display_rect(width, height);
    pass.SetViewport(rect.x, rect.y, rect.w, rect.h, 0, 1);
    pass.SetPipeline(pipes_.blit);
    pass.SetBindGroup(0, pixel_perfect_ ? output_blit_nearest_group_ : output_blit_group_);
    pass.Draw(3);
    pass.SetViewport(0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1);
    if (overlay_)
    {
        overlay_(pass);
    }
    pass.End();
}

// Scene (HDR) -> [bloom] -> composite (+sRGB) -> [game post shader] -> display image. Everything before the
// last pass is at the scene's size; the last pass (composite or the post shader) draws the full display
// image, scaling up.
void Renderer::run_post(const wgpu::CommandEncoder& encoder)
{
    const bool material_ok =
        post_.material && post_.material < materials_.size() && materials_[post_.material].ok;
    const bool post_material = material_ok && materials_[post_.material].desc.post;
    if (material_ok && !post_material)
    {
        GAMIC_WARN("render", "PostProcess.material %s is a mesh material (set \"post\": true in its JSON)",
                   materials_[post_.material].desc.name.c_str());
    }
    std::vector<uint8_t> uniforms;
    const std::vector<PostPass> passes = post_passes(post_material, uniforms);
    queue_.WriteBuffer(post_uniforms_, 0, uniforms.data(), uniforms.size());
    for (const PostPass& post_pass : passes)
    {
        wgpu::BindGroup group =
            make_group(bgl_post_, {texture_binding(0, post_pass.source), texture_binding(1, post_pass.second),
                                   sampler_binding(2, sampler_linear_),
                                   buffer_binding(3, post_uniforms_, sizeof(PostUniforms)),
                                   texture_binding(4, lut_view_)});
        wgpu::RenderPassEncoder pass = begin_color_pass(encoder, post_pass.target, post_pass.clear);
        pass.SetPipeline(*post_pass.pipeline);
        pass.SetBindGroup(0, group, 1, &post_pass.uniform_offset);
        pass.Draw(3);
        pass.End();
    }
    if (post_material)
    {
        run_post_material(encoder);
    }
}

// The bloom chain (when on) and the composite, each with its own 256-byte uniform slot in uniforms.
std::vector<Renderer::PostPass> Renderer::post_passes(bool post_material, std::vector<uint8_t>& uniforms)
{
    uniforms.clear();
    // texel: the size of one texel of the pass's input, in UV units
    auto slot = [&](uint32_t input_width, uint32_t input_height)
    {
        PostUniforms values{{1.0f / static_cast<float>(input_width), 1.0f / static_cast<float>(input_height)},
                            post_.bloom_threshold,
                            std::max(0.02f, post_.bloom_threshold * 0.1f),
                            post_.bloom_strength,
                            std::max(0.25f, post_.bloom_radius),
                            post_.output_srgb ? 1.0f : 0.0f,
                            snap_ ? 1.0f : 0.0f};
        const auto offset = static_cast<uint32_t>(uniforms.size());
        uniforms.resize(uniforms.size() + kUniformStride, 0);
        std::memcpy(uniforms.data() + offset, &values, sizeof(values));
        return offset;
    };
    const auto scene_w = static_cast<uint32_t>(scene_width_);
    const auto scene_h = static_cast<uint32_t>(scene_height_);
    const wgpu::TextureView& unused = scene_view_; // second input of passes that read one (never a target)
    const bool bloom = post_.bloom_strength > 0;
    std::vector<PostPass> passes;
    if (bloom)
    {
        passes.push_back(
            {&pipes_.prefilter, bloom_view_[0], scene_view_, unused, slot(scene_w, scene_h), true});
        for (int i = 0; i + 1 < kBloomLevels; ++i)
        {
            passes.push_back({&pipes_.downsample, bloom_view_[i + 1], bloom_view_[i], unused,
                              slot(bloom_width_[i], bloom_height_[i]), true});
        }
        for (int i = kBloomLevels - 2; i >= 0; --i)
        {
            passes.push_back({&pipes_.upsample, bloom_view_[i], bloom_view_[i + 1], unused,
                              slot(bloom_width_[i + 1], bloom_height_[i + 1]), false});
        }
    }
    passes.push_back({&pipes_.composite, post_material ? post_temp_view_ : output_view_, scene_view_,
                      bloom ? bloom_view_[0] : scene_view_, slot(scene_w, scene_h), true});
    return passes;
}

// The game's post shader: the composited image (post_temp_) -> the display image.
void Renderer::run_post_material(const wgpu::CommandEncoder& encoder)
{
    PostMaterialUniforms values{
        {1.0f / static_cast<float>(scene_width_), 1.0f / static_cast<float>(scene_height_)},
        {0, 0},
        {}}; // its input's texels
    std::copy(std::begin(post_.params), std::end(post_.params), values.params);
    queue_.WriteBuffer(post_mat_uniforms_, 0, &values, sizeof(values));
    wgpu::BindGroup group =
        make_group(bgl_post_mat_, {texture_binding(0, post_temp_view_), sampler_binding(1, sampler_linear_),
                                   buffer_binding(2, post_mat_uniforms_, sizeof(PostMaterialUniforms))});
    wgpu::RenderPassEncoder pass = begin_color_pass(encoder, output_view_, true);
    pass.SetPipeline(materials_[post_.material].pipeline);
    pass.SetBindGroup(0, group);
    pass.SetBindGroup(1, globals_group_);
    pass.Draw(3);
    pass.End();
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

    const FrameVertices vertices = upload_vertices();
    const Mat4 view_proj = reverse_z() * frame_.proj * frame_.view;
    const bool shadows = upload_frame_uniforms(view_proj);
    upload_instances();
    const Mat4 screen = mat4_ortho(0, static_cast<float>(width_), static_cast<float>(height_), 0, -1, 1);
    queue_.WriteBuffer(camera_uniforms_, 0, &view_proj, sizeof(Mat4));
    queue_.WriteBuffer(camera_uniforms_, kUniformStride, &screen, sizeof(Mat4));

    wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
    if (shadows)
    {
        draw_shadow_pass(encoder);
    }
    draw_scene_pass(encoder, vertices);
    draw_lit_pass(encoder); // lit 2D quads, lit into the scene
    update_palette_lut();
    if (lit_frame_ && light2d_.bloom_strength > 0 && post_.bloom_strength <= 0)
    {
        post_.bloom_strength = light2d_.bloom_strength;
        post_.bloom_threshold = light2d_.bloom_threshold;
    }
    run_post(encoder); // into the display image
    upload_ui_uniforms();
    draw_screen_pass(encoder, vertices); // screen quads and UI on top
    WindowCapture capture;
    [[maybe_unused]] const bool presented = present_window(encoder, capture);
    wgpu::CommandBuffer commands = encoder.Finish();
    queue_.Submit(1, &commands);
#ifndef __EMSCRIPTEN__ // the browser presents the canvas after each animation frame by itself
    if (presented)
    {
        surface_.Present();
    }
#endif

    bool ok = true;
    if (!screenshot_path.empty())
    {
        ok = write_screenshot(screenshot_path);
    }
    if (!window_capture_path_.empty())
    {
        ok = write_window_capture(capture) && ok;
    }
    return ok;
}

// World sprites (sorted by order, then submission, and batched by texture), screen quads, lines and
// effects, packed into one vertex buffer.
Renderer::FrameVertices Renderer::upload_vertices()
{
    std::stable_sort(sprite_cmds_.begin(), sprite_cmds_.end(),
                     [](const SpriteCmd& a, const SpriteCmd& b) { return a.order < b.order; });
    if (sprite_cmds_.size() > kMaxQuads)
    {
        sprite_cmds_.resize(kMaxQuads);
    }
    FrameVertices frame;
    std::vector<SpriteVertex> world_vertices;
    world_vertices.reserve(sprite_cmds_.size() * 4);
    for (const SpriteCmd& cmd : sprite_cmds_)
    {
        auto quad = static_cast<uint32_t>(world_vertices.size() / 4);
        if (frame.world_batches.empty() || frame.world_batches.back().texture != cmd.texture)
        {
            frame.world_batches.push_back({cmd.texture, BlendMode::Alpha, false, quad, 0});
        }
        frame.world_batches.back().quad_count++;
        world_vertices.insert(world_vertices.end(), cmd.vertices, cmd.vertices + 4);
    }
    frame.world_bytes = world_vertices.size() * sizeof(SpriteVertex);
    frame.screen_bytes = screen_vertices_.size() * sizeof(SpriteVertex);
    frame.line_bytes = lines_.size() * sizeof(LineVertex);
    frame.fx_bytes = fx_vertices_.size() * sizeof(FxVertex);
    frame.screen_offset = frame.world_bytes;
    frame.line_offset = frame.screen_offset + frame.screen_bytes;
    frame.fx_offset = (frame.line_offset + frame.line_bytes + 15) & ~uint64_t{15};
    const uint64_t total = frame.fx_offset + frame.fx_bytes;
    if (total == 0)
    {
        return frame;
    }
    ensure_buffer(vertex_buffer_, vertex_capacity_, total, wgpu::BufferUsage::Vertex, "dynamic vertices");
    // (sizes as size_t: 32-bit on the web)
    const auto padded = static_cast<size_t>((total + 3) & ~uint64_t{3}); // WriteBuffer takes whole words
    std::vector<uint8_t> staging(padded, 0);
    std::memcpy(staging.data(), world_vertices.data(), static_cast<size_t>(frame.world_bytes));
    std::memcpy(staging.data() + frame.screen_offset, screen_vertices_.data(),
                static_cast<size_t>(frame.screen_bytes));
    std::memcpy(staging.data() + frame.line_offset, lines_.data(), static_cast<size_t>(frame.line_bytes));
    std::memcpy(staging.data() + frame.fx_offset, fx_vertices_.data(), static_cast<size_t>(frame.fx_bytes));
    queue_.WriteBuffer(vertex_buffer_, 0, staging.data(), padded);
    return frame;
}

// The directional light's view-projection for the shadow map: an ortho box of half-size shadow_extent around
// a point ahead of the camera, snapped to whole shadow-map texels so shadows don't shimmer as it moves.
Mat4 Renderer::light_view_proj() const
{
    const float extent = std::max(frame_.shadow_extent, 1.0f);
    Vec3 dir = normalize_or_zero(frame_.light_dir);
    if (dot(dir, dir) < 1e-6f)
    {
        dir = {0, -1, 0};
    }
    const Vec3 up = std::fabs(dir.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
    const Vec3 focus = frame_.camera_pos + frame_.camera_forward * (extent * 0.5f);
    const Mat4 light_view = mat4_look_at({0, 0, 0}, dir, up);
    Vec3 center = transform_point(light_view, focus);
    const float texel = 2 * extent / static_cast<float>(shadow_size_);
    center.x = std::floor(center.x / texel) * texel;
    center.y = std::floor(center.y / texel) * texel;
    const Mat4 light_proj = mat4_ortho(center.x - extent, center.x + extent, center.y - extent,
                                       center.y + extent, -center.z - 3 * extent, -center.z + 3 * extent);
    return light_proj * light_view;
}

bool Renderer::upload_frame_uniforms(const Mat4& view_proj)
{
    Mat4 light_vp;
    bool shadows = false;
    if (frame_.has_light)
    {
        light_vp = light_view_proj();
        for (const MeshCmd& cmd : mesh_cmds_)
        {
            shadows = shadows || cmd.draw.cast_shadows;
        }
        shadows = shadows && shadow_quality_ > 0;
    }
    const Vec3 light_dir = normalize_or_zero(frame_.light_dir);
    const float intensity = frame_.light_intensity;
    const GamicColor& light = frame_.light_color;
    FrameUniforms uniforms{view_proj,
                           light_vp,
                           {light_dir.x, light_dir.y, light_dir.z, 0},
                           {light.r * intensity, light.g * intensity, light.b * intensity, 1},
                           {frame_.ambient.r, frame_.ambient.g, frame_.ambient.b, 1},
                           {frame_.camera_pos.x, frame_.camera_pos.y, frame_.camera_pos.z, frame_.time},
                           {clear_color_.r, clear_color_.g, clear_color_.b, frame_.fog_density},
                           {shadows ? 1.0f : 0.0f, 1.0f / static_cast<float>(shadow_size_), 0, 0}};
    queue_.WriteBuffer(frame_uniforms_, 0, &uniforms, sizeof(uniforms));
    queue_.WriteBuffer(globals_uniforms_, 0, globals_, sizeof(globals_));
    return shadows;
}

// Per-instance data (batched meshes), joint matrices and morph targets, and the object bind group over them.
void Renderer::upload_instances()
{
    std::vector<uint8_t> instances;
    build_mesh_batches(instances);
    stats_.mesh_batches = static_cast<uint32_t>(mesh_batches_.size());
    const uint64_t instance_bytes = std::max<uint64_t>(instances.size(), sizeof(InstanceData));
    const uint64_t joint_bytes = std::max<uint64_t>(1, joint_data_.size() / kMaxJoints) * kJointBlock;
    bool regroup = !object_group_ || instance_bytes > instance_capacity_ || joint_bytes > joint_capacity_;
    if (morphs_dirty_)
    {
        // a new skinned mesh with morph targets: re-upload them all
        morph_buffer_ = create_buffer(wgpu::BufferUsage::Storage, morph_data_.data(),
                                      morph_data_.size() * sizeof(float), "morphs");
        morphs_dirty_ = false;
        regroup = true;
    }
    ensure_buffer(instance_buffer_, instance_capacity_, instance_bytes, wgpu::BufferUsage::Storage,
                  "instances");
    ensure_buffer(joint_uniforms_, joint_capacity_, joint_bytes, wgpu::BufferUsage::Uniform,
                  "joint uniforms");
    if (regroup)
    {
        object_group_ =
            make_group(bgl_object_, {buffer_binding(0, instance_buffer_, instance_capacity_),
                                     buffer_binding(1, joint_uniforms_, kJointBlock),
                                     buffer_binding(2, morph_buffer_, morph_data_.size() * sizeof(float))});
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

// Per-draw uniforms for retained UI geometry: its transform and translation (RmlUi works in render pixels).
void Renderer::upload_ui_uniforms()
{
    if (ui_draws_.empty())
    {
        return;
    }
    const uint64_t bytes = ui_draws_.size() * kUniformStride;
    if (!ui_uniforms_ || bytes > ui_uniform_capacity_)
    {
        ensure_buffer(ui_uniforms_, ui_uniform_capacity_, bytes, wgpu::BufferUsage::Uniform, "ui uniforms");
        ui_group_ = make_group(bgl_ui_, {buffer_binding(0, ui_uniforms_, 80)});
    }
    std::vector<uint8_t> slots(static_cast<size_t>(bytes), 0);
    const Mat4 screen =
        mat4_ortho(0, static_cast<float>(output_width_), static_cast<float>(output_height_), 0, -1, 1);
    for (size_t i = 0; i < ui_draws_.size(); ++i)
    {
        const Mat4 transform = screen * ui_draws_[i].transform;
        const float translation[4] = {ui_draws_[i].translation.x, ui_draws_[i].translation.y, 0, 0};
        std::memcpy(slots.data() + i * kUniformStride, transform.m, sizeof(transform.m));
        std::memcpy(slots.data() + i * kUniformStride + 64, translation, sizeof(translation));
    }
    queue_.WriteBuffer(ui_uniforms_, 0, slots.data(), static_cast<size_t>(bytes));
}

void Renderer::draw_shadow_pass(const wgpu::CommandEncoder& encoder)
{
    wgpu::RenderPassDepthStencilAttachment depth;
    depth.view = shadow_view_;
    depth.depthLoadOp = wgpu::LoadOp::Clear;
    depth.depthStoreOp = wgpu::StoreOp::Store;
    depth.depthClearValue = 1.0f;
    wgpu::RenderPassDescriptor pass_desc;
    pass_desc.depthStencilAttachment = &depth;
    wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_desc);
    draw_mesh_batches(pass, true);
    pass.End();
}

// The scene pass (HDR, multisampled when MSAA is on): meshes, world sprites, debug lines, effects.
void Renderer::draw_scene_pass(const wgpu::CommandEncoder& encoder, const FrameVertices& vertices)
{
    const bool multisampled = msaa_ > 1;
    wgpu::RenderPassColorAttachment color;
    color.view = multisampled ? scene_msaa_view_ : scene_view_;
    if (multisampled)
    {
        color.resolveTarget = scene_view_;
    }
    color.loadOp = wgpu::LoadOp::Clear;
    color.storeOp = multisampled ? wgpu::StoreOp::Discard : wgpu::StoreOp::Store;
    color.clearValue = {clear_color_.r, clear_color_.g, clear_color_.b, clear_color_.a};
    wgpu::RenderPassDepthStencilAttachment depth;
    depth.view = depth_view_;
    depth.depthLoadOp = wgpu::LoadOp::Clear;
    depth.depthStoreOp = wgpu::StoreOp::Discard;
    depth.depthClearValue = 0.0f; // reversed Z
    wgpu::RenderPassDescriptor pass_desc;
    pass_desc.colorAttachmentCount = 1;
    pass_desc.colorAttachments = &color;
    pass_desc.depthStencilAttachment = &depth;
    wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_desc);
    draw_mesh_batches(pass, false);
    draw_quads(pass, vertices.world_batches, 0, vertices.world_bytes, 0, pipes_.sprite_world,
               pipes_.sprite_world);
    if (!lines_.empty())
    {
        const uint32_t camera_offset = 0;
        pass.SetPipeline(pipes_.line);
        pass.SetBindGroup(0, camera_group_, 1, &camera_offset);
        pass.SetVertexBuffer(0, vertex_buffer_, vertices.line_offset, vertices.line_bytes);
        pass.Draw(static_cast<uint32_t>(lines_.size()));
        stats_.draw_calls++;
    }
    draw_quads(pass, fx_batches_, vertices.fx_offset, vertices.fx_bytes, 0, pipes_.fx_alpha, pipes_.fx_add);
    pass.End();
}

// Screen quads (HUD) and UI geometry, over the display image.
void Renderer::draw_screen_pass(const wgpu::CommandEncoder& encoder, const FrameVertices& vertices)
{
    if (screen_batches_.empty() && ui_draws_.empty())
    {
        return;
    }
    wgpu::RenderPassEncoder pass = begin_color_pass(encoder, output_view_, false);
    draw_quads(pass, screen_batches_, vertices.screen_offset, vertices.screen_bytes,
               static_cast<uint32_t>(kUniformStride), pipes_.screen_alpha, pipes_.screen_add);
    draw_ui(pass);
    pass.End();
}

// Quad batches from vertex_buffer_[offset, offset + bytes), with the camera at camera_offset in
// camera_uniforms_.
void Renderer::draw_quads(const wgpu::RenderPassEncoder& pass, const std::vector<QuadBatch>& batches,
                          uint64_t offset, uint64_t bytes, uint32_t camera_offset,
                          const wgpu::RenderPipeline& alpha, const wgpu::RenderPipeline& additive)
{
    if (batches.empty())
    {
        return;
    }
    pass.SetBindGroup(0, camera_group_, 1, &camera_offset);
    pass.SetVertexBuffer(0, vertex_buffer_, offset, bytes);
    pass.SetIndexBuffer(quad_index_buffer_, wgpu::IndexFormat::Uint32);
    const wgpu::RenderPipeline* bound = nullptr;
    for (const QuadBatch& batch : batches)
    {
        const wgpu::RenderPipeline* pipeline = batch.blend == BlendMode::Additive ? &additive : &alpha;
        if (pipeline != bound)
        {
            pass.SetPipeline(*pipeline);
            bound = pipeline;
        }
        const GpuTexture& texture = texture_or_white(batch.texture);
        pass.SetBindGroup(1, batch.linear ? texture.linear_group : texture.nearest_group);
        pass.DrawIndexed(batch.quad_count * 6, 1, batch.first_quad * 6, 0, 0);
        stats_.draw_calls++;
    }
}

void Renderer::draw_ui(const wgpu::RenderPassEncoder& pass)
{
    if (ui_draws_.empty())
    {
        return;
    }
    pass.SetPipeline(pipes_.ui);
    for (size_t i = 0; i < ui_draws_.size(); ++i)
    {
        const UiDraw& draw = ui_draws_[i];
        const UiGeometry& geometry = ui_geometry_[draw.geometry];
        if (!geometry.vb)
        {
            continue;
        }
        const auto offset = static_cast<uint32_t>(i * kUniformStride);
        pass.SetBindGroup(0, ui_group_, 1, &offset);
        const GpuTexture& texture = texture_or_white(draw.texture);
        pass.SetBindGroup(1, ui_nearest_ ? texture.ui_nearest_group : texture.ui_group);
        // RmlUi works in render pixels (its dp ratio is the render scale)
        int left = 0;
        int top = 0;
        int right = output_width_;
        int bottom = output_height_;
        if (draw.clipped)
        {
            left = std::clamp(draw.scissor_x, 0, output_width_);
            top = std::clamp(draw.scissor_y, 0, output_height_);
            right = std::clamp(draw.scissor_x + draw.scissor_width, 0, output_width_);
            bottom = std::clamp(draw.scissor_y + draw.scissor_height, 0, output_height_);
        }
        if (right <= left || bottom <= top)
        {
            continue;
        }
        pass.SetScissorRect(static_cast<uint32_t>(left), static_cast<uint32_t>(top),
                            static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top));
        pass.SetVertexBuffer(0, geometry.vb);
        pass.SetIndexBuffer(geometry.ib, wgpu::IndexFormat::Uint32);
        pass.DrawIndexed(geometry.index_count);
        stats_.draw_calls++;
    }
}

// The letterboxed blit + overlay into the window's next texture (and into capture when a window capture
// was requested). Returns whether there is a window texture to present.
bool Renderer::present_window(const wgpu::CommandEncoder& encoder, WindowCapture& capture)
{
    if (surface_lost_)
    {
        recreate_surface();
    }
    if (!surface_)
    {
        return false; // (the browser presents on its own)
    }
    configure_surface();
    wgpu::SurfaceTexture surface_texture;
    surface_.GetCurrentTexture(&surface_texture);
    const auto status = surface_texture.status;
    if (status == wgpu::SurfaceGetCurrentTextureStatus::Outdated ||
        status == wgpu::SurfaceGetCurrentTextureStatus::Lost)
    {
        surface_width_ = 0; // reconfigure next frame
        surface_height_ = 0;
#ifdef __ANDROID__
        if (status == wgpu::SurfaceGetCurrentTextureStatus::Lost)
        {
            surface_lost_ = true; // a new native window
        }
#endif
        return false;
    }
    if (status != wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal &&
        status != wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal)
    {
        return false;
    }
    present(encoder, surface_texture.texture.CreateView(), surface_width_, surface_height_);
    if (!window_capture_path_.empty())
    {
        wgpu::TextureDescriptor texture_desc;
        texture_desc.size = {surface_width_, surface_height_, 1};
        texture_desc.format = surface_format_;
        texture_desc.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
        capture.texture = device_.CreateTexture(&texture_desc);
        capture.width = surface_width_;
        capture.height = surface_height_;
        present(encoder, capture.texture.CreateView(), capture.width, capture.height);
    }
    return true;
}

bool Renderer::write_screenshot(const std::string& path)
{
    std::vector<uint8_t> rgba;
    if (read_texture(output_, static_cast<uint32_t>(output_width_), static_cast<uint32_t>(output_height_),
                     rgba) &&
        write_png(path, output_width_, output_height_, rgba))
    {
        GAMIC_INFO("render", "screenshot written: %s", path.c_str());
        return true;
    }
    GAMIC_ERROR("render", "failed to write screenshot %s", path.c_str());
    return false;
}

// Writes the window capture requested for this frame (and forgets the request).
bool Renderer::write_window_capture(const WindowCapture& capture)
{
    std::string path;
    path.swap(window_capture_path_);
    std::vector<uint8_t> rgba;
    if (!capture.texture || !read_texture(capture.texture, capture.width, capture.height, rgba))
    {
        GAMIC_ERROR("render", "window capture %s failed (no window/swapchain this frame)", path.c_str());
        return false;
    }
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
    if (!write_png(path, static_cast<int>(capture.width), static_cast<int>(capture.height), rgba))
    {
        GAMIC_ERROR("render", "failed to write window capture %s", path.c_str());
        return false;
    }
    GAMIC_INFO("render", "window capture written: %s (%ux%u)", path.c_str(), capture.width, capture.height);
    return true;
}

} // namespace gamic
