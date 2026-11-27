// "testbed" — minimal 3D game that exercises engine features for the engine's own tests:
// rigid bodies, a character controller, sensor contacts, raycasts, skinned animation, the UI layer
// and sound. Not a real game; see the arena repo for one. Scene: assets/scenes/testbed.json.
#include <gamic/game.h>
#include <gamic/ui.h>

#include <cstdio>

namespace {
using namespace gamic;

const GamicActionId kForward = action_id("move_up");
const GamicActionId kBack = action_id("move_down");
const GamicActionId kLeft = action_id("move_left");
const GamicActionId kRight = action_id("move_right");
const GamicActionId kJump = action_id("jump");

struct TestbedState {
    uint64_t tick = 0;
    int32_t clicks = 0;      // UI button presses
    int32_t jumps = 0;
    int32_t sensor_hits = 0; // contacts begun between the walker and any Counter sensor
    float probe_distance = -1.0f; // raycast from the walker straight down (-1 = no hit)
    GamicEntity walker = 0;
    GamicSound snd_jump{};
};
GAMIC_REFLECT(TestbedState, GAMIC_F(TestbedState, tick), GAMIC_F(TestbedState, clicks), GAMIC_F(TestbedState, jumps),
              GAMIC_F(TestbedState, sensor_hits), GAMIC_F(TestbedState, probe_distance),
              GAMIC_F_ENTITY(TestbedState, walker), GAMIC_F(TestbedState, snd_jump))

// Moves a CharacterController along world X/Z from the move_* actions; jumps on "jump".
struct Walker {
    float move_speed = 4.0f;
    float jump_speed = 7.0f;
};
GAMIC_REFLECT(Walker, GAMIC_F(Walker, move_speed), GAMIC_F(Walker, jump_speed))

// Put on a sensor RigidBody: counts contacts that begin with the walker.
struct Counter {
    int32_t hits = 0;
};
GAMIC_REFLECT(Counter, GAMIC_F(Counter, hits))

// One layout for input (update) and drawing (render).
bool hud(const ui::Ui& u, const TestbedState& s) {
    using namespace ui;
    char buf[96];
    Rect stats = u.anchor(Anchor::TopLeft, {320, 56});
    u.panel(stats);
    auto col = u.column(stats, 8);
    std::snprintf(buf, sizeof(buf), "testbed  clicks %d  jumps %d", s.clicks, s.jumps);
    u.label_in(col.next(16), buf, Align::Left, 1.5f);
    std::snprintf(buf, sizeof(buf), "sensor hits %d  probe %.2f", s.sensor_hits, static_cast<double>(s.probe_distance));
    u.label_in(col.next(14), buf, Align::Left, 1.25f, &u.style().muted);
    return u.button(u.anchor(Anchor::BottomRight, {170, 44}), "Click");
}

void game_init(void* mem, const GamicEngineAPI* api, const GamicInitInfo* info) {
    auto& s = *static_cast<TestbedState*>(mem);
    s.snd_jump = api->load_sound("sounds/jump.wav");
    if (!api->load_scene(info->scene ? info->scene : "scenes/testbed.json")) return;
    s.walker = Ecs{api}.find("walker"); // optional: animation scenes have none
}

void game_on_reload(void* mem, const GamicEngineAPI* api) {
    static_cast<TestbedState*>(mem)->snd_jump = api->load_sound("sounds/jump.wav");
}

void game_update(void* mem, const GamicEngineAPI* api, const GamicFrameInfo* frame) {
    auto& s = *static_cast<TestbedState*>(mem);
    Ecs ecs{api};
    s.tick = frame->tick + 1;
    if (hud(ui::Ui{api, frame->width, frame->height, ui::Ui::Mode::Input}, s)) ++s.clicks;

    auto* t = ecs.get<Transform>(s.walker);
    auto* cc = ecs.get<CharacterController>(s.walker);
    auto* w = ecs.get<Walker>(s.walker);
    if (!t || !cc || !w) return;

    auto axis = [&](GamicActionId pos, GamicActionId neg) {
        return (api->action_down(pos) ? 1.0f : 0.0f) - (api->action_down(neg) ? 1.0f : 0.0f);
    };
    Vec3 move = normalize_or_zero(Vec3{axis(kRight, kLeft), 0, axis(kBack, kForward)}) * w->move_speed;
    cc->velocity.x = move.x;
    cc->velocity.z = move.z;
    if (api->action_pressed(kJump) && cc->on_ground) {
        cc->velocity.y = w->jump_speed;
        ++s.jumps;
        api->play_sound(s.snd_jump, 0.6f);
    }

    GamicContact contacts[64];
    uint32_t n = api->contacts(contacts, 64);
    for (uint32_t i = 0; i < n && i < 64; ++i) {
        GamicEntity other = contacts[i].a == s.walker ? contacts[i].b : contacts[i].b == s.walker ? contacts[i].a : 0;
        if (auto* c = other ? ecs.get<Counter>(other) : nullptr) {
            ++c->hits;
            ++s.sensor_hits;
        }
    }

    // Start below the capsule so the ray doesn't hit the walker itself.
    GamicRayHit hit{};
    Vec3 origin = Vec3(t->position) - Vec3{0, cc->half_height + cc->radius + 0.05f, 0};
    s.probe_distance = api->raycast(origin, {0, -1, 0}, 50.0f, &hit) ? hit.distance : -1.0f;
}

void game_render(const void* mem, const GamicEngineAPI* api, const GamicRenderInfo* info) {
    const auto& s = *static_cast<const TestbedState*>(mem);
    api->set_clear_color(rgba(0.5f, 0.62f, 0.75f));
    hud(ui::Ui{api, info->width, info->height, ui::Ui::Mode::Draw}, s);
}

const GamicTypeDesc* const kComponents[] = {&type_desc<Walker>(), &type_desc<Counter>()};

} // namespace

extern "C" GAMIC_GAME_EXPORT const GamicGameExports* gamic_get_game_exports(void) {
    static const GamicGameExports exports = {
        GAMIC_ENGINE_API_VERSION, "testbed", &type_desc<TestbedState>(), kComponents, 2,
        game_init, game_on_reload, game_update, game_render,
    };
    return &exports;
}
