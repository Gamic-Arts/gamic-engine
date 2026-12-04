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
    const GamicComponentId kT = component_id<GamicTransform>();
    world_.each(kT, [&](GamicEntity e, void* data)
    {
        uint32_t i = entity_index(e);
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
        prev_owner_[i] = e;
    });
}

GamicTransform App::interpolated(GamicEntity e, const GamicTransform& cur, float alpha) const
{
    uint32_t i = entity_index(e);
    if (i >= prev_owner_.size() || prev_owner_[i] != e || alpha >= 1.0f)
    {
        return cur;
    }
    const GamicTransform& p = prev_transforms_[i];
    Vec3 a = p.position;
    Vec3 b = cur.position;
    if (length(b - a) > 4.0f)
    {
        return cur; // teleport: don't smear
    }
    GamicTransform t;
    t.position = lerp(a, b, alpha);
    t.rotation = nlerp(p.rotation, cur.rotation, alpha);
    t.scale = lerp(Vec3(p.scale), Vec3(cur.scale), alpha);
    return t;
}

void App::update_fly_camera(float dt)
{
    const bool* keys = SDL_GetKeyboardState(nullptr);
    Quat rot = quat_euler(fly_pitch_, fly_yaw_, 0);
    Vec3 fwd = rotate(rot, {0, 0, -1}), right = rotate(rot, {1, 0, 0});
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
    const GamicComponentId kT = component_id<GamicTransform>();
    const GamicComponentId kCam = component_id<GamicCamera>();
    const GamicComponentId kLight = component_id<GamicDirectionalLight>();
    const GamicComponentId kMesh = component_id<GamicMeshRenderer>();
    const GamicComponentId kSprite = component_id<GamicSprite>();
    const float aspect = static_cast<float>(renderer_.width()) / static_cast<float>(renderer_.height());

    FrameParams fp;
    // Camera: first active Camera with a Transform (lowest entity index).
    bool have_cam = false;
    const GamicComponentId cam_ids[] = {kT, kCam};
    for (GamicEntity e : world_.query(cam_ids, 2))
    {
        auto& cam = *static_cast<GamicCamera*>(world_.get(e, kCam));
        if (!cam.active)
        {
            continue;
        }
        GamicTransform t = interpolated(e, *static_cast<GamicTransform*>(world_.get(e, kT)), alpha);
        Quat rot = normalize(Quat(t.rotation));
        fp.camera_pos = t.position;
        fp.camera_forward = rotate(rot, {0, 0, -1});
        fp.view = mat4_view_from_transform(t.position, rot);
        fp.fog_density = cam.fog_density;
        if (cam.ortho_height > 0)
        {
            float hh = cam.ortho_height * 0.5f;
            float hw = hh * aspect;
            fp.proj = mat4_ortho(-hw, hw, -hh, hh, cam.near_plane, cam.far_plane);
        }
        else
        {
            fp.proj = mat4_perspective(deg_to_rad(cam.fov_y_deg), aspect, cam.near_plane, cam.far_plane);
        }
        last_cam_pos_ = t.position;
        last_cam_rot_ = rot;
        have_cam = true;
        break;
    }
    if (!have_cam)
    {
        fp.camera_pos = {0, 8, 16};
        fp.view = mat4_look_at(fp.camera_pos, {0, 0, 0}, {0, 1, 0});
        fp.proj = mat4_perspective(deg_to_rad(60), aspect, 0.1f, 500.0f);
        fp.camera_forward = normalize_or_zero(Vec3{0, -8, -16});
        last_cam_pos_ = fp.camera_pos;
        last_cam_rot_ = quat_euler(-0.46f, 0, 0);
    }
    if (fly_cam_)
    {
        Quat rot = quat_euler(fly_pitch_, fly_yaw_, 0);
        fp.camera_pos = fly_pos_;
        fp.camera_forward = rotate(rot, {0, 0, -1});
        fp.view = mat4_view_from_transform(fly_pos_, rot);
        fp.proj = mat4_perspective(deg_to_rad(60), aspect, 0.1f, 1000.0f);
    }

    view_proj_ = fp.proj * fp.view; // world_to_screen (game_api.h)
    view_proj_set_ = true;

    // Light: first DirectionalLight (shadows only come from an explicit light).
    world_.each(kLight, [&](GamicEntity, void* data)
    {
        if (fp.has_light)
        {
            return;
        }
        auto& l = *static_cast<GamicDirectionalLight*>(data);
        fp.has_light = true;
        fp.light_dir = l.direction;
        fp.light_color = l.color;
        fp.light_intensity = l.intensity;
        fp.ambient = l.ambient;
        fp.shadow_extent = l.shadow_extent;
    });

    fp.time = static_cast<float>((static_cast<double>(tick_) - (1.0 - alpha)) * timestep_.step);
    renderer_.begin_frame(fp);
    {
        bool found = false;
        world_.each(component_id<GamicPostProcess>(), [&](GamicEntity, void* data)
        {
            if (found)
            {
                return;
            }
            found = true;
            const auto& pp = *static_cast<GamicPostProcess*>(data);
            PostSettings ps;
            ps.bloom_strength = pp.bloom_strength;
            ps.bloom_threshold = pp.bloom_threshold;
            ps.bloom_radius = pp.bloom_radius;
            ps.output_srgb = pp.output_srgb;
            ps.material = pp.material.id;
            std::copy(std::begin(pp.params), std::end(pp.params), ps.params);
            renderer_.set_post(ps);
        });
    }
    const GamicComponentId mesh_ids[] = {kT, kMesh};
    const GamicComponentId kAnim = component_id<GamicAnimator>();
    const GamicComponentId kIk = component_id<GamicLimbIK>();
    std::vector<Mat4> pose;
    const double now = (static_cast<double>(tick_) + alpha) * timestep_.step;
    const float spring_dt = springs_time_ < 0 ? 0.0f : static_cast<float>(std::max(0.0, now - springs_time_));
    springs_time_ = now;
    // attachments draw after their targets, at the target joint's pose this frame
    const GamicComponentId kAttach = component_id<GamicAttachment>();
    const GamicComponentId attach_ids[] = {kT, kMesh, kAttach};
    const auto attached = world_.query(attach_ids, 3);
    struct Posed
    {
        Mat4 model;
        const Skeleton* sk;
        std::vector<Mat4> globals;
    };
    std::unordered_map<GamicEntity, Posed> posed;
    for (GamicEntity a : attached)
    {
        posed.try_emplace(static_cast<GamicAttachment*>(world_.get(a, kAttach))->target);
    }
    auto draw = [&](GamicEntity e, const Mat4* place)
    {
        auto& mr = *static_cast<GamicMeshRenderer*>(world_.get(e, kMesh));
        if (!mr.visible || mr.mesh.id == 0)
        {
            return;
        }
        GamicTransform t = interpolated(e, *static_cast<GamicTransform*>(world_.get(e, kT)), alpha);
        auto it = posed.find(e);
        std::vector<Mat4>* globals = it != posed.end() ? &it->second.globals : nullptr;
        const std::vector<Mat4>* joints = nullptr;
        if (const Skeleton* sk = assets_->skeleton(mr.mesh.id))
        {
            auto* an = static_cast<GamicAnimator*>(world_.get(e, kAnim));
            const Skeleton* src = an ? assets_->clip_source(mr.mesh.id, an->library.id) : sk;
            const AnimClip* clip = an && an->clip[0] ? src->clip(an->clip) : nullptr;
            const Mat4 model = mat4_trs(t.position, normalize(Quat(t.rotation)), t.scale);
            PoseFade fade;
            if (an && an->fading[0])
            {
                fade = {src->clip(an->fading), an->fading_time, an->blend};
            }
            IkChain chains[4];
            PoseIk ik;
            if (const auto* li = static_cast<GamicLimbIK*>(world_.get(e, kIk)))
            {
                for (int c = 0; c < 4 && li->joint[c][0]; ++c)
                {
                    chains[ik.count++] = {sk->joint(li->joint[c]),
                                          {li->target[c].x, li->target[c].y, li->target[c].z},
                                          {li->hint[c].x, li->hint[c].y, li->hint[c].z},
                                          li->weight[c]};
                }
            }
            ik.chains = chains;
            if (world_.get(e, kIk))
            {
                ik.animated = &animated_[e]; // joint_position (game_api.h) reads it
            }
            if (sk->has_springs)
            {
                evaluate_pose_springs(*sk, clip, an ? an->time : 0.0f,
                                      SpringFrame{model, spring_dt, &springs_[e]}, pose, globals, fade, ik);
            }
            else
            {
                evaluate_pose(*sk, clip, an ? an->time : 0.0f, pose, globals, fade, ik);
            }
            joints = &pose;
            if (it != posed.end())
            {
                it->second.model = model, it->second.sk = sk;
            }
        }
        MeshDraw d;
        d.mesh = mr.mesh.id;
        d.model = place ? *place * mat4_trs({0, 0, 0}, Quat{}, t.scale)
                        : mat4_trs(t.position, normalize(Quat(t.rotation)), t.scale);
        d.color = mr.color;
        d.texture = mr.texture.id;
        d.emissive = mr.emissive;
        d.cast_shadows = mr.cast_shadows;
        d.material = mr.material.id;
        d.order = mr.order;
        std::copy(std::begin(mr.params), std::end(mr.params), d.params);
        std::copy(std::begin(mr.morph), std::end(mr.morph), d.morph);
        d.joints = joints;
        renderer_.draw_mesh(d);
    };
    for (GamicEntity e : world_.query(mesh_ids, 2))
    {
        if (!world_.get(e, kAttach))
        {
            draw(e, nullptr);
        }
    }
    for (GamicEntity a : attached)
    {
        const auto& at = *static_cast<GamicAttachment*>(world_.get(a, kAttach));
        auto it = posed.find(at.target);
        if (it == posed.end() || !it->second.sk)
        {
            draw(a, nullptr);
            continue;
        } // target not drawn: own Transform
        const int j = it->second.sk->joint(at.joint);
        if (j < 0 || j >= static_cast<int>(it->second.globals.size()))
        {
            draw(a, nullptr);
            continue;
        }
        const Mat4 place = it->second.model * it->second.globals[j] *
                           mat4_trs(at.offset, normalize(Quat(at.rotation)), {1, 1, 1});
        draw(a, &place);
    }
    if (springs_.size() > 64)
    {
        std::erase_if(springs_,
                      [&](const auto& kv) { return !world_.alive(kv.first); }); // destroyed entities
    }
    if (animated_.size() > 64)
    {
        std::erase_if(animated_, [&](const auto& kv) { return !world_.alive(kv.first); });
    }
    const GamicComponentId sprite_ids[] = {kT, kSprite};
    for (GamicEntity e : world_.query(sprite_ids, 2))
    {
        auto& s = *static_cast<GamicSprite*>(world_.get(e, kSprite));
        GamicTransform t = interpolated(e, *static_cast<GamicTransform*>(world_.get(e, kT)), alpha);
        renderer_.draw_sprite(mat4_trs(t.position, normalize(Quat(t.rotation)), t.scale), s.size, s.color,
                              s.texture.id, s.uv_min, s.uv_max, s.order);
    }

    // Particles and trails: billboards face the camera (view matrix rows are its right/up axes).
    effects_.render(world_, renderer_, fp.camera_pos,
                    Vec3{fp.view.at(0, 0), fp.view.at(0, 1), fp.view.at(0, 2)},
                    Vec3{fp.view.at(1, 0), fp.view.at(1, 1), fp.view.at(1, 2)}, fp.time);

    // Keep the audible song aligned with the tick clock (interpolated to this frame).
    if (music_.playing())
    {
        music_.sync(music_.time(tick_, timestep_.step) - (1.0 - alpha) * timestep_.step, paused_);
    }
    else
    {
        music_.sync(0, true);
    }

    in_render_ = true;
    GamicRenderInfo ri{tick_,    alpha,    renderer_.width(), renderer_.height(), timestep_.step, safe_[0],
                       safe_[1], safe_[2], safe_[3]};
    const GamicGameExports* ex = game_.exports();
    game_.guarded("render", [&] { ex->render(state_.data(), &api_, &ri); });
    ui_.render(fp.time);
    in_render_ = false;

    if (physics_debug_)
    {
        physics_->debug_draw(world_, [&](Vec3 a, Vec3 b, GamicColor c) { renderer_.debug_line(a, b, c); });
    }
    if (window_)
    {
        GamicEntity sel = inspector_.selected();
        if (inspector_.visible() && world_.alive(sel))
        {
            if (auto* t = static_cast<GamicTransform*>(world_.get(sel, kT)))
            {
                Vec3 c = t->position, h = Vec3(t->scale) * 0.55f;
                for (int i = 0; i < 4; ++i)
                {
                    // axis-aligned highlight box
                    float sx = (i & 1) ? 1.f : -1.f;
                    float sz = (i & 2) ? 1.f : -1.f;
                    renderer_.debug_line(c + Vec3{h.x * sx, -h.y, h.z * sz},
                                         c + Vec3{h.x * sx, h.y, h.z * sz}, rgba(1, 1, 0));
                }
            }
        }
        draw_engine_overlay();
        InspectorContext ictx;
        ictx.world = &world_;
        ictx.serializer = serializer_.get();
        ictx.state_type = &state_type_;
        ictx.state = state_.data();
        ictx.tick = tick_;
        ictx.paused = &paused_;
        ictx.step_once = &step_once_;
        ictx.physics_debug = &physics_debug_;
        ictx.fps = fps_;
        const auto& st = renderer_.last_stats();
        ictx.stats = std::to_string(st.meshes) + " meshes, " + std::to_string(st.sprites) + " sprites, " +
                     std::to_string(st.draw_calls) + " draws, " + std::to_string(physics_->body_count()) +
                     " bodies";
        ictx.reset = [this]
        {
            init_game(seed_);
        };
        ictx.reload = [this]
        {
            std::string err;
            if (!reload_game(&err))
            {
                GAMIC_ERROR("host", "reload failed: %s", err.c_str());
            }
        };
        inspector_.build(ictx);
    }
    fonts_.flush();
    return renderer_.end_frame(screenshot_path);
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

} // namespace gamic

namespace gamic {
bool App::joint_position(GamicEntity e, const char* joint, Vec3& out)
{
    auto it = animated_.find(e);
    const auto* mr = static_cast<GamicMeshRenderer*>(world_.get(e, component_id<GamicMeshRenderer>()));
    if (it == animated_.end() || !mr)
    {
        return false;
    }
    const Skeleton* sk = assets_->skeleton(mr->mesh.id);
    const int j = sk ? sk->joint(joint) : -1;
    if (j < 0 || j >= static_cast<int>(it->second.size()))
    {
        return false;
    }
    const Mat4& m = it->second[static_cast<size_t>(j)];
    out = {m.at(0, 3), m.at(1, 3), m.at(2, 3)};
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

} // namespace gamic
