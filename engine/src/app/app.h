// The engine's top level. Owns window, renderer, assets, ECS world, physics, audio, input, the
// game module + its state, the debug server and the inspector. Runs one of:
//   windowed (interactive, hot reload) | headless scenario | serve (remote-controlled) | validate
//
// Split across files:
//   app.cpp            run, the game's lifecycle, tick, dumps, the serve loop
//   app_setup.cpp      setup and teardown (window, renderer, subsystems, input, game module, debug tools)
//   app_windowed.cpp   the windowed loop and its events
//   app_display.cpp    display.json, window fit, safe area
//   app_animation.cpp  sprite and skeletal animators
//   app_api.cpp        the engine API table (app_api_platform.cpp: speech, sockets, files, services)
//   app_render.cpp     camera, light, meshes, sprites, the game's render, dev overlays
//   app_scenario.cpp   headless scenarios
//   app_commands.cpp   debug-server commands; app_debug.cpp: the server loop, validate, record
//   app_state.cpp      save states; app_observe.cpp: what the player sees, for agents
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

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_Window;
union SDL_Event;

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
    App();
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Runs the mode the arguments ask for (windowed, scenario, serve, validate) and returns the exit code.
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
    Platform& platform() { return platform_; }
    Services& services() { return services_; }
    WebSockets& websockets() { return websockets_; }
    Speech& speech() { return speech_; }
    MicMeter& mic() { return mic_; }
    Gamepads& gamepads() { return gamepads_; }
    SDL_Window* window() const { return window_; }
    const I18n& i18n() const { return i18n_; }
    uint64_t current_tick() const { return tick_; }
    double step_seconds() const { return timestep_.step; }
    std::string assets_dir() const { return assets_dir_; }
    bool in_render() const { return in_render_; }
    // Queues a game command (debug server "game"): the game reads it next tick.
    void queue_game_command(std::string text) { game_cmds_pending_.push_back(std::move(text)); }
    // This tick's game commands.
    const std::vector<std::string>& game_commands() const { return game_cmds_; }
    // Mouse motion, wheel and buttons this tick.
    const GamicMouse& mouse_this_tick() const { return mouse_tick_; }
    // The device's language (or the scenario's "locale"; "en" in other headless runs).
    std::string language() const;
    // Loads i18n/<lang>.json and re-translates UI documents. False (logged) when the file can't be loaded.
    bool set_language(const std::string& lang);
    // The game's calendar clock (api local_time): advances with simulated time.
    void local_time(GamicLocalTime* out) const;
    // Engine-owned named byte buffers (see GamicEngineAPI blob_*).
    void* blob_alloc(const std::string& name, uint64_t bytes);
    void* blob_get(const std::string& name, uint64_t* bytes);
    void blob_free(const std::string& name);
    // Whether an action is down (kind 0), pressed this tick (1) or released this tick (2). Unknown ids are
    // false (warned once).
    bool api_action(GamicActionId id, int kind) const;
    GamicPointer api_pointer() const;
    const std::vector<GamicInputEvent>& api_input_events() const { return input_events_.current(); }
    // A joint's animated pose, last frame (LimbIK entities). False when the entity or joint has none.
    bool joint_position(GamicEntity entity, const char* joint, Vec3& out);
    void set_graphics(const GamicGraphics& graphics); // app_render.cpp: MSAA, shadows, resolution
    GamicGraphics graphics() const;
    // A world point on screen (virtual px) with the camera of the frame being drawn (or the last one drawn);
    // false behind the camera or before any frame was drawn.
    bool world_to_screen(Vec3 point, Vec2& out) const;

