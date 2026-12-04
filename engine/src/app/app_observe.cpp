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

json App::observe(int max_entities)
{
    const GamicComponentId kT = component_id<GamicTransform>();
    const GamicComponentId kCam = component_id<GamicCamera>();
    const float w = static_cast<float>(renderer_.width());
    const float h = static_cast<float>(renderer_.height());
    Mat4 view = mat4_look_at({0, 8, 16}, {0, 0, 0}, {0, 1, 0}),
         proj = mat4_perspective(deg_to_rad(60), w / h, 0.1f, 500.0f);
    Vec3 eye{0, 8, 16};
    const GamicComponentId cam_ids[] = {kT, kCam};
    for (GamicEntity e : world_.query(cam_ids, 2))
    {
        // as render_frame: the first active camera
        auto& cam = *static_cast<GamicCamera*>(world_.get(e, kCam));
        if (!cam.active)
        {
            continue;
        }
        auto& t = *static_cast<GamicTransform*>(world_.get(e, kT));
        const Quat rot = normalize(Quat(t.rotation));
        eye = t.position;
        view = mat4_view_from_transform(t.position, rot);
        proj =
            cam.ortho_height > 0
                ? mat4_ortho(-cam.ortho_height * .5f * w / h, cam.ortho_height * .5f * w / h,
                             -cam.ortho_height * .5f, cam.ortho_height * .5f, cam.near_plane, cam.far_plane)
                : mat4_perspective(deg_to_rad(cam.fov_y_deg), w / h, cam.near_plane, cam.far_plane);
        break;
    }
    const Mat4 vp = proj * view;
    struct Seen
    {
        float dist;
        json j;
    };
    std::vector<Seen> seen;
    for (GamicEntity e : world_.entities())
    {
        auto* t = static_cast<GamicTransform*>(world_.get(e, kT));
        if (!t || world_.get(e, kCam))
        {
            continue;
        }
        const float* m = vp.m;
        const Vec3 p = t->position;
        const float cx = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
                    cy = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
                    cw = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        if (cw <= 1e-4f)
        {
            continue;
        }
        const float sx = (cx / cw * .5f + .5f) * w;
        const float sy = (.5f - cy / cw * .5f) * h;
        if (sx < 0 || sy < 0 || sx > w || sy > h)
        {
            continue;
        }
        json comps = json::array();
        for (GamicComponentId id : world_.components_of(e))
        {
            comps.push_back(world_.type(id)->name);
        }
        const float d = length(p - eye);
        seen.push_back({d,
                        {{"key", serializer_->entity_key(e)},
                         {"screen", {std::lround(sx), std::lround(sy)}},
                         {"position", {p.x, p.y, p.z}},
                         {"distance", std::round(d * 10) / 10},
                         {"components", comps}}});
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.dist < b.dist; });
    json ents = json::array();
    for (size_t i = 0; i < seen.size() && static_cast<int>(i) < max_entities; ++i)
    {
        ents.push_back(std::move(seen[i].j));
    }
    return {{"tick", tick_},
            {"screen", {w, h}},
            {"camera", {eye.x, eye.y, eye.z}},
            {"entities", ents},
            {"in_view", seen.size()},
            {"ui", ui_.ready() ? ui_.visible_elements() : json::array()}};
}

} // namespace gamic
