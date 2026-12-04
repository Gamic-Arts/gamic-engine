// {"cmd":"observe"}: what the player sees, for agents. The entities in view (screen position in virtual
// px, distance, components), nearest first, and the visible UI elements an agent can read or click (id,
// text, rect). Saves guessing from pixels: "click #buy-0", "walk to crate_3 at (612, 340)".
#include "app/app.h"
#include "world/serialize.h"

#include <gamic/game.h>

#include <algorithm>
#include <cmath>

namespace gamic {
using nlohmann::json;

namespace {

// The view-projection of the first active camera, as render_frame picks it (without interpolation or the
// fly camera); with none, the default view from above and behind the origin. eye: the camera's position.
Mat4 camera_view_proj(World& world, float aspect, Vec3& eye)
{
    const GamicComponentId transform_id = component_id<GamicTransform>();
    const GamicComponentId camera_id = component_id<GamicCamera>();
    eye = {0, 8, 16};
    Mat4 view = mat4_look_at(eye, {0, 0, 0}, {0, 1, 0});
    Mat4 proj = mat4_perspective(deg_to_rad(60), aspect, 0.1f, 500.0f);
    const GamicComponentId camera_ids[] = {transform_id, camera_id};
    for (GamicEntity entity : world.query(camera_ids, 2))
    {
        const auto& camera = *static_cast<GamicCamera*>(world.get(entity, camera_id));
        if (!camera.active)
        {
            continue;
        }
        const auto& transform = *static_cast<GamicTransform*>(world.get(entity, transform_id));
        eye = transform.position;
        view = mat4_view_from_transform(transform.position, normalize(Quat(transform.rotation)));
        if (camera.ortho_height > 0)
        {
            const float half_height = camera.ortho_height * .5f;
            const float half_width = half_height * aspect;
            proj = mat4_ortho(-half_width, half_width, -half_height, half_height, camera.near_plane,
                              camera.far_plane);
        }
        else
        {
            proj =
                mat4_perspective(deg_to_rad(camera.fov_y_deg), aspect, camera.near_plane, camera.far_plane);
        }
        break;
    }
    return proj * view;
}

// A world point on a screen of size (virtual px); false behind the camera or off screen.
bool project(const Mat4& view_proj, Vec3 point, Vec2 size, Vec2& out)
{
    const float* matrix = view_proj.m;
    const float clip_x = matrix[0] * point.x + matrix[4] * point.y + matrix[8] * point.z + matrix[12];
    const float clip_y = matrix[1] * point.x + matrix[5] * point.y + matrix[9] * point.z + matrix[13];
    const float clip_w = matrix[3] * point.x + matrix[7] * point.y + matrix[11] * point.z + matrix[15];
    if (clip_w <= 1e-4f)
    {
        return false;
    }
    out = {(clip_x / clip_w * .5f + .5f) * size.x, (.5f - clip_y / clip_w * .5f) * size.y};
    return out.x >= 0 && out.y >= 0 && out.x <= size.x && out.y <= size.y;
}

} // namespace

json App::observe(int max_entities)
{
    const GamicComponentId transform_id = component_id<GamicTransform>();
    const GamicComponentId camera_id = component_id<GamicCamera>();
    const Vec2 size{static_cast<float>(renderer_.width()), static_cast<float>(renderer_.height())};
    Vec3 eye;
    const Mat4 view_proj = camera_view_proj(world_, size.x / size.y, eye);
    struct Seen
    {
        float distance;
        json entity;
    };
    std::vector<Seen> seen;
    for (GamicEntity entity : world_.entities())
    {
        const auto* transform = static_cast<GamicTransform*>(world_.get(entity, transform_id));
        Vec2 screen;
        if (!transform || world_.get(entity, camera_id) ||
            !project(view_proj, transform->position, size, screen))
        {
            continue;
        }
        json components = json::array();
        for (GamicComponentId id : world_.components_of(entity))
        {
            components.push_back(world_.type(id)->name);
        }
        const Vec3 pos = transform->position;
        const float distance = length(pos - eye);
        seen.push_back({distance,
                        {{"key", serializer_->entity_key(entity)},
                         {"screen", {std::lround(screen.x), std::lround(screen.y)}},
                         {"position", {pos.x, pos.y, pos.z}},
                         {"distance", std::round(distance * 10) / 10},
                         {"components", components}}});
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.distance < b.distance; });
    json entities = json::array();
    for (size_t i = 0; i < seen.size() && static_cast<int>(i) < max_entities; ++i)
    {
        entities.push_back(std::move(seen[i].entity));
    }
    return {{"tick", tick_},
            {"screen", {size.x, size.y}},
            {"camera", {eye.x, eye.y, eye.z}},
            {"entities", entities},
            {"in_view", seen.size()},
            {"ui", ui_.ready() ? ui_.visible_elements() : json::array()}};
}

} // namespace gamic
