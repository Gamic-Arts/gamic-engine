// The engine's top level. Owns window, renderer, assets, ECS world, physics, audio, input, the
// game module + its state, the debug server and the inspector. Runs one of:
//   windowed (interactive, hot reload) | headless scenario | serve (remote-controlled) | validate
//
// Split across files: app.cpp (setup, lifecycle, loops), app_api.cpp (engine API table),
// app_render.cpp (camera/light/mesh/sprite systems), app_debug.cpp (debug commands, validate, record).
#pragma once

#include "assets/assets.h"
#include "assets/skeleton.h"
#include "core/i18n.h"

#include "audio/audio.h"
#include "audio/music.h"
#include "core/args.h"
#include "core/timestep.h"
#include "debug/debug_server.h"
#include "debug/inspector.h"
#include "fx/effects.h"
#include "host/game_module.h"
#include "input/back_swipe.h"
#include "input/gamepad.h"
#include "input/input.h"
#include "input/input_events.h"
#include "net/websocket.h"
#include "physics/physics.h"
#include "platform/platform.h"
#include "platform/services.h"
#include "render/fonts.h"
#include "render/renderer.h"
#include "scenario/scenario.h"
#include "ui/ui_system.h"
#include "voice/mic.h"
#include "voice/speech.h"
#include "world/serialize.h"
#include "world/world.h"
#include <unordered_map>

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;

namespace gamic {

enum ExitCode : int
{
    kExitOk = 0,
    kExitExpectFailed = 1,
    kExitSetup = 2,
    kExitGameCrash = 3
};

class App
{
public:
    std::string language() const;               // the device's (or the scenario's "locale")
    bool set_language(const std::string& lang); // loads i18n/<lang>.json, re-translates UI documents
    const I18n& i18n() const { return i18n_; }
    void local_time(GamicLocalTime* out) const; // the game's calendar clock (api local_time)
    App();
    ~App();
    int run(const Args& args);
    // Shipping builds link the game in: call before run() instead of loading a dylib.
    void set_static_game(GamicGetGameExportsFn get) { static_game_ = get; }
    // One iteration of the windowed loop (events, ticks, render); false once the app should quit.
    // Browser builds call it from the page's animation-frame loop.
    bool windowed_frame();

