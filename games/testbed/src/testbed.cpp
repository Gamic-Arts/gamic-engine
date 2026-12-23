// "testbed" — minimal 3D game that exercises engine features for the engine's own tests:
// a walking character (game code), skinned animation, particles, the UI layer,
// sound, blobs and the music clock. Not a real game; see the arena repo for one. Scene:
// assets/scenes/testbed.json.
#include <gamic/gamic.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace gamic;

constexpr float kGravity = 9.81f;
constexpr float kFloorY = 0; // the testbed's floor is flat

// Walks with the "move" actions and jumps on "jump". The engine has no physics: a game moves its characters.
struct Walker
{
    float move_speed = 4.0f;
    float jump_speed = 7.0f;
    float foot_offset = 0.9f; // from the entity's position down to its feet
    Vec3 velocity;
    bool on_ground = false;
};
GAMIC_COMPONENT(Walker, move_speed, jump_speed, foot_offset, velocity, on_ground)

// A pad on the floor: counts how often a walker steps onto it.
struct Counter
{
    Vec2 half_size = {0.75f, 0.75f}; // along x and z
    int hits = 0;
    bool occupied = false;
};
GAMIC_COMPONENT(Counter, half_size, hits, occupied)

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
    int sensor_hits = 0;          // a walker stepped onto any Counter pad
    float probe_distance = -1.0f; // distance from the walker's feet to the floor (-1 = no walker)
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
    int date = 0;
    int clock_hm = 0;
    int day_number = 0;
    int weekday = -1;
    char device_lang[16] = {}; // "lang": the device language, its table, tr("Hello")   //
    char hello[16] = {};
    // "clock": g.local_time() (date 20261130, clock_hm 2359)
    float tip_y = -1; // "jointpos": plant_ik's j3 height before its IK          // "labels": name tags over
                      // the crates (world_to_screen)
    int msaa = 0;     // "graphics_high" / "graphics_low": the settings read back
    int shadows = -1;
    int plays = 0;             // "Play" clicks in the RmlUi menu (scenes/testbed_menu.json)
    int backs = 0;             // the "back" action (Escape, Gesture:Back: the edge swipe)
    int fires = 0;             // "fire" presses (Mouse:Left), testbed_mouse_actions
    int alt_fires = 0;         // "alt_fire" presses (Mouse:Right, Mouse:Middle)
    int rewards = 0;           // rewarded ads watched ("services" scenario)
    char cloud_value[16] = {}; // read back from the cloud store / an earlier version's file
    char legacy[32] = {};
    int volume = 5;         // bound two-way to the menu's slider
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
        fires += g.input.pressed("fire") ? 1 : 0;
        alt_fires += g.input.pressed("alt_fire") ? 1 : 0;
        if (g.ad_take_result(Game::Ad::Rewarded) == Game::AdResult::Rewarded)
        {
            rewards++;
        }
        update_effects_demo(g);
        update_painted_demo(g);
        update_lit_demo(g);
        if (GamicMouse mouse = g.input.mouse(); mouse.buttons & 2u)
        {
            mouse_x += mouse.delta.x;
        }
        wheel += g.input.mouse().wheel;
        for (const std::string& command : g.commands()) // game commands (scenarios, debug server): "plays N"
        {
            run_command(g, command);
        }
        update_speech(g);
        loudness = g.mic_level();
        update_menu(g);
        update_music(g);
        read_input_events(g);
        update_ws_probes(g);
        update_walkers(g);
    }

    // One game command: each group of commands exercises one engine feature.
    void run_command(Game& g, const std::string& command)
    {
        if (command.rfind("plays ", 0) == 0)
        {
            plays = std::atoi(command.c_str() + 6);
        }
        else if (command.rfind("clip ", 0) == 0)
        {
            switch_clip(g, command);
        }
        else if (!ui_command(g, command) && !service_command(g, command) && !audio_command(g, command))
        {
            misc_command(g, command);
        }
    }

    // "clip ENTITY NAME": switch an Animator's clip (it crossfades).
    static void switch_clip(Game& g, const std::string& command)
    {
        const size_t space = command.find(' ', 5);
        if (space == std::string::npos)
        {
            return;
        }
        const Entity entity = g.find(command.substr(5, space - 5).c_str());
        if (Animator* animator = entity ? g.get<Animator>(entity) : nullptr)
        {
            std::snprintf(animator->clip, sizeof animator->clip, "%s", command.c_str() + space + 1);
            animator->time = 0;
            animator->playing = true;
        }
    }

    // UI documents, transitions, text size and gamepad navigation.
    bool ui_command(Game& g, const std::string& command)
    {
        if (command == "popup_on" || command == "popup_off")
        {
            popup = command == "popup_on"; // ui transitions
        }
        else if (command == "menu_hide" || command == "menu_show")
        {
            g.ui_show(menu, command == "menu_show");
        }
        else if (command == "bigtext")
        {
            g.ui_text_scale(1.5f); // the UI's dp unit x1.5 (accessibility text size)
        }
        else if (command == "nav_down")
        {
            g.ui_navigate(Game::Nav::Down); // gamepad menu navigation (ui_navigate)
        }
        else if (command == "nav_right")
        {
            g.ui_navigate(Game::Nav::Right);
        }
        else if (command == "nav_accept")
        {
            g.ui_navigate(Game::Nav::Accept);
        }
        else
        {
            return false;
        }
        return true;
    }

    // Platform services (scenario "services" simulates them): ads, game services, the cloud store, reminders.
    bool service_command(Game& g, const std::string& command)
    {
        if (command == "ads")
        {
            g.ads_start();
        }
        else if (command == "ads_track")
        {
            g.ads_request_tracking();
        }
        else if (command == "ad_load")
        {
            g.ad_load(Game::Ad::Rewarded, "ca-app-pub-3940256099942544/1712485313"); // Google's test unit
        }
        else if (command == "ad_show")
        {
            g.ad_show(Game::Ad::Rewarded);
        }
        else if (command == "gs")
        {
            g.gs_sign_in();
        }
        else if (command == "gs_score")
        {
            g.gs_submit("tb.best", 42);
            g.gs_submit("tb.best", 7);
        }
        else if (command == "gs_ach")
        {
            g.gs_unlock("tb.first");
        }
        else if (command == "gs_show")
        {
            g.gs_show("tb.best", true);
        }
        else if (command == "cloud_put")
        {
            g.cloud_set("profile", "hello", 5);
        }
        else if (command == "cloud_get")
        {
            std::snprintf(cloud_value, sizeof cloud_value, "%s", g.cloud_get("profile").c_str());
        }
        else if (command == "notify")
        {
            g.notify_request();
        }
        else if (command == "remind")
        {
            g.notify_schedule("daily-20261201", "Daily Challenge", "A new one is up", 20261201, 1800);
            g.notify_schedule("daily-20261202", "Daily Challenge", "Again", 20261202, 1800);
        }
        else if (command == "unremind")
        {
            g.notify_cancel("daily-20261201");
        }
        else if (command == "legacy")
        {
            std::snprintf(legacy, sizeof legacy, "%s", g.read_app_file("profile.json").c_str());
        }
        else
        {
            return false;
        }
        return true;
    }

    // Voice, the microphone, background music and generated sound.
    bool audio_command(Game& g, const std::string& command)
    {
        if (command == "listen")
        {
            g.speech_start("en-US");
        }
        else if (command == "mic")
        {
            g.mic_open();
        }
        else if (command == "bgm_a" || command == "bgm_b")
        {
            // background music: a generated loop, crossfading from the other
            const bool first = command == "bgm_a";
            std::span<float> pcm = g.blob_alloc<float>(first ? "bgm/a" : "bgm/b", 22050);
            for (size_t i = 0; i < pcm.size(); i++)
            {
                pcm[i] = 0.2f * std::sin(float(i) * (first ? 0.0627f : 0.0941f));
            }
            g.bgm_play(first ? "bgm/a" : "bgm/b", 1, 22050, 0.5f);
        }
        else if (command == "bgm_quiet")
        {
            g.bgm_set_volume(0.1f);
        }
        else if (command == "bgm_stop")
        {
            g.bgm_play("", 1, 22050);
        }
        else if (command == "beep")
        {
            play_beep(g);
        }
        else
        {
            return false;
        }
        return true;
    }

    // play_samples: a generated 440 Hz blip (procedural audio).
    void play_beep(Game& g)
    {
        constexpr int kSamples = 2205;
        float pcm[kSamples];
        for (int i = 0; i < kSamples; ++i)
        {
            pcm[i] = std::sin(6.2831853f * 440.0f * float(i) / 22050.0f) * (1.0f - float(i) / kSamples) * .3f;
        }
        g.play_samples(pcm, 1, 22050, 1.0f, -.5f);
        ++beeps;
    }

    // Languages, the calendar clock, graphics settings, joint positions, world labels and asset text.
    void misc_command(Game& g, const std::string& command)
    {
        if (command == "labels")
        {
            labels = true; // render tags world objects (world_to_screen)
        }
        else if (command == "lang")
        {
            // languages: the scenario's "locale" as the device's, its string table, tr()
            std::snprintf(device_lang, sizeof device_lang, "%s", g.language().c_str());
            g.set_language(device_lang);
            std::snprintf(hello, sizeof hello, "%s", g.tr("Hello"));
        }
        else if (command == "clock")
        {
            // the calendar clock (daily challenges): deterministic, the scenario's "clock"
            const GamicLocalTime now = g.local_time();
            date = now.year * 10000 + now.month * 100 + now.day;
            clock_hm = now.hour * 100 + now.minute;
            day_number = now.day_number;
            weekday = now.weekday;
        }
        else if (command == "graphics_high" || command == "graphics_low" || command == "graphics_half")
        {
            // graphics quality: high = 4x MSAA + high shadows, low = neither; half: the scene at half
            // resolution
            const bool high = command == "graphics_high";
            g.set_graphics({high ? 4 : 1, command == "graphics_half" ? 0.5f : 1.0f, high ? 3 : 0});
            msaa = g.graphics().msaa;
            shadows = g.graphics().shadows;
        }
        else if (command == "jointpos")
        {
            // joint_position: the IK plant's tip as its sway posed it (scenes/testbed_ik.json)
            if (auto tip = g.joint_position(g.find("plant_ik"), "j3"))
            {
                tip_y = tip->y;
            }
        }
        else if (command == "read_input_config")
        {
            plays = static_cast<int>(g.read_text("config/input.json").size()); // read_asset
        }
    }

    // Speech: interim results, then the final one.
    void update_speech(Game& g)
    {
        for (const GamicSpeechResult& result : g.speech_results())
        {
            if (!result.final)
            {
                ++interim;
                continue;
            }
            std::snprintf(heard, sizeof heard, "%s", result.count > 0 ? result.alternatives[0] : "");
            std::snprintf(heard_alt, sizeof heard_alt, "%s", result.count > 1 ? result.alternatives[1] : "");
        }
        listening = int(g.speech_status());
    }

    // Clicks on the menu document.
    void update_menu(Game& g)
    {
        for (const UiAction& action : g.ui_actions())
        {
            if (action.is("play"))
            {
                if (plays < 4)
                {
                    play_ticks[plays] = int(g.tick);
                }
                plays++;
            }
            if (action.is("hide"))
            {
                g.ui_show(menu, false);
            }
        }
    }

    // Walkers move with the stick or the move actions, fall, land and jump.
    void update_walkers(Game& g)
    {
        const GamicGamepad pad = g.input.gamepad(); // the analog stick, else the move actions (keys, d-pad)
        const Vec2 stick{pad.left.x, pad.left.y};
        const Vec2 move = stick.x != 0 || stick.y != 0 ? stick : g.input.axis("move");
        g.each<Walker, Transform>([&](Entity, Walker& walker, Transform& transform)
        {
            walker.velocity.x = move.x * walker.move_speed;
            walker.velocity.z = -move.y * walker.move_speed; // "up" walks forward, which is -Z
            walker.velocity.y -= kGravity * g.dt;
            if (g.input.pressed("jump") && walker.on_ground)
            {
                walker.velocity.y = walker.jump_speed;
                jumps++;
                g.play_sound("sounds/jump.wav", 0.6f);
            }

            Vec3 position = Vec3(transform.position) + walker.velocity * g.dt;
            const float standing_y = kFloorY + walker.foot_offset;
            walker.on_ground = position.y <= standing_y;
            if (walker.on_ground)
            {
                position.y = standing_y;
                walker.velocity.y = 0;
            }
            transform.position = position;
            probe_distance = position.y - standing_y;
            step_on_pads(g, position, walker.on_ground);
        });
    }

    // Counts a walker standing on a Counter pad it wasn't on during the last tick.
    void step_on_pads(Game& g, Vec3 feet, bool on_ground)
    {
        g.each<Counter, Transform>([&](Entity, Counter& counter, Transform& pad)
        {
            const Vec3 offset = feet - Vec3(pad.position);
            const bool occupied = on_ground && std::abs(offset.x) <= counter.half_size.x &&
                                  std::abs(offset.z) <= counter.half_size.y;
            if (occupied && !counter.occupied)
            {
                counter.hits++;
                sensor_hits++;
            }
            counter.occupied = occupied;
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
        for (const GamicInputEvent& event : g.input.events())
        {
            if (event.kind == GAMIC_POINTER_DOWN)
            {
                drag_start = event.position;
                drag_time = float(event.time);
            }
            if (event.kind == GAMIC_POINTER_UP && length(Vec2(event.position) - drag_start) > 22)
            {
                swipes++;
                swipe_time = drag_time;
                swipe_tick = int(g.tick);
            }
            if (event.kind == GAMIC_ACTION_DOWN && Input::is(event, "jump"))
            {
                jump_time = float(event.time);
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
                if (const Transform* crate = v.get<Transform>(v.find(name)))
                {
                    if (auto screen = v.world_to_screen(Vec3(crate->position) + Vec3{0, 0.8f, 0}))
                    {
                        v.rect(*screen - Vec2{5, 5}, {10, 10}, rgba(1, 0.3f, 0.5f));
                    }
                }
            }
        }
        if (v.find("quad_nearest_demo"))
        {
            // scenes/testbed_quad_nearest.json: a 16 px sprite at 12x, linear vs nearest
            const GamicTexture player = v.texture("textures/player.png");
            v.image(player, {150, 200}, {192, 192});
            v.image(player, {938, 200}, {192, 192}, {0, 0}, {1, 1}, kWhite, false, true);
            return;
        }
        if (v.find("painted_texture_demo"))
        {
            // scenes/testbed_painted_texture.json: the texture painted in update, at 16x, hard-edged
            v.image(v.texture("gen:painted_demo"), {512, 232}, {256, 256}, {0, 0}, {1, 1}, kWhite, false,
                    true);
            return;
        }
        if (v.find("lit_2d_demo"))
        {
            draw_lit_demo(v);
            return;
        }
        if (v.find("pixel_demo"))
        {
            // scenes/testbed_pixel.json: TrueType at a pixel size (crisp with "pixel_text")
            const GamicFont font = v.font("fonts/rajdhani-semibold.ttf");
            v.text(font, {8, 6}, "Pixel text: 12 px, hard edges", 12, rgba(1, 0.95f, 0.6f));
            v.text(font, {8, 196}, "384 x 216, integer zoom", 12);
            // v.image: one frame of a sheet in screen space (column 1, row 1: the green walker mid-step), at
            // 2x
            const GamicTexture sheet = v.texture("textures/walker_sheet.png");
            v.image(sheet, {320, 150}, {32, 32}, {1 / 3.0f, 0.25f}, {2 / 3.0f, 0.5f});
            return;
        }
        hud(v.ui(style));
    }

    // scenes/testbed_painted_texture.json: a texture made from code (a 16x16 checker on the first tick), then
    // repainted in part (its top-left quarter turns red on tick 2).
    static void update_painted_demo(Game& g)
    {
        if (!g.find("painted_texture_demo"))
        {
            return;
        }
        if (g.tick == 0)
        {
            uint8_t pixels[16 * 16 * 4];
            for (int index = 0; index < 16 * 16; index++)
            {
                const bool light = ((index % 16) / 4 + (index / 16) / 4) % 2 == 0;
                const uint8_t shade = light ? 230 : 40;
                pixels[index * 4 + 0] = shade;
                pixels[index * 4 + 1] = shade;
                pixels[index * 4 + 2] = shade;
                pixels[index * 4 + 3] = 255;
            }
            g.create_texture("painted_demo", 16, 16, pixels);
        }
        if (g.tick == 2)
        {
            uint8_t red[8 * 8 * 4];
            for (int index = 0; index < 8 * 8; index++)
            {
                red[index * 4 + 0] = 220;
                red[index * 4 + 1] = 40;
                red[index * 4 + 2] = 40;
                red[index * 4 + 3] = 255;
            }
            g.update_texture(g.texture("gen:painted_demo"), 0, 0, 8, 8, red);
        }
    }

    // scenes/testbed_lit_2d.json: a 32 px ball painted flat grey, with a normal map of a sphere and a glow
    // map with one bright spot, made on the first tick.
    static void update_lit_demo(Game& g)
    {
        if (!g.find("lit_2d_demo") || g.tick != 0)
        {
            return;
        }
        constexpr int kSide = 32;
        uint8_t colour[kSide * kSide * 4] = {};
        uint8_t normal[kSide * kSide * 4] = {};
        uint8_t glow[kSide * kSide * 4] = {};
        for (int row = 0; row < kSide; row++)
        {
            for (int column = 0; column < kSide; column++)
            {
                const float across = (float(column) + 0.5f) / (kSide * 0.5f) - 1.0f;
                const float down = (float(row) + 0.5f) / (kSide * 0.5f) - 1.0f;
                const int index = (row * kSide + column) * 4;
                if (across * across + down * down > 1.0f)
                {
                    continue;
                }
                colour[index + 0] = 170;
                colour[index + 1] = 170;
                colour[index + 2] = 170;
                colour[index + 3] = 255;
                normal[index + 0] = uint8_t((across * 0.5f + 0.5f) * 255.0f);
                normal[index + 1] = uint8_t((down * 0.5f + 0.5f) * 255.0f);
                normal[index + 2] = 255;
                normal[index + 3] = 255;
                const bool spot =
                    column >= 6 && column < 10 && row >= 20 && row < 24; // a glowing eye, low left
                glow[index + 0] = spot ? 255 : 0;
                glow[index + 1] = spot ? 180 : 0;
                glow[index + 2] = spot ? 60 : 0;
                glow[index + 3] = 255;
            }
        }
        const GamicTexture ball = g.create_texture("lit_ball", kSide, kSide, colour);
        const GamicTexture ball_normal = g.create_texture("lit_ball_normal", kSide, kSide, normal);
        const GamicTexture ball_glow = g.create_texture("lit_ball_glow", kSide, kSide, glow);
        g.set_texture_maps(ball, ball_normal, ball_glow);
    }

    // The lit 2D demo: two balls (the right one mirrored: its eye and its light swap with it) on a plain
    // ground, a sun from the upper left and a red lamp between them, a far ball half in haze, the frame
    // snapped to a small palette, and an unlit label over it all.
    static void draw_lit_demo(const View& v)
    {
        const GamicTexture ball = v.texture("gen:lit_ball");
        v.lit_begin();
        v.lit_layer(0.6f);
        v.image(ball, {840, 160}, {256, 256}, {0, 0}, {1, 1}, kWhite, false, true);
        v.lit_layer(0);
        v.rect({0, 480}, {1280, 240}, {0.3f, 0.32f, 0.3f, 1});
        v.image(ball, {256, 240}, {256, 256}, {0, 0}, {1, 1}, kWhite, false, true);
        v.image(ball, {768, 240}, {256, 256}, {1, 0}, {0, 1}, kWhite, false, true);
        const GamicPointLight2D lamp{{640, 360}, 40, 360, {1.0f, 0.3f, 0.2f, 1.6f}};
        const uint32_t palette[] = {0x101418, 0x2c3438, 0x4c5458, 0x787c78, 0xa8a8a0, 0xe0dcc8,
                                    0x5a1c14, 0xa03424, 0xe06a3c, 0xffc070, 0x384a5c, 0x8098a8};
        GamicLight2D light{};
        light.sun_toward = {-0.6f, -0.6f, 0.5f};
        light.sun = {1.0f, 0.95f, 0.85f, 0.7f};
        light.sky = {0.35f, 0.38f, 0.42f, 1};
        light.ground = {0.18f, 0.18f, 0.2f, 1};
        light.haze = {0.55f, 0.65f, 0.75f, 0.8f};
        light.emissive_gain = 2.0f;
        light.bloom_strength = 0.8f;
        light.bloom_threshold = 0.9f;
        light.points = &lamp;
        light.point_count = 1;
        light.palette = palette;
        light.palette_count = sizeof(palette) / sizeof(palette[0]);
        v.lit_end(light);
        v.text({24, 24}, "lit 2D", 3.0f, kWhite);
    }

    // scenes/testbed_fx.json: the orb circles (its Trail follows) and sparks burst from it every 10 ticks.
    static void update_effects_demo(Game& g)
    {
        Entity orb = g.find("orb");
        auto* transform = orb ? g.get<Transform>(orb) : nullptr;
        if (!transform)
        {
            return;
        }
        const float angle = float(g.tick) * 0.08f;
        transform->position =
            Vec3{std::cos(angle) * 6.0f, 3.0f + std::sin(angle * 2) * 0.8f, std::sin(angle) * 6.0f};
        if (g.tick % 10 == 0)
        {
            if (Entity sparks = g.find("sparks"))
            {
                g.particle_burst(sparks, transform->position, 40, rgba(0.6f, 2.5f, 1.4f));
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
            const float angle = float(i) / 64.0f * 2 * kPi;
            const Entity cube = g.create(format("glow_cube_%d", i));
            *g.add<Transform>(cube) =
                Transform{{std::cos(angle) * 9.0f, 1.5f + std::sin(angle * 3) * 1.5f, std::sin(angle) * 9.0f},
                          {0, 0, 0, 1},
                          {0.7f, 0.7f, 0.7f}};
            auto* mesh = g.add<MeshRenderer>(cube);
            mesh->mesh = g.mesh("builtin:cube");
            mesh->material = glow;
            mesh->color = i % 2 ? rgba(0.2f, 0.9f, 1.0f) : rgba(1.0f, 0.6f, 0.2f);
            mesh->cast_shadows = false;
            mesh->params[0] = 1.2f + float(i % 4) * 0.6f; // brightness (> 1 blooms)
            mesh->params[1] = angle;                      // pulse phase
        }
    }

    static void update_ws_probes(Game& g)
    {
        g.each<WsProbe>([&](Entity, WsProbe& probe)
        {
            if (probe.ws == 0 && probe.url[0])
            {
                probe.ws = g.ws_open(probe.url);
            }
            probe.status = int(g.ws_status(probe.ws));
            if (probe.status == 1 && probe.sent < 3)
            {
                g.ws_send(probe.ws, static_cast<const char*>(format("ping %d", ++probe.sent)));
            }
            while (auto message = g.ws_receive(probe.ws))
            {
                probe.received++;
                std::snprintf(probe.last, sizeof probe.last, "%s", message->c_str());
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
            heard_alt, interim, listening, loudness, beeps, labels, tip_y, msaa, shadows, plays, backs, fires,
            alt_fires, rewards, cloud_value, legacy, volume, play_ticks, menu, typed, mouse_x, wheel, date,
            clock_hm, day_number, weekday, device_lang, hello)

GAMIC_GAME(Testbed, "testbed", Walker, Counter, WsProbe)
