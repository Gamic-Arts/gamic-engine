// Phase 1 sandbox game: move the player square, collect bouncing orbs.
//
// This file is hot-reloaded. Edit, rebuild the `game` target, and the running engine picks it up.
// Read the "Hot reload rules" in CLAUDE.md before changing GameState.
#include <engine/game.h>
#include <engine/game_api.h>

#include <nlohmann/json.hpp>

#include <cstring>
#include <new>
#include <type_traits>

namespace {
using vibe::Vec2;

// Bump whenever GameState's layout changes: the engine will re-init state instead of reusing it.
constexpr uint32_t kStateVersion = 1;

constexpr float kArenaHalfW = 16.0f;
constexpr float kArenaHalfH = 9.0f;
constexpr float kPlayerSize = 1.0f;
constexpr float kPlayerSpeed = 8.0f; // units / second
constexpr float kOrbSize = 0.6f;
constexpr int kMaxOrbs = 12;

namespace act {
constexpr VibeActionId kLeft = vibe::action_id("move_left");
constexpr VibeActionId kRight = vibe::action_id("move_right");
constexpr VibeActionId kUp = vibe::action_id("move_up");
constexpr VibeActionId kDown = vibe::action_id("move_down");
} // namespace act

struct Orb {
    Vec2 pos, prev, vel;
};

// Engine-owned memory. Must stay trivially copyable: no pointers into this dylib (string
// literals, function pointers, vtables), no STL containers.
struct GameState {
    uint64_t tick;
    vibe::Rng rng;
    Vec2 player, player_prev;
    int32_t score;
    Orb orbs[kMaxOrbs];
    VibeTexture tex_player, tex_orb;
};
static_assert(std::is_trivially_copyable_v<GameState>);

void load_assets(GameState& s, const VibeEngineAPI* api) {
    s.tex_player = api->load_texture("textures/player.png");
    s.tex_orb = api->load_texture("textures/orb.png");
}

void spawn_orb(GameState& s, Orb& o) {
    o.pos = {s.rng.range(-kArenaHalfW + 1, kArenaHalfW - 1), s.rng.range(-kArenaHalfH + 1, kArenaHalfH - 1)};
    float angle = s.rng.range(0.0f, 6.2831853f);
    float speed = s.rng.range(2.0f, 5.0f);
    o.vel = Vec2{std::cos(angle), std::sin(angle)} * speed;
    o.prev = o.pos;
}

void game_init(void* mem, const VibeEngineAPI* api, uint64_t seed) {
    auto& s = *new (mem) GameState{};
    s.rng.seed(seed);
    for (auto& o : s.orbs) spawn_orb(s, o);
    load_assets(s, api);
    vibe::logf(api, VIBE_LOG_INFO, "game init (seed %llu)", static_cast<unsigned long long>(seed));
}

void game_on_reload(void* mem, const VibeEngineAPI* api) {
    auto& s = *static_cast<GameState*>(mem);
    load_assets(s, api);
}

void game_update(void* mem, const VibeEngineAPI* api, const VibeFrameInfo* frame) {
    auto& s = *static_cast<GameState*>(mem);
    const auto dt = static_cast<float>(frame->dt);

    Vec2 dir{};
    if (api->action_down(act::kLeft)) dir.x -= 1;
    if (api->action_down(act::kRight)) dir.x += 1;
    if (api->action_down(act::kUp)) dir.y += 1;
    if (api->action_down(act::kDown)) dir.y -= 1;

    s.player_prev = s.player;
    s.player += vibe::normalize_or_zero(dir) * (kPlayerSpeed * dt);
    s.player.x = vibe::clampf(s.player.x, -kArenaHalfW + kPlayerSize / 2, kArenaHalfW - kPlayerSize / 2);
    s.player.y = vibe::clampf(s.player.y, -kArenaHalfH + kPlayerSize / 2, kArenaHalfH - kPlayerSize / 2);

    for (auto& o : s.orbs) {
        o.prev = o.pos;
        o.pos += o.vel * dt;
        const float lx = kArenaHalfW - kOrbSize / 2, ly = kArenaHalfH - kOrbSize / 2;
        if (o.pos.x < -lx || o.pos.x > lx) o.vel.x = -o.vel.x, o.pos.x = vibe::clampf(o.pos.x, -lx, lx);
        if (o.pos.y < -ly || o.pos.y > ly) o.vel.y = -o.vel.y, o.pos.y = vibe::clampf(o.pos.y, -ly, ly);

        Vec2 d = o.pos - s.player;
        float r = (kPlayerSize + kOrbSize) * 0.5f;
        if (vibe::dot(d, d) < r * r) {
            ++s.score;
            spawn_orb(s, o);
        }
    }
    s.tick = frame->tick + 1;
}

void game_render(const void* mem, const VibeEngineAPI* api, const VibeRenderInfo* info) {
    const auto& s = *static_cast<const GameState*>(mem);
    const float a = info->alpha;

    VibeCamera2D cam{{0, 0}, kArenaHalfH * 2 + 2};
    api->set_camera(&cam);
    api->set_clear_color(vibe::rgba(0.05f, 0.05f, 0.08f));

    // Checkerboard floor.
    for (int y = static_cast<int>(-kArenaHalfH); y < static_cast<int>(kArenaHalfH); ++y) {
        for (int x = static_cast<int>(-kArenaHalfW); x < static_cast<int>(kArenaHalfW); ++x) {
            VibeSprite tile{};
            tile.position = {static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
            tile.size = {1, 1};
            float shade = ((x + y) & 1) ? 0.16f : 0.13f;
            tile.color = vibe::rgba(shade, shade, shade + 0.03f);
            api->draw_sprite(&tile);
        }
    }

    for (const auto& o : s.orbs) {
        VibeSprite spr{};
        spr.position = vibe::lerp(o.prev, o.pos, a);
        spr.size = {kOrbSize, kOrbSize};
        spr.color = vibe::rgba(1.0f, 0.85f, 0.3f);
        spr.texture = s.tex_orb;
        api->draw_sprite(&spr);
    }

    VibeSprite player{};
    player.position = vibe::lerp(s.player_prev, s.player, a);
    player.size = {kPlayerSize, kPlayerSize};
    player.color = vibe::kWhite;
    player.texture = s.tex_player;
    api->draw_sprite(&player);

    char hud[128];
    std::snprintf(hud, sizeof(hud), "score %d   tick %llu", s.score, static_cast<unsigned long long>(s.tick));
    api->draw_text({12, 12}, 2.0f, vibe::kWhite, hud);
    api->draw_text({12, 40}, 1.25f, vibe::rgba(0.7f, 0.7f, 0.75f), "WASD / arrows to move");
}

size_t game_dump_state(const void* mem, char* out, size_t cap) {
    const auto& s = *static_cast<const GameState*>(mem);
    nlohmann::json j;
    j["tick"] = s.tick;
    j["score"] = s.score;
    j["player"] = {{"x", s.player.x}, {"y", s.player.y}};
    auto& orbs = j["orbs"] = nlohmann::json::array();
    for (const auto& o : s.orbs) orbs.push_back({{"x", o.pos.x}, {"y", o.pos.y}});
    std::string text = j.dump();
    if (text.size() < cap) std::memcpy(out, text.c_str(), text.size() + 1);
    return text.size();
}

const VibeGameExports kExports = {
    VIBE_ENGINE_API_VERSION, kStateVersion, sizeof(GameState),
    game_init, game_on_reload, game_update, game_render, game_dump_state,
};

} // namespace

extern "C" VIBE_GAME_EXPORT const VibeGameExports* vibe_get_game_exports(void) { return &kExports; }
