// Render systems: interpolation, camera + light from components, meshes, sprites, overlays.
#include "app/app.h"

#include "core/log.h"

#include <gamic/game.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

namespace gamic {

void App::snapshot_transforms()
{
    const GamicComponentId transform_id = component_id<GamicTransform>();
    world_.each(transform_id, [&](GamicEntity entity, void* data)
    {
        uint32_t i = entity_index(entity);
        if (prev_transforms_.size() <= i)
        {
            prev_transforms_.resize(i + 1);
            prev_owner_.resize(i + 1, 0);
        }
        if (prev_owner_.size() <= i)
        {
            prev_owner_.resize(i + 1, 0);
        }
        prev_transforms_[i] = *static_cast<GamicTransform*>(data);
        prev_owner_[i] = entity;
    });
}

GamicTransform App::interpolated(GamicEntity entity, const GamicTransform& cur, float alpha) const
{
    uint32_t i = entity_index(entity);
    if (i >= prev_owner_.size() || prev_owner_[i] != entity || alpha >= 1.0f)
    {
        return cur;
    }
    const GamicTransform& previous = prev_transforms_[i];
    Vec3 a = previous.position;
    Vec3 b = cur.position;
    if (length(b - a) > 4.0f)
    {
        return cur; // teleport: don't smear
    }
    GamicTransform t;
    t.position = lerp(a, b, alpha);
    t.rotation = nlerp(previous.rotation, cur.rotation, alpha);
    t.scale = lerp(Vec3(previous.scale), Vec3(cur.scale), alpha);
    return t;
}

void App::update_fly_camera(float dt)
{
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const Quat rotation = quat_euler(fly_pitch_, fly_yaw_, 0);
    const Vec3 fwd = rotate(rotation, {0, 0, -1});
    const Vec3 right = rotate(rotation, {1, 0, 0});
    float speed = (keys[SDL_SCANCODE_LSHIFT] ? 30.0f : 10.0f) * dt;
    if (keys[SDL_SCANCODE_W])
    {
        fly_pos_ += fwd * speed;
    }
    if (keys[SDL_SCANCODE_S])
    {
        fly_pos_ -= fwd * speed;
    }
    if (keys[SDL_SCANCODE_D])
    {
        fly_pos_ += right * speed;
    }
    if (keys[SDL_SCANCODE_A])
    {
        fly_pos_ -= right * speed;
    }
    if (keys[SDL_SCANCODE_E])
    {
        fly_pos_.y += speed;
    }
    if (keys[SDL_SCANCODE_Q])
    {
        fly_pos_.y -= speed;
    }
}

bool App::render_frame(float alpha, const std::string& screenshot_path)
{
    FrameParams frame;
    setup_camera(frame, alpha);
    view_proj_ = frame.proj * frame.view; // world_to_screen (game_api.h)
    view_proj_set_ = true;
    find_light(frame);
    frame.time = static_cast<float>((static_cast<double>(tick_) - (1.0 - alpha)) * timestep_.step);
    renderer_.begin_frame(frame);
    apply_post_process();
    draw_meshes(alpha);
    draw_sprites(alpha);
    // Particles and trails: billboards face the camera (view matrix rows are its right/up axes).
    effects_.render(world_, renderer_, frame.camera_pos,
                    Vec3{frame.view.at(0, 0), frame.view.at(0, 1), frame.view.at(0, 2)},
                    Vec3{frame.view.at(1, 0), frame.view.at(1, 1), frame.view.at(1, 2)}, frame.time);
    sync_music(alpha);
    render_game(alpha, frame.time);
    if (physics_debug_)
    {
        physics_->debug_draw(world_,
                             [&](Vec3 a, Vec3 b, GamicColor color) { renderer_.debug_line(a, b, color); });
    }
    if (window_)
    {
        draw_selection_box();
        draw_engine_overlay();
        InspectorContext context = inspector_context();
        inspector_.build(context);
    }
    fonts_.flush();
    return renderer_.end_frame(screenshot_path);
}

void App::setup_camera(FrameParams& frame, float alpha)
{
    const GamicComponentId transform_id = component_id<GamicTransform>();
    const GamicComponentId camera_id = component_id<GamicCamera>();
    const float aspect = static_cast<float>(renderer_.width()) / static_cast<float>(renderer_.height());
    // The first active Camera with a Transform (lowest entity index).
    bool found = false;
    const GamicComponentId camera_ids[] = {transform_id, camera_id};
    for (GamicEntity entity : world_.query(camera_ids, 2))
    {
        const auto& camera = *static_cast<GamicCamera*>(world_.get(entity, camera_id));
        if (!camera.active)
        {
            continue;
        }
        GamicTransform transform =
            interpolated(entity, *static_cast<GamicTransform*>(world_.get(entity, transform_id)), alpha);
        Quat rotation = normalize(Quat(transform.rotation));
        frame.camera_pos = transform.position;
        frame.camera_forward = rotate(rotation, {0, 0, -1});
        frame.view = mat4_view_from_transform(transform.position, rotation);
        frame.fog_density = camera.fog_density;
        if (camera.ortho_height > 0)
        {
            const float half_height = camera.ortho_height * 0.5f;
            const float half_width = half_height * aspect;
            frame.proj = mat4_ortho(-half_width, half_width, -half_height, half_height, camera.near_plane,
                                    camera.far_plane);
        }
        else
        {
            frame.proj =
                mat4_perspective(deg_to_rad(camera.fov_y_deg), aspect, camera.near_plane, camera.far_plane);
        }
        last_cam_pos_ = transform.position;
        last_cam_rot_ = rotation;
        found = true;
        break;
    }
    if (!found)
    {
        // No camera: look at the origin from above and behind.
        frame.camera_pos = {0, 8, 16};
        frame.view = mat4_look_at(frame.camera_pos, {0, 0, 0}, {0, 1, 0});
        frame.proj = mat4_perspective(deg_to_rad(60), aspect, 0.1f, 500.0f);
        frame.camera_forward = normalize_or_zero(Vec3{0, -8, -16});
        last_cam_pos_ = frame.camera_pos;
        last_cam_rot_ = quat_euler(-0.46f, 0, 0);
    }
    if (fly_cam_)
    {
        Quat rotation = quat_euler(fly_pitch_, fly_yaw_, 0);
        frame.camera_pos = fly_pos_;
        frame.camera_forward = rotate(rotation, {0, 0, -1});
        frame.view = mat4_view_from_transform(fly_pos_, rotation);
        frame.proj = mat4_perspective(deg_to_rad(60), aspect, 0.1f, 1000.0f);
    }
}

void App::find_light(FrameParams& frame)
{
    // The first DirectionalLight (shadows only come from an explicit light).
    world_.each(component_id<GamicDirectionalLight>(), [&](GamicEntity, void* data)
    {
        if (frame.has_light)
        {
            return;
        }
        const auto& light = *static_cast<GamicDirectionalLight*>(data);
        frame.has_light = true;
        frame.light_dir = light.direction;
        frame.light_color = light.color;
        frame.light_intensity = light.intensity;
        frame.ambient = light.ambient;
        frame.shadow_extent = light.shadow_extent;
    });
}

void App::apply_post_process()
{
    // The first PostProcess component.
    bool found = false;
    world_.each(component_id<GamicPostProcess>(), [&](GamicEntity, void* data)
    {
        if (found)
        {
            return;
        }
        found = true;
        const auto& post = *static_cast<GamicPostProcess*>(data);
        PostSettings settings;
        settings.bloom_strength = post.bloom_strength;
        settings.bloom_threshold = post.bloom_threshold;
        settings.bloom_radius = post.bloom_radius;
        settings.output_srgb = post.output_srgb;
        settings.material = post.material.id;
        std::copy(std::begin(post.params), std::end(post.params), settings.params);
        renderer_.set_post(settings);
    });
}

void App::draw_meshes(float alpha)
{
    const GamicComponentId transform_id = component_id<GamicTransform>();
    const GamicComponentId mesh_id = component_id<GamicMeshRenderer>();
    const GamicComponentId attachment_id = component_id<GamicAttachment>();
    MeshFrame frame;
    frame.alpha = alpha;
    const double now = (static_cast<double>(tick_) + alpha) * timestep_.step;
    frame.spring_dt = springs_time_ < 0 ? 0.0f : static_cast<float>(std::max(0.0, now - springs_time_));
    springs_time_ = now;
    // Attachments draw after their targets, at the target joint's pose this frame: remember those poses.
    const GamicComponentId attachment_ids[] = {transform_id, mesh_id, attachment_id};
    const auto attached = world_.query(attachment_ids, 3);
    for (GamicEntity entity : attached)
    {
        frame.posed.try_emplace(static_cast<GamicAttachment*>(world_.get(entity, attachment_id))->target);
    }
    const GamicComponentId mesh_ids[] = {transform_id, mesh_id};
    for (GamicEntity entity : world_.query(mesh_ids, 2))
    {
        if (!world_.get(entity, attachment_id))
        {
            draw_mesh(entity, nullptr, frame);
        }
    }
    for (GamicEntity entity : attached)
    {
        draw_attachment(entity, frame);
    }
    prune_pose_caches();
}

void App::draw_mesh(GamicEntity entity, const Mat4* place, MeshFrame& frame)
{
    const auto& mesh =
        *static_cast<GamicMeshRenderer*>(world_.get(entity, component_id<GamicMeshRenderer>()));
    if (!mesh.visible || mesh.mesh.id == 0)
    {
        return;
    }
    const GamicTransform transform = interpolated(
        entity, *static_cast<GamicTransform*>(world_.get(entity, component_id<GamicTransform>())),
        frame.alpha);
    MeshDraw draw;
    draw.mesh = mesh.mesh.id;
    draw.model = place ? *place * mat4_trs({0, 0, 0}, Quat{}, transform.scale)
                       : mat4_trs(transform.position, normalize(Quat(transform.rotation)), transform.scale);
    draw.color = mesh.color;
    draw.texture = mesh.texture.id;
    draw.emissive = mesh.emissive;
    draw.cast_shadows = mesh.cast_shadows;
    draw.material = mesh.material.id;
    draw.order = mesh.order;
    std::copy(std::begin(mesh.params), std::end(mesh.params), draw.params);
    std::copy(std::begin(mesh.morph), std::end(mesh.morph), draw.morph);
    draw.joints = pose_mesh(entity, mesh, transform, frame);
    renderer_.draw_mesh(draw);
}

const std::vector<Mat4>* App::pose_mesh(GamicEntity entity, const GamicMeshRenderer& mesh,
                                        const GamicTransform& transform, MeshFrame& frame)
{
    const Skeleton* skeleton = assets_->skeleton(mesh.mesh.id);
    if (!skeleton)
    {
        return nullptr;
    }
    auto* animator = static_cast<GamicAnimator*>(world_.get(entity, component_id<GamicAnimator>()));
    const Skeleton* source = animator ? assets_->clip_source(mesh.mesh.id, animator->library.id) : skeleton;
    const AnimClip* clip = animator && animator->clip[0] ? source->clip(animator->clip) : nullptr;
    const float clip_time = animator ? animator->time : 0.0f;
    const Mat4 model = mat4_trs(transform.position, normalize(Quat(transform.rotation)), transform.scale);
    PoseFade fade;
    if (animator && animator->fading[0])
    {
        fade = {source->clip(animator->fading), animator->fading_time, animator->blend};
    }
    IkChain chains[4];
    PoseIk ik;
    ik.chains = chains;
    if (const auto* limbs = static_cast<GamicLimbIK*>(world_.get(entity, component_id<GamicLimbIK>())))
    {
        for (int chain = 0; chain < 4 && limbs->joint[chain][0]; ++chain)
        {
            chains[ik.count++] = {skeleton->joint(limbs->joint[chain]),
                                  {limbs->target[chain].x, limbs->target[chain].y, limbs->target[chain].z},
                                  {limbs->hint[chain].x, limbs->hint[chain].y, limbs->hint[chain].z},
                                  limbs->weight[chain]};
        }
        ik.animated = &animated_[entity]; // joint_position (game_api.h) reads it
    }
    auto posed = frame.posed.find(entity);
    std::vector<Mat4>* globals = posed != frame.posed.end() ? &posed->second.globals : nullptr;
    if (skeleton->has_springs)
    {
        evaluate_pose_springs(*skeleton, clip, clip_time,
                              SpringFrame{model, frame.spring_dt, &springs_[entity]}, frame.pose, globals,
                              fade, ik);
    }
    else
    {
        evaluate_pose(*skeleton, clip, clip_time, frame.pose, globals, fade, ik);
    }
    if (posed != frame.posed.end())
    {
        posed->second.model = model;
        posed->second.skeleton = skeleton;
    }
    return &frame.pose;
}

void App::draw_attachment(GamicEntity entity, MeshFrame& frame)
{
    const auto& attachment =
        *static_cast<GamicAttachment*>(world_.get(entity, component_id<GamicAttachment>()));
    auto posed = frame.posed.find(attachment.target);
    if (posed == frame.posed.end() || !posed->second.skeleton)
    {
        draw_mesh(entity, nullptr, frame); // the target wasn't drawn: the attachment's own Transform
        return;
    }
    const int joint = posed->second.skeleton->joint(attachment.joint);
    if (joint < 0 || joint >= static_cast<int>(posed->second.globals.size()))
    {
        draw_mesh(entity, nullptr, frame);
        return;
    }
    const Mat4 place = posed->second.model * posed->second.globals[joint] *
                       mat4_trs(attachment.offset, normalize(Quat(attachment.rotation)), {1, 1, 1});
    draw_mesh(entity, &place, frame);
}

void App::prune_pose_caches()
{
    // Destroyed entities leave their spring and IK state behind; sweep it once the maps grow.
    constexpr size_t kSweepSize = 64;
    if (springs_.size() > kSweepSize)
    {
        std::erase_if(springs_, [&](const auto& entry) { return !world_.alive(entry.first); });
    }
    if (animated_.size() > kSweepSize)
    {
        std::erase_if(animated_, [&](const auto& entry) { return !world_.alive(entry.first); });
    }
}

void App::draw_sprites(float alpha)
{
    const GamicComponentId transform_id = component_id<GamicTransform>();
    const GamicComponentId sprite_id = component_id<GamicSprite>();
    const GamicComponentId sprite_ids[] = {transform_id, sprite_id};
    for (GamicEntity entity : world_.query(sprite_ids, 2))
    {
        const auto& sprite = *static_cast<GamicSprite*>(world_.get(entity, sprite_id));
        GamicTransform transform =
            interpolated(entity, *static_cast<GamicTransform*>(world_.get(entity, transform_id)), alpha);
        renderer_.draw_sprite(
            mat4_trs(transform.position, normalize(Quat(transform.rotation)), transform.scale), sprite.size,
            sprite.color, sprite.texture.id, sprite.uv_min, sprite.uv_max, sprite.order);
    }
}

void App::sync_music(float alpha)
{
    // Keep the audible song aligned with the tick clock (interpolated to this frame).
    if (music_.playing())
    {
        music_.sync(music_.time(tick_, timestep_.step) - (1.0 - alpha) * timestep_.step, paused_);
    }
    else
    {
        music_.sync(0, true);
    }
}

void App::render_game(float alpha, float time)
{
    in_render_ = true;
    GamicRenderInfo info{tick_,    alpha,    renderer_.width(), renderer_.height(), timestep_.step, safe_[0],
                         safe_[1], safe_[2], safe_[3]};
    const GamicGameExports* exports = game_.exports();
    game_.guarded("render", [&] { exports->render(state_.data(), &api_, &info); });
    ui_.render(time);
    in_render_ = false;
}

void App::draw_selection_box()
{
    const GamicEntity selected = inspector_.selected();
    if (!inspector_.visible() || !world_.alive(selected))
    {
        return;
    }
    const auto* transform =
        static_cast<GamicTransform*>(world_.get(selected, component_id<GamicTransform>()));
    if (!transform)
    {
        return;
    }
    // The four vertical edges of a box around the entity, a little larger than its scale.
    const Vec3 center = transform->position;
    const Vec3 half = Vec3(transform->scale) * 0.55f;
    for (int i = 0; i < 4; ++i)
    {
        const float side_x = (i & 1) ? 1.f : -1.f;
        const float side_z = (i & 2) ? 1.f : -1.f;
        renderer_.debug_line(center + Vec3{half.x * side_x, -half.y, half.z * side_z},
                             center + Vec3{half.x * side_x, half.y, half.z * side_z}, rgba(1, 1, 0));
    }
}

InspectorContext App::inspector_context()
{
    InspectorContext context;
    context.world = &world_;
    context.serializer = serializer_.get();
    context.state_type = &state_type_;
    context.state = state_.data();
    context.tick = tick_;
    context.paused = &paused_;
    context.step_once = &step_once_;
    context.physics_debug = &physics_debug_;
    context.fps = fps_;
    const auto& stats = renderer_.last_stats();
    context.stats = std::to_string(stats.meshes) + " meshes, " + std::to_string(stats.sprites) +
                    " sprites, " + std::to_string(stats.draw_calls) + " draws, " +
                    std::to_string(physics_->body_count()) + " bodies";
    context.command = [this](const std::string& text)
    {
        queue_game_command(text);
    };
    context.commands_file = assets_dir_ + "/debug_commands.json";
    context.reset = [this]
    {
        init_game(seed_);
    };
    context.reload = [this]
    {
        std::string error;
        if (!reload_game(&error))
        {
            GAMIC_ERROR("host", "reload failed: %s", error.c_str());
        }
    };
    return context;
}

void App::draw_engine_overlay()
{
    std::vector<std::pair<std::string, GamicColor>> lines;
    if (game_.faulted())
    {
        lines.push_back(
            {"GAME CRASHED: " + game_.fault_message() + "  (fix + rebuild to reload)", rgba(1, 0.3f, 0.3f)});
    }
    if (paused_)
    {
        lines.push_back({"PAUSED  (P resume, . step)", rgba(1, 1, 0.4f)});
    }
    if (fly_cam_)
    {
        lines.push_back({"FLY CAMERA  (F2 exit, RMB look, WASD/QE move)", rgba(0.5f, 0.9f, 1)});
    }
    if (!args_.record.empty())
    {
        lines.push_back({"REC -> " + args_.record, rgba(1, 0.35f, 0.35f)});
    }
    if (!toast_.empty() && static_cast<double>(SDL_GetTicksNS()) * 1e-9 < toast_until_)
    {
        lines.push_back({toast_, rgba(1, 1, 0.4f)});
    }
    float y = static_cast<float>(renderer_.height()) - 24.0f;
    for (auto it = lines.rbegin(); it != lines.rend(); ++it, y -= 22.0f)
    {
        renderer_.draw_text({12, y}, 1.5f, it->second, it->first.c_str());
    }
}

bool App::joint_position(GamicEntity entity, const char* joint, Vec3& out)
{
    auto it = animated_.find(entity);
    const auto* mesh = static_cast<GamicMeshRenderer*>(world_.get(entity, component_id<GamicMeshRenderer>()));
    if (it == animated_.end() || !mesh)
    {
        return false;
    }
    const Skeleton* skeleton = assets_->skeleton(mesh->mesh.id);
    const int j = skeleton ? skeleton->joint(joint) : -1;
    if (j < 0 || j >= static_cast<int>(it->second.size()))
    {
        return false;
    }
    const Mat4& matrix = it->second[static_cast<size_t>(j)];
    out = {matrix.at(0, 3), matrix.at(1, 3), matrix.at(2, 3)};
    return true;
}

void App::set_graphics(const GamicGraphics& g)
{
    const GamicGraphics before = graphics();
    resolution_ = std::clamp(g.resolution > 0 ? g.resolution : 1.0f, 0.5f, 1.0f);
    renderer_.set_graphics(g.msaa, g.shadows);
    renderer_.set_scene_fraction(resolution_);
    fit_to_window();
    const GamicGraphics now = graphics();
    if (now.msaa != before.msaa || now.shadows != before.shadows ||
        std::fabs(now.resolution - before.resolution) > 1e-3f)
    {
        GAMIC_INFO("render", "graphics: msaa %dx, resolution %.2f, shadows %d", now.msaa, now.resolution,
                   now.shadows);
    }
}

GamicGraphics App::graphics() const
{
    return {renderer_.msaa(), resolution_, renderer_.shadow_quality()};
}

bool App::world_to_screen(Vec3 point, Vec2& out) const
{
    if (!view_proj_set_)
    {
        return false;
    }
    const Mat4& matrix = view_proj_;
    const float clip_x =
        matrix.at(0, 0) * point.x + matrix.at(0, 1) * point.y + matrix.at(0, 2) * point.z + matrix.at(0, 3);
    const float clip_y =
        matrix.at(1, 0) * point.x + matrix.at(1, 1) * point.y + matrix.at(1, 2) * point.z + matrix.at(1, 3);
    const float clip_w =
        matrix.at(3, 0) * point.x + matrix.at(3, 1) * point.y + matrix.at(3, 2) * point.z + matrix.at(3, 3);
    if (clip_w <= 1e-4f)
    {
        return false; // behind the camera
    }
    out = {(clip_x / clip_w * 0.5f + 0.5f) * static_cast<float>(renderer_.width()),
           (0.5f - clip_y / clip_w * 0.5f) * static_cast<float>(renderer_.height())};
    return true;
}

} // namespace gamic
