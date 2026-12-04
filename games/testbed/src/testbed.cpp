// "testbed" — minimal 3D game that exercises engine features for the engine's own tests:
// rigid bodies, a character controller, sensor contacts, raycasts, skinned animation, the UI layer
// sound, blobs and the music clock. Not a real game; see the arena repo for one. Scene:
// assets/scenes/testbed.json.
#include <gamic/gamic.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace gamic;

// Walks a CharacterController with the "move" actions and jumps on "jump".
struct Walker
{
    float move_speed = 4.0f;
    float jump_speed = 7.0f;
};
GAMIC_COMPONENT(Walker, move_speed, jump_speed)

// Put on a sensor RigidBody: counts how often a walker enters it.
struct Counter
{
    int hits = 0;
};
GAMIC_COMPONENT(Counter, hits)

// WebSocket probe (scenes/testbed_ws.json): connects to `url`, sends "ping <n>" once open, counts the
// messages that come back (the ws test runs an echo server: tools/ws_echo_server.py).
struct WsProbe
{
    char url[96] = "";
    uint32_t ws = 0;
    int status = 0; // 0 connecting, 1 open, 2 closed
    int sent = 0;
    int received = 0;
    char last[64] = "";
};
GAMIC_COMPONENT(WsProbe, url, ws, status, sent, received, last)

struct Testbed
{
    int clicks = 0; // presses of the UI button
    int jumps = 0;
    int sensor_hits = 0;          // walker entered any Counter sensor
    float probe_distance = -1.0f; // distance from the walker's feet to the ground (-1 = nothing below)
    int decoded_frames = 0;       // sample frames decode_audio found in sounds/jump.wav
    float music_time =
        0;              // song position this tick ("music" plays the click track, "music_seek" jumps to 4 s)
    int beats = 0;      // click-track beats (every 0.5 s) seen while playing
    int beat_tick = -1; // tick on which the latest beat started
    int last_beat = -1;
    int swipes = 0;        // pointer drags of > 22 px, recognized from timestamped events
    float swipe_time = -1; // when the latest swipe started (event time, not tick time)
    int swipe_tick = -1;   // tick that delivered it (later than swipe_time after a hitch)
    float jump_time = -1;  // exact time of the latest "jump" key press
    Vec2 drag_start;
    float drag_time = 0;
    float mouse_x = 0,
          wheel = 0;     // g.input.mouse(): horizontal motion while the right button is held, wheel steps
    char heard[64] = {}; // speech: the last final transcript (best alternative); "listen" starts listening
    char heard_alt[64] = {}; // its second alternative
    int interim = 0;         // interim results seen
    int listening = 0;       // speech_status this tick (0 idle, 1 listening, 2 unavailable)
    float loudness = -1;     // mic_level ("mic" opens the microphone)
    int beeps = 0;           // generated sounds played ("beep": play_samples)
    bool labels = false;
    bool popup = false; // the transitions document's pop-up (data-attr-show; "popup_on" / "popup_off")
    int date = 0, clock_hm = 0, day_number = 0, weekday = -1;
    char device_lang[16] = {}, hello[16] = {}; // "lang": the device language, its table, tr("Hello")   //
                                               // "clock": g.local_time() (date 20261130, clock_hm 2359)
    float tip_y = -1; // "jointpos": plant_ik's j3 height before its IK          // "labels": name tags over
                      // the crates (world_to_screen)
    int msaa = 0, shadows = -1;                 // "graphics_high" / "graphics_low": the settings read back
    int plays = 0;                              // "Play" clicks in the RmlUi menu (scenes/testbed_menu.json)
    int backs = 0;                              // the "back" action (Escape, Gesture:Back: the edge swipe)
    int rewards = 0;                            // rewarded ads watched ("services" scenario)
    char cloud_value[16] = {}, legacy[32] = {}; // read back from the cloud store / an earlier version's file
    int volume = 5;                             // bound two-way to the menu's slider
    int play_ticks[4] = {}; // tick of each of the first 4 plays (the menu lists them with data-for)
    uint32_t menu = 0;      // UI document id
    char typed[16] = {};    // the form's text field (scenes/testbed_form.json), bound two-way

