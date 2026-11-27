// "arena" — 3D sandbox: a Jolt character runs, jumps and collects gems in a lit, shadowed arena
// with stacked physics crates and a sensor jump pad. Scene: assets/scenes/arena.json.
// Hot reloaded; see CLAUDE.md "Hot reload rules".
#include <engine/game.h>
#include <engine/ui.h>

#include <cstdio>

namespace {
using namespace vibe;

const VibeActionId kForward = action_id("move_up");
const VibeActionId kBack = action_id("move_down");
const VibeActionId kLeft = action_id("move_left");
const VibeActionId kRight = action_id("move_right");
const VibeActionId kTurnLeft = action_id("turn_left");
const VibeActionId kTurnRight = action_id("turn_right");
const VibeActionId kJump = action_id("jump");

// ---- Game state -------------------------------------------------------------------------------
struct ArenaState {
    uint64_t tick = 0;
    int32_t score = 0;
    int32_t jumps = 0;
    int32_t pad_launches = 0;
    int32_t respawns = 0;
    int32_t gem_goal = 10;
    VibeEntity player = 0;
    VibeEntity camera = 0;
    float cam_yaw = 0.0f; // radians; 0 = looking toward -Z
    float cam_distance = 7.0f;
    float cam_height = 3.5f;
    Vec3 spawn_point;
    VibeSound snd_pickup{};
    VibeSound snd_jump{};
    VibeSound snd_pad{};
    Rng rng;
};
VIBE_REFLECT(ArenaState, VIBE_F(ArenaState, tick), VIBE_F(ArenaState, score), VIBE_F(ArenaState, jumps),
             VIBE_F(ArenaState, pad_launches), VIBE_F(ArenaState, respawns), VIBE_F(ArenaState, gem_goal),
             VIBE_F_ENTITY(ArenaState, player), VIBE_F_ENTITY(ArenaState, camera),
             VIBE_F(ArenaState, cam_yaw), VIBE_F(ArenaState, cam_distance), VIBE_F(ArenaState, cam_height),
             VIBE_F(ArenaState, spawn_point), VIBE_F(ArenaState, snd_pickup), VIBE_F(ArenaState, snd_jump),
             VIBE_F(ArenaState, snd_pad), VIBE_F_BYTES(ArenaState, rng))

// ---- Components (usable from scene JSON) ------------------------------------------------------
struct Player {
    float move_speed = 6.0f;
    float jump_speed = 7.0f;
    float turn_speed = 2.5f; // rad/s
    float facing = 0.0f;     // radians, model yaw
};
VIBE_REFLECT(Player, VIBE_F(Player, move_speed), VIBE_F(Player, jump_speed), VIBE_F(Player, turn_speed),
             VIBE_F(Player, facing))

struct Collectible {
    int32_t value = 1;
    float spin_speed = 2.0f;
    float bob_height = 0.25f;
    float radius = 1.0f; // pickup distance
    Vec3 base;           // rest position (set from Transform on first update if zero)
    bool initialized = false;
};
VIBE_REFLECT(Collectible, VIBE_F(Collectible, value), VIBE_F(Collectible, spin_speed), VIBE_F(Collectible, bob_height),
             VIBE_F(Collectible, radius), VIBE_F(Collectible, base), VIBE_F(Collectible, initialized))

// Put on an entity with a sensor RigidBody: launches the player upward on contact.
struct JumpPad {
    float strength = 12.0f;
};
VIBE_REFLECT(JumpPad, VIBE_F(JumpPad, strength))

void load_assets(ArenaState& s, const VibeEngineAPI* api) {
    s.snd_pickup = api->load_sound("sounds/pickup.wav");
    s.snd_jump = api->load_sound("sounds/jump.wav");
    s.snd_pad = api->load_sound("sounds/pad.wav");
}

// ---- HUD: one layout function used for both input (update) and drawing (render) ----------------
enum class HudAction { None, Respawn };

HudAction hud(const ui::Ui& u, const ArenaState& s, bool airborne) {
    using namespace ui;
    char buf[96];
    // Stats panel (top-left)
    Rect stats = u.anchor(Anchor::TopLeft, {300, 104});
    u.panel(stats);
    auto col = u.column(stats, 8);
    std::snprintf(buf, sizeof(buf), "Gems  %d / %d", s.score, s.gem_goal);
    u.label_in(col.next(18), buf, Align::Left, 2.0f);
    u.progress(col.next(10), static_cast<float>(s.score) / static_cast<float>(std::max(1, s.gem_goal)));
    std::snprintf(buf, sizeof(buf), "jumps %d   pads %d   respawns %d", s.jumps, s.pad_launches, s.respawns);
    u.label_in(col.next(14), buf, Align::Left, 1.25f, &u.style().muted);
    if (airborne) u.label_in(col.next(14), "airborne", Align::Left, 1.25f, &u.style().accent);

    // Controls help (top-right)
    Rect help = u.anchor(Anchor::TopRight, {250, 64});
    u.panel(help);
    auto hc = u.column(help, 4);
    u.label_in(hc.next(18), "WASD move   Q/E turn", Align::Left, 1.25f, &u.style().muted);
    u.label_in(hc.next(18), "Space jump   F1 inspector", Align::Left, 1.25f, &u.style().muted);

    // Goal banner
    if (s.score >= s.gem_goal) {
        Rect banner = u.anchor(Anchor::TopCenter, {420, 48}, {0, 140});
        u.panel(banner);
        u.label_in(banner, "All gems collected!", Align::Center, 2.4f, &u.style().accent);
    }

    // Respawn button (bottom-right)
    if (u.button(u.anchor(Anchor::BottomRight, {170, 44}), "Respawn")) return HudAction::Respawn;
    return HudAction::None;
}

void game_init(void* mem, const VibeEngineAPI* api, const VibeInitInfo* info) {
    auto& s = *static_cast<ArenaState*>(mem);
    s.rng.seed(info->seed);
    load_assets(s, api);
    if (!api->load_scene(info->scene ? info->scene : "scenes/arena.json")) return;
    Ecs ecs{api};
    s.player = ecs.find("player");
    s.camera = ecs.find("camera");
    if (auto* t = ecs.get<Transform>(s.player)) s.spawn_point = t->position;
    if (!s.player) logf(api, VIBE_LOG_ERROR, "scene has no entity named \"player\"");
}

void game_on_reload(void* mem, const VibeEngineAPI* api) { load_assets(*static_cast<ArenaState*>(mem), api); }

void respawn_collectible(ArenaState& s, Collectible& c) {
    c.base = Vec3{s.rng.range(-14.0f, 14.0f), 1.0f, s.rng.range(-14.0f, 14.0f)};
}

void game_update(void* mem, const VibeEngineAPI* api, const VibeFrameInfo* frame) {
    auto& s = *static_cast<ArenaState*>(mem);
    Ecs ecs{api};
    const auto dt = static_cast<float>(frame->dt);
    const auto time = static_cast<float>(frame->time);
    s.tick = frame->tick + 1;

    auto* pt = ecs.get<Transform>(s.player);
    auto* cc = ecs.get<CharacterController>(s.player);
    auto* pl = ecs.get<Player>(s.player);
    if (!pt || !cc || !pl) return;

    if (hud(ui::Ui{api, frame->width, frame->height, ui::Ui::Mode::Input}, s, !cc->on_ground) == HudAction::Respawn) {
        pt->position = s.spawn_point;
        cc->velocity = {0, 0, 0};
        ++s.respawns;
    }

    // Camera-relative movement.
    float turn = (api->action_down(kTurnLeft) ? 1.0f : 0.0f) - (api->action_down(kTurnRight) ? 1.0f : 0.0f);
    s.cam_yaw += turn * pl->turn_speed * dt;
    Vec3 fwd{-std::sin(s.cam_yaw), 0, -std::cos(s.cam_yaw)};
    Vec3 right{std::cos(s.cam_yaw), 0, -std::sin(s.cam_yaw)};
    Vec3 input = fwd * ((api->action_down(kForward) ? 1.0f : 0.0f) - (api->action_down(kBack) ? 1.0f : 0.0f)) +
                 right * ((api->action_down(kRight) ? 1.0f : 0.0f) - (api->action_down(kLeft) ? 1.0f : 0.0f));
    Vec3 move = normalize_or_zero(input) * pl->move_speed;
    cc->velocity.x = move.x;
    cc->velocity.z = move.z;
    if (dot(move, move) > 0.01f) pl->facing = std::atan2(-move.x, -move.z);
    pt->rotation = quat_axis_angle({0, 1, 0}, pl->facing);

    if (api->action_pressed(kJump) && cc->on_ground) {
        cc->velocity.y = pl->jump_speed;
        ++s.jumps;
        api->play_sound(s.snd_jump, 0.6f);
    }

    // Jump pads: contacts that began last tick between the player and a JumpPad sensor.
    VibeContact contacts[64];
    uint32_t n = api->contacts(contacts, 64);
    for (uint32_t i = 0; i < n && i < 64; ++i) {
        VibeEntity other = contacts[i].a == s.player ? contacts[i].b : contacts[i].b == s.player ? contacts[i].a : 0;
        if (auto* pad = other ? ecs.get<JumpPad>(other) : nullptr) {
            cc->velocity.y = pad->strength;
            ++s.pad_launches;
            api->play_sound(s.snd_pad, 0.8f);
        }
    }

    // Fell off the world: back to spawn.
    if (pt->position.y < -20.0f) {
        pt->position = s.spawn_point;
        cc->velocity = {0, 0, 0};
    }

    // Collectibles spin, bob, and get picked up.
    Vec3 ppos = pt->position;
    ecs.each<Transform, Collectible>([&](VibeEntity, Transform& t, Collectible& c) {
        if (!c.initialized) c.base = t.position, c.initialized = true;
        t.position = Vec3(c.base) + Vec3{0, std::sin(time * 2.0f + c.base.x) * c.bob_height, 0};
        t.rotation = quat_axis_angle({0, 1, 0}, time * c.spin_speed);
        if (length(Vec3(t.position) - ppos) < c.radius + 0.4f) {
            s.score += c.value;
            api->play_sound(s.snd_pickup, 0.7f);
            respawn_collectible(s, c);
            t.position = c.base;
        }
    });

    // Follow camera.
    if (auto* ct = ecs.get<Transform>(s.camera)) {
        Vec3 target = ppos + Vec3{0, 1.0f, 0};
        ct->position = ppos - fwd * s.cam_distance + Vec3{0, s.cam_height, 0};
        float pitch = -std::atan2(s.cam_height - 1.0f, s.cam_distance);
        ct->rotation = quat_euler(pitch, s.cam_yaw, 0);
        (void)target;
    }
}

void game_render(const void* mem, const VibeEngineAPI* api, const VibeRenderInfo* info) {
    const auto& s = *static_cast<const ArenaState*>(mem);
    Ecs ecs{api};
    api->set_clear_color(rgba(0.55f, 0.7f, 0.85f));
    const auto* cc = ecs.get<CharacterController>(s.player);
    hud(ui::Ui{api, info->width, info->height, ui::Ui::Mode::Draw}, s, cc && !cc->on_ground);
}

const VibeTypeDesc* const kComponents[] = {&type_desc<Player>(), &type_desc<Collectible>(), &type_desc<JumpPad>()};

} // namespace

extern "C" VIBE_GAME_EXPORT const VibeGameExports* vibe_get_game_exports(void) {
    static const VibeGameExports exports = {
        VIBE_ENGINE_API_VERSION, "arena", &type_desc<ArenaState>(), kComponents, 3,
        game_init, game_on_reload, game_update, game_render,
    };
    return &exports;
}
