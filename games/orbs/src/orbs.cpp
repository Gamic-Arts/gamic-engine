// "orbs" — 2D sandbox on the ECS: move the player square, collect bouncing orbs.
// Scene: assets/scenes/orbs.json. Hot reloaded; see CLAUDE.md "Hot reload rules".
#include <gamic/gamic.h>

using namespace gamic;

constexpr Vec2 kArenaHalfSize{16.0f, 9.0f};
constexpr float kPlayerSize = 1.0f;
constexpr float kPlayerSpeed = 8.0f;
constexpr float kOrbSize = 0.6f;
constexpr int kOrbCount = 12;

// Flies in a straight line and bounces off the arena edges.
struct Orb
{
    Vec2 velocity;
};
GAMIC_COMPONENT(Orb, velocity)

struct Orbs
{
    uint64_t tick = 0;
    int score = 0;
    Entity player;
    Rng rng;

    void init(Game& g)
    {
        rng.seed(g.seed());
        g.load_start_scene("scenes/orbs.json");
        player = g.find("player");
        for (int i = 0; i < kOrbCount; ++i)
        {
            spawn_orb(g);
        }
        g.log("orbs init (seed %llu)", static_cast<unsigned long long>(g.seed()));
    }

    void update(Game& g)
    {
        Vec3 player_pos = move_player(g);

        g.each<Transform, Orb>([&](Entity, Transform& t, Orb& orb)
        {
            t.position.x += orb.velocity.x * g.dt;
            t.position.y += orb.velocity.y * g.dt;
            bounce(t, orb);

            Vec3 offset = Vec3(t.position) - player_pos;
            float reach = (kPlayerSize + kOrbSize) / 2;
            if (offset.x * offset.x + offset.y * offset.y < reach * reach)
            {
                score++;
                place_randomly(t, orb);
            }
        });
        tick = g.tick + 1;
    }

    void render(View& v) const
    {
        v.clear(rgba(0.05f, 0.05f, 0.08f));
        v.text({12, 12}, format("score %d   tick %llu", score, static_cast<unsigned long long>(tick)), 2.0f);
        v.text({12, 40}, "WASD / arrows to move", 1.25f, rgba(0.7f, 0.7f, 0.75f));
    }

    // Moves the player with the "move" actions, kept inside the arena. Returns its position.
    Vec3 move_player(Game& g)
    {
        auto* t = g.get<Transform>(player);
        if (!t)
        {
            return {};
        }
        Vec2 step = g.input.axis("move") * (kPlayerSpeed * g.dt);
        Vec2 limit = kArenaHalfSize - Vec2{kPlayerSize, kPlayerSize} * 0.5f;
        t->position.x = clampf(t->position.x + step.x, -limit.x, limit.x);
        t->position.y = clampf(t->position.y + step.y, -limit.y, limit.y);
        return t->position;
    }

    void spawn_orb(Game& g)
    {
        Entity orb = g.create("orb");
        auto* sprite = g.add<Sprite>(orb);
        sprite->texture = g.texture("textures/orb.png");
        sprite->size = {kOrbSize, kOrbSize};
        sprite->color = rgba(1.0f, 0.85f, 0.3f);
        place_randomly(*g.add<Transform>(orb), *g.add<Orb>(orb));
    }

    void place_randomly(Transform& t, Orb& orb)
    {
        t.position = Vec3{rng.range(-kArenaHalfSize.x + 1, kArenaHalfSize.x - 1),
                          rng.range(-kArenaHalfSize.y + 1, kArenaHalfSize.y - 1), 0};
        float angle = rng.range(0.0f, 2 * kPi);
        float speed = rng.range(2.0f, 5.0f);
        orb.velocity = Vec2{std::cos(angle), std::sin(angle)} * speed;
    }

    static void bounce(Transform& t, Orb& orb)
    {
        Vec2 limit = kArenaHalfSize - Vec2{kOrbSize, kOrbSize} * 0.5f;
        if (t.position.x < -limit.x || t.position.x > limit.x)
        {
            orb.velocity.x = -orb.velocity.x;
            t.position.x = clampf(t.position.x, -limit.x, limit.x);
        }
        if (t.position.y < -limit.y || t.position.y > limit.y)
        {
            orb.velocity.y = -orb.velocity.y;
            t.position.y = clampf(t.position.y, -limit.y, limit.y);
        }
    }
};
GAMIC_STATE(Orbs, tick, score, player, rng)

GAMIC_GAME(Orbs, "orbs", Orb)
