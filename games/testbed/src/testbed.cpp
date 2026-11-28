// "testbed" — minimal 3D game that exercises engine features for the engine's own tests:
// rigid bodies, a character controller, sensor contacts, raycasts, skinned animation, the UI layer
// sound, blobs and the music clock. Not a real game; see the arena repo for one. Scene: assets/scenes/testbed.json.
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
    int decoded_frames = 0;       // sample frames decode_audio found in sounds/jump.wav
    float music_time = 0;         // song position this tick ("music" plays the click track, "music_seek" jumps to 4 s)
    int beats = 0;                // click-track beats (every 0.5 s) seen while playing
    int beat_tick = -1;           // tick on which the latest beat started
    int last_beat = -1;
    int swipes = 0;               // pointer drags of > 22 px, recognized from timestamped events
    float swipe_time = -1;        // when the latest swipe started (event time, not tick time)
    int swipe_tick = -1;          // tick that delivered it (later than swipe_time after a hitch)
    float jump_time = -1;         // exact time of the latest "jump" key press
    Vec2 drag_start;
    float drag_time = 0;

    void init(Game& g) {
        g.load_start_scene("scenes/testbed.json");
        if (auto jump = g.decode_audio("sounds/jump.wav", "jump.pcm")) decoded_frames = int(jump->frames);
        make_click_track(g);
    }

    void update(Game& g) {
        if (hud(g.ui())) clicks++;
        update_music(g);
        read_input_events(g);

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

    // 8 s of mono 22.05 kHz with a 10 ms click every 0.5 s (120 BPM), written straight into a blob.
    static void make_click_track(Game& g) {
        constexpr int kRate = 22050;
        auto pcm = g.blob_alloc<float>("click.pcm", kRate * 8);
        for (size_t i = 0; i < pcm.size(); ++i) {
            const size_t in_beat = i % (kRate / 2);
            if (in_beat < kRate / 100) pcm[i] = 0.5f * std::sin(float(in_beat) * 0.285f);
        }
        g.music_set("click.pcm", 1, kRate);
    }

    void update_music(Game& g) {
        if (g.input.pressed("music")) g.music_play(0);
        if (g.input.pressed("music_seek")) g.music_play(4);
        music_time = float(g.music_time());
        if (!g.music_playing()) return;
        const int beat = int(std::floor(g.music_time() / 0.5));
        if (beat != last_beat) {
            last_beat = beat;
            beat_tick = int(g.tick);
            beats++;
        }
    }

    // Timestamped events: swipes keep the moment they started even if they arrive late.
    void read_input_events(Game& g) {
        for (const GamicInputEvent& e : g.input.events()) {
            if (e.kind == GAMIC_POINTER_DOWN) drag_start = e.position, drag_time = float(e.time);
            if (e.kind == GAMIC_POINTER_UP && length(Vec2(e.position) - drag_start) > 22) {
                swipes++;
                swipe_time = drag_time;
                swipe_tick = int(g.tick);
            }
            if (e.kind == GAMIC_ACTION_DOWN && Input::is(e, "jump")) jump_time = float(e.time);
        }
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
GAMIC_STATE(Testbed, clicks, jumps, sensor_hits, probe_distance, decoded_frames, music_time, beats, beat_tick, last_beat,
            swipes, swipe_time, swipe_tick, jump_time, drag_start, drag_time)

GAMIC_GAME(Testbed, "testbed", Walker, Counter)
