// "orbs" — 2D sandbox on the ECS: move the player square, collect bouncing orbs.
// Scene: assets/scenes/orbs.json. Hot reloaded; see CLAUDE.md "Hot reload rules".
#include <gamic/game.h>

#include <cstdio>

namespace {
using namespace gamic;

constexpr float kArenaHalfW = 16.0f;
constexpr float kArenaHalfH = 9.0f;
constexpr float kPlayerSize = 1.0f;
constexpr float kPlayerSpeed = 8.0f;
constexpr float kOrbSize = 0.6f;
constexpr int kOrbCount = 12;

const GamicActionId kLeft = action_id("move_left");
const GamicActionId kRight = action_id("move_right");
const GamicActionId kUp = action_id("move_up");
const GamicActionId kDown = action_id("move_down");

// ---- Game state (engine-owned, reflected => dumped, editable, migrated on reload) -------------
struct OrbsState {
    uint64_t tick = 0;
    int32_t score = 0;
    GamicEntity player = 0;
    GamicTexture orb_texture{};
    Rng rng;
};
GAMIC_REFLECT(OrbsState, GAMIC_F(OrbsState, tick), GAMIC_F(OrbsState, score), GAMIC_F_ENTITY(OrbsState, player),
             GAMIC_F(OrbsState, orb_texture), GAMIC_F_BYTES(OrbsState, rng))

// ---- Components -------------------------------------------------------------------------------
struct Orb {
    Vec2 velocity;
};
GAMIC_REFLECT(Orb, GAMIC_F(Orb, velocity))

void respawn_orb(OrbsState& s, Transform& t, Orb& o) {
    t.position = Vec3{s.rng.range(-kArenaHalfW + 1, kArenaHalfW - 1), s.rng.range(-kArenaHalfH + 1, kArenaHalfH - 1), 0};
    float angle = s.rng.range(0.0f, 2 * kPi), speed = s.rng.range(2.0f, 5.0f);
    o.velocity = Vec2{std::cos(angle), std::sin(angle)} * speed;
}

void game_init(void* mem, const GamicEngineAPI* api, const GamicInitInfo* info) {
    auto& s = *static_cast<OrbsState*>(mem);
    s.rng.seed(info->seed);
    api->load_scene(info->scene ? info->scene : "scenes/orbs.json");
    Ecs ecs{api};
    s.player = ecs.find("player");
    s.orb_texture = api->load_texture("textures/orb.png");
    for (int i = 0; i < kOrbCount; ++i) {
        GamicEntity e = ecs.create("orb");
        auto* t = ecs.add<Transform>(e);
        auto* o = ecs.add<Orb>(e);
        respawn_orb(s, *t, *o);
        auto* spr = ecs.add<Sprite>(e);
        spr->texture = s.orb_texture;
        spr->size = {kOrbSize, kOrbSize};
        spr->color = rgba(1.0f, 0.85f, 0.3f);
    }
    logf(api, GAMIC_LOG_INFO, "orbs init (seed %llu)", static_cast<unsigned long long>(info->seed));
}

void game_on_reload(void*, const GamicEngineAPI*) {}

void game_update(void* mem, const GamicEngineAPI* api, const GamicFrameInfo* frame) {
    auto& s = *static_cast<OrbsState*>(mem);
    Ecs ecs{api};
    const auto dt = static_cast<float>(frame->dt);

    Vec2 dir{};
    if (api->action_down(kLeft)) dir.x -= 1;
    if (api->action_down(kRight)) dir.x += 1;
    if (api->action_down(kUp)) dir.y += 1;
    if (api->action_down(kDown)) dir.y -= 1;

    Vec3 player_pos{};
    if (auto* pt = ecs.get<Transform>(s.player)) {
        Vec2 d = normalize_or_zero(dir) * (kPlayerSpeed * dt);
        pt->position.x = clampf(pt->position.x + d.x, -kArenaHalfW + kPlayerSize / 2, kArenaHalfW - kPlayerSize / 2);
        pt->position.y = clampf(pt->position.y + d.y, -kArenaHalfH + kPlayerSize / 2, kArenaHalfH - kPlayerSize / 2);
        player_pos = pt->position;
    }

    ecs.each<Transform, Orb>([&](GamicEntity, Transform& t, Orb& o) {
        t.position.x += o.velocity.x * dt;
        t.position.y += o.velocity.y * dt;
        const float lx = kArenaHalfW - kOrbSize / 2, ly = kArenaHalfH - kOrbSize / 2;
        if (t.position.x < -lx || t.position.x > lx) o.velocity.x = -o.velocity.x, t.position.x = clampf(t.position.x, -lx, lx);
        if (t.position.y < -ly || t.position.y > ly) o.velocity.y = -o.velocity.y, t.position.y = clampf(t.position.y, -ly, ly);
        Vec3 d = Vec3(t.position) - player_pos;
        float r = (kPlayerSize + kOrbSize) * 0.5f;
        if (d.x * d.x + d.y * d.y < r * r) {
            ++s.score;
            respawn_orb(s, t, o);
        }
    });
    s.tick = frame->tick + 1;
}

void game_render(const void* mem, const GamicEngineAPI* api, const GamicRenderInfo*) {
    const auto& s = *static_cast<const OrbsState*>(mem);
    api->set_clear_color(rgba(0.05f, 0.05f, 0.08f));
    char hud[128];
    std::snprintf(hud, sizeof(hud), "score %d   tick %llu", s.score, static_cast<unsigned long long>(s.tick));
    api->draw_text({12, 12}, 2.0f, kWhite, hud);
    api->draw_text({12, 40}, 1.25f, rgba(0.7f, 0.7f, 0.75f), "WASD / arrows to move");
}

const GamicTypeDesc* const kComponents[] = {&type_desc<Orb>()};

} // namespace

extern "C" GAMIC_GAME_EXPORT const GamicGameExports* gamic_get_game_exports(void) {
    static const GamicGameExports exports = {
        GAMIC_ENGINE_API_VERSION, "orbs", &type_desc<OrbsState>(), kComponents, 1,
        game_init, game_on_reload, game_update, game_render,
    };
    return &exports;
}