    // ---- used by the engine API trampolines (app_api.cpp)
    World& world() { return world_; }
    Serializer& serializer() { return *serializer_; }
    Assets& assets() { return *assets_; }
    Renderer& renderer() { return renderer_; }
    PhysicsWorld& physics() { return *physics_; }
    Audio& audio() { return audio_; }
    Music& music() { return music_; }
    Effects& effects() { return effects_; }
    Fonts& fonts() { return fonts_; }
    UiSystem& ui() { return ui_; }
    void queue_game_command(std::string text) { game_cmds_pending_.push_back(std::move(text)); }
    const std::vector<std::string>& game_commands() const { return game_cmds_; }
    const GamicMouse& mouse_this_tick() const { return mouse_tick_; }
    Platform& platform() { return platform_; }
    Services& services() { return services_; }
    WebSockets& websockets() { return websockets_; }
    Speech& speech() { return speech_; }
    MicMeter& mic() { return mic_; }
    Gamepads& gamepads() { return gamepads_; }
    SDL_Window* window() const { return window_; }
    uint64_t current_tick() const { return tick_; }
    double step_seconds() const { return timestep_.step; }
    // Engine-owned named byte buffers (see GamicEngineAPI blob_*).
    void* blob_alloc(const std::string& name, uint64_t bytes);
    void* blob_get(const std::string& name, uint64_t* bytes);
    void blob_free(const std::string& name);
    std::string assets_dir() const { return assets_dir_; }
    bool api_action(GamicActionId id, int kind) const;
    GamicPointer api_pointer() const;
    const std::vector<GamicInputEvent>& api_input_events() const { return input_events_.current(); }
    bool in_render() const { return in_render_; }
    bool joint_position(GamicEntity e, const char* joint, Vec3& out);
    void set_graphics(const GamicGraphics& g); // app_render.cpp: MSAA, shadows, resolution (game_api.h)
    GamicGraphics graphics() const;            // LimbIK entities: the animated pose, last frame
    // A world point on screen (virtual px) with the camera of the frame being drawn (or the last one drawn);
    // false behind the camera or before any frame was drawn.
    bool world_to_screen(Vec3 p, Vec2& out) const
    {
        if (!view_proj_set_)
        {
            return false;
        }
        const Mat4& m = view_proj_;
        const float x = m.at(0, 0) * p.x + m.at(0, 1) * p.y + m.at(0, 2) * p.z + m.at(0, 3);
        const float y = m.at(1, 0) * p.x + m.at(1, 1) * p.y + m.at(1, 2) * p.z + m.at(1, 3);
        const float w = m.at(3, 0) * p.x + m.at(3, 1) * p.y + m.at(3, 2) * p.z + m.at(3, 3);
        if (w <= 1e-4f)
        {
            return false;
        }
        out = {(x / w * 0.5f + 0.5f) * static_cast<float>(renderer_.width()),
               (0.5f - y / w * 0.5f) * static_cast<float>(renderer_.height())};
        return true;
    }

private:
    // spring bones (assets/skeleton.h): their state per drawn entity, and the sim time of the last render
    std::unordered_map<uint64_t, SpringState> springs_;
    std::vector<std::string> game_cmds_pending_;
    std::vector<std::string> game_cmds_;
    GamicMouse mouse_acc_{}; // mouse motion/wheel accumulated since the last tick, and this
    GamicMouse mouse_tick_{};
    // tick's // game commands: queued, and this tick's
    double springs_time_ = -1;
    // app.cpp
    bool setup(std::string* error);
    void teardown();
    std::string resolve_game_path() const;
    bool register_game_types(bool reloading, std::string* error);
    void init_game(uint64_t seed);
    void set_clock(double epoch, long utc_offset) { clock_start_ = epoch, clock_offset_ = utc_offset; }
    bool reload_game(std::string* error);
    bool tick();
    void sample_keyboard();
    void update_animators(float dt);
    Vec2 window_to_virtual(float x, float y) const;
    int run_windowed();
    void windowed_begin();
    int windowed_end();
    int run_headless();
    void check_golden(const ScenarioScreenshot& shot, std::vector<std::string>& failures);
    int run_serve();
    nlohmann::json dump();
    // Save states (app_state.cpp): the whole running game to a JSON file and back.
    bool save_state(const std::string& path, std::string* error,
                    const std::vector<std::string>* only_blobs = nullptr);
    bool load_state(const std::string& path, std::string* error);
    nlohmann::json observe(int max_entities = 60); // app_observe.cpp: what the player sees (agents)

    // app_api.cpp
    void build_api();

    // app_render.cpp
    void snapshot_transforms();
    GamicTransform interpolated(GamicEntity e, const GamicTransform& cur, float alpha) const;
    bool render_frame(float alpha, const std::string& screenshot_path = {});
    void draw_engine_overlay();
    void update_fly_camera(float dt);

    // app_debug.cpp
    nlohmann::json handle_command(const nlohmann::json& req, int client, bool* deferred);
    void poll_debug_server();
    int run_validate();
    void record_tick();
    void write_recording();

