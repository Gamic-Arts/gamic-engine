// "testbed" — minimal 3D game that exercises engine features for the engine's own tests:
// rigid bodies, a character controller, sensor contacts, raycasts, skinned animation, the UI layer
// and sound. Not a real game; see the arena repo for one. Scene: assets/scenes/testbed.json.
#include <gamic/gamic.h>

using namespace gamic;

// Walks a CharacterController with the "move" actions and jumps on "jump".
struct Walker {
    float move_speed = 4.0f;
    float jump_speed = 7.0f;
};
GAMIC_COMPONENT(Walker, move_speed, jump_speed)

// Put on a sensor RigidBody: counts how often a walker enters it.
struct Counter {
    int hits = 0;
};
GAMIC_COMPONENT(Counter, hits)

struct Testbed {
    int clicks = 0;               // presses of the UI button
    int jumps = 0;
    int sensor_hits = 0;          // walker entered any Counter sensor
    float probe_distance = -1.0f; // distance from the walker's feet to the ground (-1 = nothing below)

    void init(Game& g) { g.load_start_scene("scenes/testbed.json"); }

    void update(Game& g) {
        if (hud(g.ui())) clicks++;

        g.each<Walker, CharacterController, Transform>(
            [&](Entity walker, Walker& w, CharacterController& cc, Transform& t) {
                Vec2 move = g.input.axis("move") * w.move_speed;
                cc.velocity.x = move.x;
                cc.velocity.z = -move.y; // "up" walks forward, which is -Z

                if (g.input.pressed("jump") && cc.on_ground) {
                    cc.velocity.y = w.jump_speed;
                    jumps++;
                    g.play_sound("sounds/jump.wav", 0.6f);
                }

                for (Entity other : g.touching(walker)) {
                    if (auto* counter = g.get<Counter>(other)) {
                        counter->hits++;
                        sensor_hits++;
                    }
                }

                // Cast from just below the capsule so the ray doesn't hit the walker itself.
                Vec3 feet = Vec3(t.position) - Vec3{0, cc.half_height + cc.radius + 0.05f, 0};
                auto ground = g.raycast(feet, {0, -1, 0}, 50.0f);
                probe_distance = ground ? ground->distance : -1.0f;
            });
    }

    void render(View& v) const {
        v.clear(rgba(0.5f, 0.62f, 0.75f));
        hud(v.ui());
    }

    // One layout for both phases: in update it reports the click, in render it draws.
    bool hud(const ui::Ui& ui) const {
        ui::Rect stats = ui.anchor(ui::Anchor::TopLeft, {320, 56});
        ui.panel(stats);
        auto rows = ui.column(stats, 8);
        ui.label_in(rows.next(16), format("testbed  clicks %d  jumps %d", clicks, jumps), ui::Align::Left, 1.5f);
        ui.label_in(rows.next(14), format("sensor hits %d  probe %.2f", sensor_hits, double(probe_distance)),
                    ui::Align::Left, 1.25f, &ui.style().muted);
        return ui.button(ui.anchor(ui::Anchor::BottomRight, {170, 44}), "Click");
    }
};
GAMIC_STATE(Testbed, clicks, jumps, sensor_hits, probe_distance)

GAMIC_GAME(Testbed, "testbed", Walker, Counter)