private:
    friend struct DebugCommands; // app_commands.cpp: the debug-server commands
    friend struct ScenarioRun;   // app_scenario.cpp: a headless scenario run

    static double now_seconds(); // wall clock, for the loops and toasts (never the simulation)

    // ---- app_setup.cpp
    bool setup(std::string* error);
    bool create_window(std::string* error);
    bool init_renderer(std::string* error);
    void init_subsystems();
    bool load_input(std::string* error);
    bool load_game(std::string* error);
    bool start_debug(std::string* error);
    void teardown();
    std::string resolve_game_path() const;

    // ---- app.cpp: the game's lifecycle and tick
    bool register_game_types(bool reloading, std::string* error);
    void init_game(uint64_t seed);
    void set_clock(double epoch, long utc_offset)
    {
        clock_start_ = epoch;
        clock_offset_ = utc_offset;
    }
    bool reload_game(std::string* error);
    void after_reload(); // the game's on_reload, logged and toasted
    bool tick();
    void step_actions();
    void sample_pointer();
    nlohmann::json dump();
    int run_serve();

    // ---- app.cpp: timestamped input events (windowed timestamps map wall clock -> sim time)
    double sim_time_at(double wall_seconds) const;
    void push_pointer_event(uint32_t kind, uint32_t id, Vec2 pos, double time,
                            uint64_t deliver = InputEventQueue::kByTime);
    void push_action_event(int action, bool down, double time, uint64_t deliver = InputEventQueue::kByTime);
    // A mouse button (0 left, 1 right, 2 middle) went down or up: held in the mouse state, latched so a click
    // between ticks still presses its "Mouse:" actions, and their timestamped action events.
    void mouse_button(int button, bool down, double time, uint64_t deliver = InputEventQueue::kByTime);

    // ---- app_animation.cpp
    void update_animators(float dt);
    void update_sprite_animators(float dt);
    void update_skeletal_animators(float dt);

    // ---- app_windowed.cpp
    int run_windowed();
    void windowed_begin();
    int windowed_end();
    void sample_keyboard();
    Vec2 window_to_virtual(float x, float y) const;
    void update_text_input();
    void handle_event(const SDL_Event& event);
    void handle_text_event(const SDL_Event& event);
    void handle_pointer_event(const SDL_Event& event, double time);
    void handle_key_event(const SDL_Event& event, double time);
    void handle_gamepad_event(const SDL_Event& event, double time);
    void handle_mouse_state(const SDL_Event& event, double time);
    void handle_dev_hotkey(int scancode);
    void poll_hot_reload();
    bool hold_frame(); // in the background or under an ad: true while the game waits this frame
    void run_frame_ticks();
    void render_and_reply();

    // ---- app_display.cpp
    bool load_display_config(std::string* error);
    bool apply_display_config(const nlohmann::json& config, const std::string& file, std::string* error);
    void fit_to_window();
    void update_safe_area();

    // ---- app_scenario.cpp
    int run_headless();
    void check_golden(const ScenarioScreenshot& shot, std::vector<std::string>& failures);

    // ---- app_state.cpp: save states, the whole running game to a JSON file and back
    bool save_state(const std::string& path, std::string* error,
                    const std::vector<std::string>* only_blobs = nullptr);
    bool load_state(const std::string& path, std::string* error);

    // ---- app_observe.cpp: what the player sees (agents)
    nlohmann::json observe(int max_entities = 60);

    // ---- app_api.cpp
    void build_api();

    // ---- app_render.cpp
    void snapshot_transforms();
    GamicTransform interpolated(GamicEntity entity, const GamicTransform& current, float alpha) const;
    // Draws the world, the game's render and the dev tools for a frame alpha (0..1) of the way from the
    // last tick to the next; with a path, writes a screenshot of it. False if the GPU frame failed.
    bool render_frame(float alpha, const std::string& screenshot_path = {});
    // The meshes of one frame: attachments draw at a joint of their target, so targets keep their pose.
    struct PosedMesh
    {
        Mat4 model;
        const Skeleton* skeleton = nullptr;
        std::vector<Mat4> globals;
    };
    struct MeshFrame
    {
        float alpha = 0;
        float spring_dt = 0; // sim time since the last frame, for spring bones
        std::unordered_map<GamicEntity, PosedMesh> posed;
        std::vector<Mat4> pose; // joint matrices of the mesh being drawn
    };
    void setup_camera(FrameParams& frame, float alpha);
    void find_light(FrameParams& frame);
    void apply_post_process();
    void draw_meshes(float alpha);
    void draw_mesh(GamicEntity entity, const Mat4* place, MeshFrame& frame);
    const std::vector<Mat4>* pose_mesh(GamicEntity entity, const GamicMeshRenderer& mesh,
                                       const GamicTransform& transform, MeshFrame& frame);
    void draw_attachment(GamicEntity entity, MeshFrame& frame);
    void prune_pose_caches();
    void draw_sprites(float alpha);
    void sync_music(float alpha);
    void render_game(float alpha, float time);
    void draw_selection_box();
    InspectorContext inspector_context();
    void draw_engine_overlay();
    void update_fly_camera(float dt);

    // ---- app_commands.cpp, app_debug.cpp
    nlohmann::json handle_command(const nlohmann::json& request, int client, bool* deferred);
    void poll_debug_server();
    // --validate: loads every scene, prefab, scenario and UI document of the game and prints a JSON report.
    struct Validation
    {
        std::string game;
        std::vector<std::string> problems;
        int checked = 0;
        bool belongs(const nlohmann::json& document) const; // no "game", or this game
    };
    int run_validate();
    void validate_scenes(Validation& report);
    void validate_prefabs(Validation& report);
    void validate_scenarios(Validation& report);
    void validate_ui(Validation& report);
    void record_tick();
    void write_recording();

    // ---- configuration
    Args args_;
    GamicGetGameExportsFn static_game_ = nullptr;
    std::string assets_dir_;
    Scenario scenario_;
    std::string scene_override_;
    // config/display.json
    enum class Fit
    {
        Letterbox,
        ShortSide,
        Integer,
        PixelFill
    };
    Fit fit_ = Fit::Letterbox;
    int base_width_ = 0,
        base_height_ = 0; // the configured virtual resolution (Fit::PixelFill grows the width)
    bool pixel_text_ = false;
    bool pixel_ui_ = false;
    std::vector<std::string> fallback_fonts_; // fonts for glyphs the text's own font lacks (CJK)
    int short_side_ = 720;
    float resolution_ = 1; // GamicGraphics.resolution: share of the window's pixels the 3D scene renders
    float safe_[4] = {};   // safe-area insets, virtual px: left, top, right, bottom

    // ---- subsystems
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
    UiSystem ui_;
    Platform platform_;
    Services services_;     // ads, game services, cloud store, notifications (platform/services.h)
    WebSockets websockets_; // game connections: survive hot reload, closed by init_game (reset)
    Speech speech_;         // speech recognition (simulated when headless)
    MicMeter mic_;          // microphone loudness (simulated when headless)
    Gamepads gamepads_;     // connected pads (bindings "Pad:..." in input.json; sticks via the API)
    std::map<std::string, std::vector<uint8_t>> blobs_;
    DebugServer server_;
    Inspector inspector_;

    // ---- the game
    GameModule game_;
    GamicEngineAPI api_{};
    TypeInfo state_type_;
    std::vector<uint8_t> state_;
    uint64_t seed_ = 1;
    uint64_t tick_ = 0;
    FixedTimestep timestep_;
    // The calendar clock: a start (UTC epoch seconds) + the local UTC offset; advances with simulated time.
    // Windowed: now, at game start. Headless / scenarios: 2026-01-01 12:00 (or the scenario's "clock"),
    // offset 0.
    double clock_start_ = 1767268800.0;
    long clock_offset_ = 0;
    std::vector<std::string> game_cmds_pending_; // game commands queued for the next tick
    std::vector<std::string> game_cmds_;         // this tick's

    // ---- input
    ActionMap action_map_;
    ActionState actions_;
    std::vector<uint8_t> raw_actions_;
    std::vector<uint8_t> latched_down_; // pressed since the last tick (a tap between ticks still counts)
    std::vector<uint8_t> injected_;     // debug-server input injection
    InputEventQueue input_events_;
    double frame_wall_ = 0; // wall clock at the end of the last frame's ticks
    double frame_sim_ = 0;  // and the sim time then
    // pointer (virtual px): raw state from mouse/scenario/debug server, sampled per tick
    Vec2 pointer_pos_;
    bool pointer_raw_ = false;
    bool pointer_latched_ = false;
    bool pointer_down_ = false;
    bool pointer_prev_ = false;
    GamicMouse mouse_acc_{};     // mouse motion/wheel accumulated since the last tick
    GamicMouse mouse_tick_{};    // and this tick's
    uint32_t mouse_latched_ = 0; // buttons pressed since the last tick (a click between ticks still counts)
    BackSwipe back_swipe_;       // "Gesture:Back" (input/back_swipe.h)
    bool back_fire_ = false;     // a swipe completed: its actions are pressed next tick
    bool text_active_ = false;   // a UI text field has focus: SDL text input on, keyboard actions off

    // ---- the windowed loop
    double loop_last_ = 0;
    std::atomic<bool> background_{false}; // app is in the background (mobile): no ticks or GPU work
    bool was_background_ = false;
    bool ad_hold_ = false; // a full-screen ad is up: ticks and sound wait
    bool paused_ = false;
    bool step_once_ = false;
    bool quit_ = false;
    bool physics_debug_ = false;
    std::string toast_;
    double toast_until_ = 0;
    float fps_ = 0;
    std::string screenshot_request_;

    // ---- rendering
    bool in_render_ = false;
    Mat4 view_proj_;
    bool view_proj_set_ = false;
    std::vector<GamicTransform> prev_transforms_; // by entity index
    std::vector<GamicEntity> prev_owner_;
    std::unordered_map<GamicEntity, std::vector<Mat4>>
        animated_; // LimbIK entities: the pose before IK, last frame
    // spring bones (assets/skeleton.h): their state per drawn entity, and the sim time of the last render
    std::unordered_map<uint64_t, SpringState> springs_;
    double springs_time_ = -1;
    bool fly_cam_ = false;
    Vec3 fly_pos_{0, 5, 12};
    float fly_yaw_ = 0;
    float fly_pitch_ = -0.3f;
    Vec3 last_cam_pos_;
    Quat last_cam_rot_;

    // ---- debug server and recording
    std::vector<std::pair<int, std::string>> pending_screenshots_; // debug-server replies
    std::vector<std::pair<int, std::string>> pending_window_captures_;
    std::vector<ScenarioInput> recording_;
    std::vector<uint8_t> record_prev_;
};

} // namespace gamic