    Args args_;
    GamicGetGameExportsFn static_game_ = nullptr;
    double loop_last_ = 0;
    std::atomic<bool> background_{false}; // app is in the background (mobile): no ticks or GPU work
    bool was_background_ = false;
    enum class Fit
    {
        Letterbox,
        ShortSide,
        Integer
    }; // config/display.json "fit"
    Fit fit_ = Fit::Letterbox;
    bool pixel_text_ = false; // config/display.json "pixel_text"
    bool pixel_ui_ = false;   // config/display.json "pixel_ui"
    int short_side_ = 720;
    bool load_display_config(std::string* error);
    void fit_to_window();
    float resolution_ = 1;
    bool text_active_ = false; // a UI text field has focus: SDL text input on, keyboard actions off   //
                               // GamicGraphics.resolution: share of the window's pixels rendered
    void update_safe_area();
    float safe_[4] = {}; // safe-area insets, virtual px: left, top, right, bottom
    std::string screenshot_request_;
    Scenario scenario_;
    std::string assets_dir_;
    SDL_Window* window_ = nullptr;
    bool sdl_initialized_ = false;
    Renderer renderer_;
    std::unique_ptr<Assets> assets_;
    World world_;
    std::unique_ptr<Serializer> serializer_;
    std::unique_ptr<PhysicsWorld> physics_;
    Audio audio_;
    Music music_;
    Effects effects_;
    Fonts fonts_;
    I18n i18n_;
    std::vector<std::string> fallback_fonts_; // display.json "fallback_fonts" (CJK glyphs)
    UiSystem ui_;
    Platform platform_;
    Services services_;     // ads, game services, cloud store, notifications (platform/services.h)
    bool ad_hold_ = false;  // a full-screen ad is up: ticks and sound wait
    WebSockets websockets_; // game connections: survive hot reload, closed by init_game (reset)
    Speech speech_;         // speech recognition (simulated when headless)
    MicMeter mic_;          // microphone loudness (simulated when headless)
    Gamepads gamepads_;     // connected pads (bindings "Pad:..." in input.json; sticks via the API)
    std::map<std::string, std::vector<uint8_t>> blobs_;
    DebugServer server_;
    Inspector inspector_;

    ActionMap action_map_;
    ActionState actions_;
    std::vector<uint8_t> raw_actions_;
    std::vector<uint8_t> latched_down_;
    std::vector<uint8_t> injected_; // debug-server input injection

    // timestamped events for the game (input_events); windowed timestamps map wall clock -> sim time
    InputEventQueue input_events_;
    double frame_wall_ = 0; // at the end of the last frame's ticks
    double frame_sim_ = 0;
    double sim_time_at(double wall_seconds) const;
    void push_pointer_event(uint32_t kind, uint32_t id, Vec2 pos, double time,
                            uint64_t deliver = InputEventQueue::kByTime);
    void push_action_event(int action, bool down, double time, uint64_t deliver = InputEventQueue::kByTime);
    // pointer (virtual px): raw state from mouse/scenario/debug server, sampled per tick
    Vec2 pointer_pos_;
    bool pointer_raw_ = false;
    bool pointer_latched_ = false;
    bool pointer_down_ = false;
    bool pointer_prev_ = false;
    BackSwipe back_swipe_;   // "Gesture:Back" (input/back_swipe.h)
    bool back_fire_ = false; // a swipe completed: its actions are pressed next tick

    GameModule game_;
    GamicEngineAPI api_{};
    TypeInfo state_type_;
    std::vector<uint8_t> state_;
    uint64_t seed_ = 1;
    // The calendar clock: a start (UTC epoch seconds) + the local UTC offset; advances with simulated time.
    // Windowed: now, at game start. Headless / scenarios: 2026-01-01 12:00 (or the scenario's "clock"),
    // offset 0.
    double clock_start_ = 1767268800.0;
    long clock_offset_ = 0;
    std::string scene_override_;
    uint64_t tick_ = 0;
    FixedTimestep timestep_;
    bool in_render_ = false;
    Mat4 view_proj_;
    std::unordered_map<GamicEntity, std::vector<Mat4>>
        animated_; // LimbIK entities: the pose before IK, last frame

    bool view_proj_set_ = false;

    std::vector<GamicTransform> prev_transforms_; // by entity index
    std::vector<GamicEntity> prev_owner_;

    bool paused_ = false;
    bool step_once_ = false;
    bool quit_ = false;
    bool physics_debug_ = false;
    std::string toast_;
    double toast_until_ = 0;
    float fps_ = 0;

    bool fly_cam_ = false;
    Vec3 fly_pos_{0, 5, 12};
    float fly_yaw_ = 0;
    float fly_pitch_ = -0.3f;
    Vec3 last_cam_pos_;
    Quat last_cam_rot_;

    std::vector<std::pair<int, std::string>> pending_screenshots_; // debug-server replies
    std::vector<std::pair<int, std::string>> pending_window_captures_;
    std::vector<ScenarioInput> recording_;
    std::vector<uint8_t> record_prev_;
};

} // namespace gamic