    void init(Game& g)
    {
        g.create_mesh("arch",
                      meshes::torus(7.0f, 0.3f, 48, 10, kPi)); // before the scene refers to "gen:arch"
        g.load_start_scene("scenes/testbed.json");
        spawn_glow_ring(g);
        if (g.find("rml_menu"))
        {
            g.ui_show(menu = g.ui_document("ui/testbed/menu.rml"));
        }
        if (g.find("rml_scroll"))
        {
            g.ui_show(menu = g.ui_document("ui/testbed/scroll.rml"));
        }
        if (g.find("rml_form"))
        {
            g.ui_show(menu = g.ui_document("ui/testbed/form.rml"));
        }
        if (g.find("rml_pixel"))
        {
            g.ui_show(menu = g.ui_document("ui/testbed/pixel.rml"));
        }
        if (g.find("rml_transitions"))
        {
            g.ui_show(menu = g.ui_document("ui/testbed/transitions.rml"));
        }
        if (auto jump = g.decode_audio("sounds/jump.wav", "jump.pcm"))
        {
            decoded_frames = int(jump->frames);
        }
        make_click_track(g);
    }

    void update(Game& g)
    {
        if (!g.find("pixel_demo") && hud(g.ui()))
        {
            clicks++;
        }
        if (g.input.pressed("back"))
        {
            backs++;
        }
        if (g.ad_take_result(Game::Ad::Rewarded) == Game::AdResult::Rewarded)
        {
            rewards++;
        }
        update_effects_demo(g);
        if (GamicMouse m = g.input.mouse(); m.buttons & 2u)
        {
            mouse_x += m.delta.x;
        }
        wheel += g.input.mouse().wheel;
        for (const std::string& c : g.commands()) // game commands (scenarios, debug server): "plays N"
        {
            if (c.rfind("plays ", 0) == 0)
            {
                plays = std::atoi(c.c_str() + 6);
            }
            else if (c == "popup_on" || c == "popup_off")
            {
                popup = c == "popup_on"; // ui transitions
            }
            else if (c == "menu_hide" || c == "menu_show")
            {
                g.ui_show(menu, c == "menu_show");
            }
            else if (c.rfind("clip ", 0) == 0)
            {
                // "clip ENTITY NAME": switch an Animator's clip (crossfades)
                const size_t sp = c.find(' ', 5);
                if (sp == std::string::npos)
                {
                    continue;
                }
                Entity e = g.find(c.substr(5, sp - 5).c_str());
                if (Animator* an = e ? g.get<Animator>(e) : nullptr)
                {
                    std::snprintf(an->clip, sizeof an->clip, "%s", c.c_str() + sp + 1);
                    an->time = 0, an->playing = true;
                }
            }
            else if (c == "listen")
            {
                g.speech_start("en-US");
            }
            // platform services (scenario "services" simulates them): ads, game services, the cloud store,
            // reminders
            else if (c == "ads")
            {
                g.ads_start();
            }
            else if (c == "ads_track")
            {
                g.ads_request_tracking();
            }
            else if (c == "ad_load")
            {
                g.ad_load(Game::Ad::Rewarded, "ca-app-pub-3940256099942544/1712485313"); // Google's test unit
            }
            else if (c == "ad_show")
            {
                g.ad_show(Game::Ad::Rewarded);
            }
            else if (c == "gs")
            {
                g.gs_sign_in();
            }
            else if (c == "gs_score")
            {
                g.gs_submit("tb.best", 42), g.gs_submit("tb.best", 7);
            }
            else if (c == "gs_ach")
            {
                g.gs_unlock("tb.first");
            }
            else if (c == "gs_show")
            {
                g.gs_show("tb.best", true);
            }
            else if (c == "cloud_put")
            {
                g.cloud_set("profile", "hello", 5);
            }
            else if (c == "cloud_get")
            {
                std::snprintf(cloud_value, sizeof cloud_value, "%s", g.cloud_get("profile").c_str());
            }
            else if (c == "notify")
            {
                g.notify_request();
            }
            else if (c == "remind")
            {
                g.notify_schedule("daily-20261201", "Daily Challenge", "A new one is up", 20261201, 1800),
                    g.notify_schedule("daily-20261202", "Daily Challenge", "Again", 20261202, 1800);
            }
            else if (c == "unremind")
            {
                g.notify_cancel("daily-20261201");
            }
            else if (c == "legacy")
            {
                std::snprintf(legacy, sizeof legacy, "%s", g.read_app_file("profile.json").c_str());
            }
            else if (c == "mic")
            {
                g.mic_open();
            }
            else if (c == "labels")
            {
                labels = true;
            }
            else if (c == "bgm_a" || c == "bgm_b")
            {
                // background music: a generated loop, crossfading from the other
                const bool a = c == "bgm_a";
                std::span<float> pcm = g.blob_alloc<float>(a ? "bgm/a" : "bgm/b", 22050);
                for (size_t i = 0; i < pcm.size(); i++)
                {
                    pcm[i] = 0.2f * std::sin(float(i) * (a ? 0.0627f : 0.0941f));
                }
                g.bgm_play(a ? "bgm/a" : "bgm/b", 1, 22050, 0.5f);
            }
            else if (c == "bgm_quiet")
            {
                g.bgm_set_volume(0.1f);
            }
            else if (c == "bgm_stop")
            {
                g.bgm_play("", 1, 22050);
            }
            else if (c == "lang")
            {
                // languages: the scenario's "locale" as the device's, its string table, tr()
                std::snprintf(device_lang, sizeof device_lang, "%s", g.language().c_str());
                g.set_language(device_lang);
                std::snprintf(hello, sizeof hello, "%s", g.tr("Hello"));
            }
            else if (c == "clock")
            {
                // the calendar clock (daily challenges): deterministic, the scenario's "clock"
                const GamicLocalTime t = g.local_time();
                date = t.year * 10000 + t.month * 100 + t.day, clock_hm = t.hour * 100 + t.minute;
                day_number = t.day_number, weekday = t.weekday;
            }
            else if (c == "bigtext")
            {
                g.ui_text_scale(1.5f);
            }
            else if (c == "nav_down")
            {
                g.ui_navigate(Game::Nav::Down); // gamepad menu navigation (ui_navigate)
            }
            else if (c == "nav_right")
            {
                g.ui_navigate(Game::Nav::Right);
            }
            else if (c == "nav_accept")
            {
                g.ui_navigate(Game::Nav::Accept); // the UI's dp unit x1.5 (accessibility text size)
            }
            else if (c == "graphics_high" || c == "graphics_low" || c == "graphics_half")
            {
                // graphics quality: 4x MSAA +
                const bool hi =
                    c == "graphics_high"; // high shadows, or neither; half: the scene at half resolution
                g.set_graphics({hi ? 4 : 1, c == "graphics_half" ? 0.5f : 1.0f, hi ? 3 : 0});
                msaa = g.graphics().msaa, shadows = g.graphics().shadows;
            }
            else if (c == "jointpos")
            {
                // joint_position: the IK plant's tip as its sway posed it (scenes/testbed_ik.json)
                if (auto p = g.joint_position(g.find("plant_ik"), "j3"))
                {
                    tip_y = p->y;
                }
            } // render tags world objects (world_to_screen)
            else if (c == "beep")
            {
                // play_samples: a generated 440 Hz blip (procedural audio)
                float pcm[2205];
                for (int i = 0; i < 2205; ++i)
                {
                    pcm[i] = std::sin(6.2831853f * 440.0f * float(i) / 22050.0f) *
                             (1.0f - float(i) / 2205.0f) * .3f;
                }
                g.play_samples(pcm, 1, 22050, 1.0f, -.5f);
                ++beeps;
            }
            else if (c == "read_input_config")
            {
                plays = static_cast<int>(g.read_text("config/input.json").size()); // read_asset
            }
        }
        for (const GamicSpeechResult& r : g.speech_results())
        {
            // speech: interim results, then the final one
            if (!r.final)
            {
                ++interim;
                continue;
            }
            std::snprintf(heard, sizeof heard, "%s", r.count > 0 ? r.alternatives[0] : "");
            std::snprintf(heard_alt, sizeof heard_alt, "%s", r.count > 1 ? r.alternatives[1] : "");
        }
        listening = int(g.speech_status());
        loudness = g.mic_level();
        for (const UiAction& a : g.ui_actions())
        {
            if (a.is("play"))
            {
                if (plays < 4)
                {
                    play_ticks[plays] = int(g.tick);
                }
                plays++;
            }
            if (a.is("hide"))
            {
                g.ui_show(menu, false);
            }
        }
        update_music(g);
        read_input_events(g);
        update_ws_probes(g);

        g.each<Walker, CharacterController, Transform>(
            [&](Entity walker, Walker& w, CharacterController& cc, Transform& t)
        {
            const GamicGamepad pad =
                g.input.gamepad(); // the analog stick, else the move actions (keys, d-pad)
            Vec2 move =
                (pad.left.x != 0 || pad.left.y != 0 ? Vec2{pad.left.x, pad.left.y} : g.input.axis("move")) *
                w.move_speed;
            cc.velocity.x = move.x;
            cc.velocity.z = -move.y; // "up" walks forward, which is -Z

            if (g.input.pressed("jump") && cc.on_ground)
            {
                cc.velocity.y = w.jump_speed;
                jumps++;
                g.play_sound("sounds/jump.wav", 0.6f);
            }

            for (Entity other : g.touching(walker))
            {
                if (auto* counter = g.get<Counter>(other))
                {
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
    static void make_click_track(Game& g)
    {
        constexpr int kRate = 22050;
        auto pcm = g.blob_alloc<float>("click.pcm", kRate * 8);
        for (size_t i = 0; i < pcm.size(); ++i)
        {
            const size_t in_beat = i % (kRate / 2);
            if (in_beat < kRate / 100)
            {
                pcm[i] = 0.5f * std::sin(float(in_beat) * 0.285f);
            }
        }
        g.music_set("click.pcm", 1, kRate);
    }

    void update_music(Game& g)
    {
        if (g.input.pressed("music"))
        {
            g.music_play(0);
        }
        if (g.input.pressed("music_seek"))
        {
            g.music_play(4);
        }
        music_time = float(g.music_time());
        if (!g.music_playing())
        {
            return;
        }
        const int beat = int(std::floor(g.music_time() / 0.5));
        if (beat != last_beat)
        {
            last_beat = beat;
            beat_tick = int(g.tick);
            beats++;
        }
    }

    // Timestamped events: swipes keep the moment they started even if they arrive late.
    void read_input_events(Game& g)
    {
        for (const GamicInputEvent& e : g.input.events())
        {
            if (e.kind == GAMIC_POINTER_DOWN)
            {
                drag_start = e.position, drag_time = float(e.time);
            }
            if (e.kind == GAMIC_POINTER_UP && length(Vec2(e.position) - drag_start) > 22)
            {
                swipes++;
                swipe_time = drag_time;
                swipe_tick = int(g.tick);
            }
            if (e.kind == GAMIC_ACTION_DOWN && Input::is(e, "jump"))
            {
                jump_time = float(e.time);
            }
        }
    }

    void render(View& v) const
    {
        v.clear(rgba(0.5f, 0.62f, 0.75f));
        // Material globals: [0].x time, [1] sky zenith, [2] sky horizon (scenes/testbed_fx.json).
        v.globals({rgba(float(v.time()), 0, 0, 0), rgba(0.02f, 0.03f, 0.08f), rgba(0.35f, 0.12f, 0.45f)});
        ui::Style style;
        if (v.find("streak"))
        {
            // scenes/testbed_fx.json: additive screen streak + TrueType text
            v.quad({{180, 560}, {1100, 600}, {1100, 612}, {180, 574}}, rgba(0.4f, 0.9f, 1.0f, 0.8f), true);
            style.font = v.font("fonts/rajdhani-semibold.ttf");
            v.text(style.font, {40, 96}, "GAMIC  FX  \u2014  materials, bloom, particles", 40,
                   rgba(0.85f, 0.95f, 1.0f));
        }
        if (labels) // a tag 0.8 m above each crate of the stack, where the camera shows it
        {
            for (const char* name : {"crate_0", "crate_1", "crate_2", "crate_3", "crate_4"})
            {
                if (const Transform* t = v.get<Transform>(v.find(name)))
                {
                    if (auto s = v.world_to_screen(Vec3(t->position) + Vec3{0, 0.8f, 0}))
                    {
                        v.rect(*s - Vec2{5, 5}, {10, 10}, rgba(1, 0.3f, 0.5f));
                    }
                }
            }
        }
        if (v.find("quad_nearest_demo"))
        {
            // scenes/testbed_quad_nearest.json: a 16 px sprite at 12x, linear vs nearest
            const GamicTexture t = v.texture("textures/player.png");
            v.image(t, {150, 200}, {192, 192});
            v.image(t, {938, 200}, {192, 192}, {0, 0}, {1, 1}, kWhite, false, true);
            return;
        }
        if (v.find("pixel_demo"))
        {
            // scenes/testbed_pixel.json: TrueType at a pixel size (crisp with "pixel_text")
            const GamicFont f = v.font("fonts/rajdhani-semibold.ttf");
            v.text(f, {8, 6}, "Pixel text: 12 px, hard edges", 12, rgba(1, 0.95f, 0.6f));
            v.text(f, {8, 196}, "384 x 216, integer zoom", 12);
            // v.image: one frame of a sheet in screen space (column 1, row 1: the green walker mid-step), at
            // 2x
            const GamicTexture sheet = v.texture("textures/walker_sheet.png");
            v.image(sheet, {320, 150}, {32, 32}, {1 / 3.0f, 0.25f}, {2 / 3.0f, 0.5f});
            return;
        }
        hud(v.ui(style));
    }

    // scenes/testbed_fx.json: the orb circles (its Trail follows) and sparks burst from it every 10 ticks.
    static void update_effects_demo(Game& g)
    {
        Entity orb = g.find("orb");
        auto* t = orb ? g.get<Transform>(orb) : nullptr;
        if (!t)
        {
            return;
        }
        const float a = float(g.tick) * 0.08f;
        t->position = Vec3{std::cos(a) * 6.0f, 3.0f + std::sin(a * 2) * 0.8f, std::sin(a) * 6.0f};
        if (g.tick % 10 == 0)
        {
            if (Entity sparks = g.find("sparks"))
            {
                g.particle_burst(sparks, t->position, 40, rgba(0.6f, 2.5f, 1.4f));
            }
        }
    }

    // 64 cubes sharing mesh + material: the renderer draws them as one instanced call.
    static void spawn_glow_ring(Game& g)
    {
        Entity ring = g.find("glow_ring");
        if (!ring)
        {
            return;
        }
        const GamicMaterial glow = g.material("materials/glow.json");
        for (int i = 0; i < 64; ++i)
        {
            const float a = float(i) / 64.0f * 2 * kPi;
            Entity e = g.create(format("glow_cube_%d", i));
            auto* t = g.add<Transform>(e);
            *t = Transform{{std::cos(a) * 9.0f, 1.5f + std::sin(a * 3) * 1.5f, std::sin(a) * 9.0f},
                           {0, 0, 0, 1},
                           {0.7f, 0.7f, 0.7f}};
            auto* mr = g.add<MeshRenderer>(e);
            mr->mesh = g.mesh("builtin:cube");
            mr->material = glow;
            mr->color = i % 2 ? rgba(0.2f, 0.9f, 1.0f) : rgba(1.0f, 0.6f, 0.2f);
            mr->cast_shadows = false;
            mr->params[0] = 1.2f + float(i % 4) * 0.6f; // brightness (> 1 blooms)
            mr->params[1] = a;                          // pulse phase
        }
    }

    static void update_ws_probes(Game& g)
    {
        g.each<WsProbe>([&](Entity, WsProbe& p)
        {
            if (p.ws == 0 && p.url[0])
            {
                p.ws = g.ws_open(p.url);
            }
            p.status = int(g.ws_status(p.ws));
            if (p.status == 1 && p.sent < 3)
            {
                g.ws_send(p.ws, static_cast<const char*>(format("ping %d", ++p.sent)));
            }
            while (auto m = g.ws_receive(p.ws))
            {
                p.received++;
                std::snprintf(p.last, sizeof p.last, "%s", m->c_str());
            }
        });
    }

    // One layout for both phases: in update it reports the click, in render it draws.
    bool hud(const ui::Ui& ui) const
    {
        ui::Rect stats = ui.anchor(ui::Anchor::TopLeft, {320, 56});
        ui.panel(stats);
        auto rows = ui.column(stats, 8);
        ui.label_in(rows.next(16), format("testbed  clicks %d  jumps %d", clicks, jumps), ui::Align::Left,
                    1.5f);
        ui.label_in(rows.next(14), format("sensor hits %d  probe %.2f", sensor_hits, double(probe_distance)),
                    ui::Align::Left, 1.25f, &ui.style().muted);
        return ui.button(ui.anchor(ui::Anchor::BottomRight, {170, 44}), "Click");
    }
};
GAMIC_STATE(Testbed, clicks, jumps, sensor_hits, probe_distance, decoded_frames, music_time, beats, beat_tick,
            last_beat, popup, swipes, swipe_time, swipe_tick, jump_time, drag_start, drag_time, heard,
            heard_alt, interim, listening, loudness, beeps, labels, tip_y, msaa, shadows, plays, backs,
            rewards, cloud_value, legacy, volume, play_ticks, menu, typed, mouse_x, wheel, date, clock_hm,
            day_number, weekday, device_lang, hello)

GAMIC_GAME(Testbed, "testbed", Walker, Counter, WsProbe)
