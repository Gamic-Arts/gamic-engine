#include "app/app.h"

#include "core/log.h"

#include <gamic/game.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#ifndef GAMIC_DEFAULT_ASSET_DIR
#define GAMIC_DEFAULT_ASSET_DIR "assets"
#endif
#ifndef GAMIC_DEFAULT_GAME
#define GAMIC_DEFAULT_GAME "testbed"
#endif
#ifndef GAMIC_SHADER_DIR
#define GAMIC_SHADER_DIR "engine/shaders"
#endif

namespace gamic {
namespace fs = std::filesystem;

namespace {
double now_seconds() { return static_cast<double>(SDL_GetTicksNS()) * 1e-9; }

bool write_text_file(const std::string& path, const std::string& text) {
    std::error_code ec;
    auto parent = fs::path(path).parent_path();
    if (!parent.empty()) fs::create_directories(parent, ec);
    std::ofstream out(path);
    out << text;
    return static_cast<bool>(out);
}

const GamicTypeDesc* const kBuiltinTypes[] = {
    &type_desc<GamicTransform>(),    &type_desc<GamicSprite>(),    &type_desc<GamicMeshRenderer>(),
    &type_desc<GamicCamera>(),       &type_desc<GamicDirectionalLight>(), &type_desc<GamicRigidBody>(),
    &type_desc<GamicCharacterController>(), &type_desc<GamicAnimator>(), &type_desc<GamicPostProcess>(),
    &type_desc<GamicParticleEmitter>(), &type_desc<GamicTrail>(),
};
} // namespace

App::App() = default;
App::~App() = default;

// SDL_TOUCH_MOUSEID without its C-style cast: mouse events synthesized from touches (we use the finger events).
constexpr SDL_MouseID kTouchMouse = static_cast<SDL_MouseID>(-1);

double App::sim_time_at(double wall_seconds) const {
    if (paused_) return static_cast<double>(tick_) * timestep_.step; // delivered on the next stepped tick
    return frame_sim_ + std::max(0.0, wall_seconds - frame_wall_);
}

void App::push_pointer_event(uint32_t kind, uint32_t id, Vec2 pos, double time, uint64_t deliver) {
    GamicInputEvent ev{};
    ev.kind = kind;
    ev.pointer_id = id;
    ev.position = pos;
    ev.time = time;
    input_events_.push(ev, deliver);
}

void App::push_action_event(int action, bool down, double time, uint64_t deliver) {
    GamicInputEvent ev{};
    ev.kind = down ? GAMIC_ACTION_DOWN : GAMIC_ACTION_UP;
    ev.action = action_id(action_map_.name(action).c_str());
    ev.time = time;
    input_events_.push(ev, deliver);
}

GamicPointer App::api_pointer() const {
    return {pointer_pos_, pointer_down_, pointer_down_ && !pointer_prev_, !pointer_down_ && pointer_prev_};
}

Vec2 App::window_to_virtual(float x, float y) const {
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window_, &pw, &ph);
    float density = SDL_GetWindowPixelDensity(window_);
    float W = static_cast<float>(renderer_.width()), H = static_cast<float>(renderer_.height());
    float scale = std::min(static_cast<float>(pw) / W, static_cast<float>(ph) / H);
    float ox = (static_cast<float>(pw) - W * scale) * 0.5f, oy = (static_cast<float>(ph) - H * scale) * 0.5f;
    return {(x * density - ox) / scale, (y * density - oy) / scale};
}

void App::update_animators(float dt) {
    const GamicComponentId ids[] = {component_id<GamicAnimator>(), component_id<GamicMeshRenderer>()};
    for (GamicEntity e : world_.query(ids, 2)) {
        auto& an = *static_cast<GamicAnimator*>(world_.get(e, ids[0]));
        auto& mr = *static_cast<GamicMeshRenderer*>(world_.get(e, ids[1]));
        const Skeleton* sk = assets_->skeleton(mr.mesh.id);
        if (!sk || !an.clip[0] || !an.playing) continue;
        const AnimClip* clip = sk->clip(an.clip);
        if (!clip) {
            static std::vector<std::string> warned;
            std::string key = world_.name(e) + "/" + an.clip;
            if (std::find(warned.begin(), warned.end(), key) == warned.end()) {
                warned.push_back(key);
                GAMIC_WARN("anim", "entity %s: no clip \"%s\" in %s (clips: %s)", world_.name(e).c_str(), an.clip,
                          assets_->path_of(GAMIC_FIELD_MESH, mr.mesh.id).c_str(), sk->clip_names().c_str());
            }
            continue;
        }
        if (clip->duration <= 0) continue;
        an.time += dt * an.speed;
        if (an.loop) {
            an.time = std::fmod(an.time, clip->duration);
            if (an.time < 0) an.time += clip->duration;
        } else if (an.time >= clip->duration || an.time <= 0) {
            an.time = std::clamp(an.time, 0.0f, clip->duration);
            an.playing = false;
        }
    }
}

bool App::api_action(GamicActionId id, int kind) const {
    int idx = action_map_.index_of(id);
    if (idx < 0) {
        static std::vector<GamicActionId> warned;
        if (std::find(warned.begin(), warned.end(), id) == warned.end()) {
            warned.push_back(id);
            GAMIC_WARN("input", "game queried unknown action id 0x%08x — is it defined in config/input.json?", id);
        }
        return false;
    }
    return kind == 0 ? actions_.down(idx) : kind == 1 ? actions_.pressed(idx) : actions_.released(idx);
}

// ---- Setup ------------------------------------------------------------------------------------
std::string App::resolve_game_path() const {
    std::string g = args_.game.empty() ? (scenario_.game.empty() ? GAMIC_DEFAULT_GAME : scenario_.game) : args_.game;
    if (g.find('/') != std::string::npos || (g.size() > 6 && g.substr(g.size() - 6) == ".dylib")) return g;
    const char* base = SDL_GetBasePath();
    return (fs::path(base ? base : "") / ("libgame_" + g + ".dylib")).string();
}

bool App::setup(std::string* error) {
    assets_dir_ = args_.assets_dir.empty() ? GAMIC_DEFAULT_ASSET_DIR : args_.assets_dir;
    physics_debug_ = args_.physics_debug;
    GAMIC_INFO("engine", "assets: %s", assets_dir_.c_str());

    // The GPU API needs the video subsystem even when no window is created (headless).
    if (!SDL_Init(args_.no_gpu ? 0 : SDL_INIT_VIDEO)) {
        *error = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }
    sdl_initialized_ = true;
    if (!args_.headless) {
        window_ = SDL_CreateWindow("gamic", args_.width, args_.height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_METAL);
        if (!window_) {
            *error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
            return false;
        }
    }

    RendererDesc rd;
    rd.width = args_.width;
    rd.height = args_.height;
    rd.use_gpu = !args_.no_gpu;
    rd.debug_gpu = args_.gpu_debug;
    rd.window = window_;
    rd.shader_dir = GAMIC_SHADER_DIR;
    std::string render_error;
    if (!renderer_.init(rd, &render_error)) {
        // Only a missing GPU may degrade to the null renderer; shader/pipeline errors are real bugs.
        if (!args_.headless || renderer_.has_gpu()) {
            *error = render_error;
            return false;
        }
        GAMIC_WARN("render", "%s — falling back to null renderer (no screenshots)", render_error.c_str());
        renderer_.shutdown();
        rd.use_gpu = false;
        renderer_.init(rd, nullptr);
    }

    assets_ = std::make_unique<Assets>(renderer_, assets_dir_);
    serializer_ = std::make_unique<Serializer>(world_, *assets_, assets_dir_);
    physics_ = std::make_unique<PhysicsWorld>();
    audio_.init(!args_.headless && args_.audio);
    music_.attach(&audio_);
    fonts_.attach(&renderer_, assets_->reserve_texture("internal:font-atlas"));

    for (const GamicTypeDesc* d : kBuiltinTypes)
        if (!world_.register_type(type_from_desc(*d, true), nullptr, error)) return false;

    std::string input_path = (fs::path(assets_dir_) / "config" / "input.json").string();
    if (!action_map_.load_file(input_path, error)) return false;
    actions_.resize(action_map_.count());
    raw_actions_.assign(action_map_.count(), 0);
    latched_down_.assign(action_map_.count(), 0);
    injected_.assign(action_map_.count(), 0);

    build_api();
    install_crash_guard();
    std::string game_path = resolve_game_path();
    if (!game_.load(game_path, error)) return false;
    if (!register_game_types(false, error)) return false;
    GAMIC_INFO("host", "loaded game \"%s\" from %s (state %u bytes, %u component types)", game_.exports()->name,
              game_path.c_str(), state_type_.size, game_.exports()->component_count);

    if (window_ && renderer_.has_gpu())
        inspector_.init(window_, renderer_.device(), renderer_.swapchain_format());
    renderer_.set_overlay([this](const wgpu::RenderPassEncoder& pass) { inspector_.draw(pass); });

    int port = args_.port >= 0 ? args_.port : ((!args_.headless || args_.serve) ? 7777 : 0);
    if (port > 0) {
        std::string err;
        if (!server_.start(port, &err)) {
            if (args_.serve) {
                *error = err;
                return false;
            }
            GAMIC_WARN("debug", "%s — debug server disabled", err.c_str());
        }
    }
    return true;
}

void App::teardown() {
    server_.stop();
    inspector_.shutdown();
    music_.clear();
    world_.clear();
    if (physics_) physics_->reset();
    audio_.shutdown();
    renderer_.shutdown();
    if (window_) SDL_DestroyWindow(window_);
    window_ = nullptr;
    if (sdl_initialized_) SDL_Quit();
    sdl_initialized_ = false;
}

int App::run(const Args& args) {
    args_ = args;
    if (!args_.scenario.empty()) {
        std::string error;
        if (!load_scenario(args_.scenario, scenario_, &error)) {
            GAMIC_ERROR("scenario", "%s", error.c_str());
            return kExitSetup;
        }
    }
    std::string error;
    if (!setup(&error)) {
        GAMIC_ERROR("engine", "%s", error.c_str());
        teardown();
        return kExitSetup;
    }
    int code = args_.validate ? run_validate() : args_.serve ? run_serve() : args_.headless ? run_headless() : run_windowed();
    teardown();
    return code;
}

// ---- Game lifecycle ---------------------------------------------------------------------------
bool App::register_game_types(bool reloading, std::string* error) {
    const GamicGameExports* ex = game_.exports();
    TypeInfo st = type_from_desc(*ex->state_type, false);
    if (!reloading || state_.empty()) {
        state_ = st.defaults;
    } else if (st.layout_hash != state_type_.layout_hash) {
        std::vector<uint8_t> migrated = st.defaults;
        migrate_instance(state_type_, state_.data(), st, migrated.data());
        std::string notes;
        for (const auto& n : describe_layout_change(state_type_, st)) notes += " " + n;
        GAMIC_WARN("host", "game state %s layout changed, migrated:%s", st.name.c_str(), notes.c_str());
        state_ = std::move(migrated);
    }
    state_type_ = std::move(st);
    if (state_.size() < 1) state_.resize(1);

    for (uint32_t i = 0; i < ex->component_count; ++i) {
        std::vector<std::string> notes;
        TypeInfo t = type_from_desc(*ex->components[i], false);
        if (!world_.register_type(t, &notes, error)) return false;
        if (!notes.empty()) {
            std::string s;
            for (const auto& n : notes) s += " " + n;
            GAMIC_WARN("host", "component %s layout changed, migrated:%s", t.name.c_str(), s.c_str());
        }
    }
    return true;
}

void App::init_game(uint64_t seed) {
    seed_ = seed;
    tick_ = 0;
    log_set_tick(0);
    world_.clear();
    physics_->reset();
    music_.clear();
    blobs_.clear();
    input_events_.clear();
    effects_.reset();
    state_ = state_type_.defaults;
    if (state_.empty()) state_.resize(1);
    prev_owner_.clear();
    recording_.clear();
    record_prev_.assign(action_map_.count(), 0);
    std::fill(raw_actions_.begin(), raw_actions_.end(), 0);
    actions_.resize(action_map_.count());
    GamicInitInfo info{seed, scene_override_.empty() ? nullptr : scene_override_.c_str()};
    const GamicGameExports* ex = game_.exports();
    game_.guarded("init", [&] { ex->init(state_.data(), &api_, &info); });
}

bool App::reload_game(std::string* error) {
    if (!game_.reload(error)) return false;
    if (!register_game_types(true, error)) return false;
    const GamicGameExports* ex = game_.exports();
    game_.guarded("on_reload", [&] { ex->on_reload(state_.data(), &api_); });
    GAMIC_INFO("host", "game reloaded (generation %d)", game_.generation());
    toast_ = "game reloaded";
    toast_until_ = now_seconds() + 2.0;
    return true;
}

bool App::tick() {
    snapshot_transforms();
    actions_.step(raw_actions_);
    pointer_prev_ = pointer_down_;
    pointer_down_ = pointer_raw_ || pointer_latched_;
    pointer_latched_ = false;
    record_tick();
    input_events_.begin_tick(tick_, timestep_.step, [&](double t) { return music_.time_at(t, timestep_.step); });
    GamicFrameInfo fi{tick_, timestep_.step, static_cast<double>(tick_) * timestep_.step, renderer_.width(),
                     renderer_.height()};
    const GamicGameExports* ex = game_.exports();
    if (!game_.guarded("update", [&] { ex->update(state_.data(), &api_, &fi); })) return false;
    update_animators(static_cast<float>(timestep_.step));
    effects_.step(world_, timestep_.step, static_cast<double>(tick_ + 1) * timestep_.step);
    physics_->step(world_, static_cast<float>(timestep_.step));
    log_set_tick(++tick_);
    return true;
}

nlohmann::json App::dump() {
    nlohmann::json j;
    j["tick"] = tick_;
    j["game"] = game_.exports() ? game_.exports()->name : "";
    j["state"] = serializer_->instance_to_json(state_type_, state_.data());
    j["entities"] = serializer_->world_to_json();
    if (nlohmann::json m = music_.status(tick_, timestep_.step); !m.is_null()) j["music"] = m;
    if (!blobs_.empty()) {
        nlohmann::json b = nlohmann::json::object();
        for (const auto& [name, bytes] : blobs_) b[name] = bytes.size();
        j["blobs"] = b;
    }
    return j;
}

// ---- Windowed ---------------------------------------------------------------------------------
void App::sample_keyboard() {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    bool block = fly_cam_ || inspector_.wants_keyboard();
    for (int a = 0; a < action_map_.count(); ++a) {
        bool down = latched_down_[a] != 0 || injected_[a] != 0;
        if (!block)
            for (int sc : action_map_.scancodes(a)) down = down || keys[sc];
        raw_actions_[a] = down ? 1 : 0;
    }
    std::fill(latched_down_.begin(), latched_down_.end(), 0);
}

int App::run_windowed() {
    scene_override_ = args_.scene;
    init_game(args_.seed.value_or(1));
    double last = now_seconds();
    std::string screenshot_request;

    while (!quit_) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (inspector_.process_event(e)) continue;
            if (e.type == SDL_EVENT_QUIT) quit_ = true;
            const double ev_time = sim_time_at(static_cast<double>(e.common.timestamp) * 1e-9);
            if (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which != kTouchMouse) {
                pointer_pos_ = window_to_virtual(e.motion.x, e.motion.y);
                if (pointer_raw_) push_pointer_event(GAMIC_POINTER_MOVE, 0, pointer_pos_, ev_time);
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && !fly_cam_ &&
                e.button.which != kTouchMouse) {
                pointer_pos_ = window_to_virtual(e.button.x, e.button.y);
                pointer_raw_ = pointer_latched_ = true;
                push_pointer_event(GAMIC_POINTER_DOWN, 0, pointer_pos_, ev_time);
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && e.button.which != kTouchMouse &&
                pointer_raw_) {
                pointer_raw_ = false;
                push_pointer_event(GAMIC_POINTER_UP, 0, window_to_virtual(e.button.x, e.button.y), ev_time);
            }
            if (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION || e.type == SDL_EVENT_FINGER_UP) {
                int ww = 0, wh = 0;
                SDL_GetWindowSize(window_, &ww, &wh);
                const Vec2 p = window_to_virtual(e.tfinger.x * static_cast<float>(ww), e.tfinger.y * static_cast<float>(wh));
                const auto id = static_cast<uint32_t>(e.tfinger.fingerID) | 1u; // never 0 (= mouse)
                const uint32_t kind = e.type == SDL_EVENT_FINGER_DOWN ? GAMIC_POINTER_DOWN
                                      : e.type == SDL_EVENT_FINGER_UP ? GAMIC_POINTER_UP
                                                                      : GAMIC_POINTER_MOVE;
                push_pointer_event(kind, id, p, ev_time);
                pointer_pos_ = p;
                if (kind == GAMIC_POINTER_DOWN) pointer_raw_ = pointer_latched_ = true;
                if (kind == GAMIC_POINTER_UP) pointer_raw_ = false;
            }
            if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && !e.key.repeat && !fly_cam_ &&
                !inspector_.wants_keyboard())
                for (int a = 0; a < action_map_.count(); ++a)
                    for (int sc : action_map_.scancodes(a))
                        if (sc == static_cast<int>(e.key.scancode)) push_action_event(a, e.type == SDL_EVENT_KEY_DOWN, ev_time);
            if (e.type == SDL_EVENT_MOUSE_MOTION && fly_cam_ && (e.motion.state & SDL_BUTTON_RMASK)) {
                fly_yaw_ -= e.motion.xrel * 0.004f;
                fly_pitch_ = clampf(fly_pitch_ - e.motion.yrel * 0.004f, -1.5f, 1.5f);
            }
            if (e.type != SDL_EVENT_KEY_DOWN || e.key.repeat) continue;
            switch (e.key.scancode) {
            case SDL_SCANCODE_ESCAPE: quit_ = true; break;
            case SDL_SCANCODE_P: paused_ = !paused_; break;
            case SDL_SCANCODE_PERIOD: step_once_ = true; break;
            case SDL_SCANCODE_F1: inspector_.toggle(); break;
            case SDL_SCANCODE_F2:
                fly_cam_ = !fly_cam_;
                if (fly_cam_) {
                    fly_pos_ = last_cam_pos_;
                    Vec3 f = rotate(last_cam_rot_, {0, 0, -1});
                    fly_yaw_ = std::atan2(-f.x, -f.z);
                    fly_pitch_ = std::asin(clampf(f.y, -1, 1));
                }
                break;
            case SDL_SCANCODE_F3: physics_debug_ = !physics_debug_; break;
            case SDL_SCANCODE_F6:
                init_game(seed_);
                toast_ = "state reset", toast_until_ = now_seconds() + 2.0;
                break;
            case SDL_SCANCODE_F12: screenshot_request = "out/screenshots/tick_" + std::to_string(tick_) + ".png"; break;
            case SDL_SCANCODE_F5: {
                std::string err;
                if (!reload_game(&err)) GAMIC_ERROR("host", "reload failed: %s", err.c_str());
                break;
            }
            default: break;
            }
            for (int a = 0; a < action_map_.count(); ++a)
                for (int sc : action_map_.scancodes(a))
                    if (sc == static_cast<int>(e.key.scancode) && !fly_cam_) latched_down_[a] = 1;
        }

        if (args_.hot_reload) {
            std::string err;
            if (game_.poll_reload(&err)) {
                if (!register_game_types(true, &err)) GAMIC_ERROR("host", "%s", err.c_str());
                const GamicGameExports* ex = game_.exports();
                game_.guarded("on_reload", [&] { ex->on_reload(state_.data(), &api_); });
                GAMIC_INFO("host", "game reloaded (generation %d)", game_.generation());
                toast_ = "game reloaded", toast_until_ = now_seconds() + 2.0;
            } else if (!err.empty()) {
                GAMIC_ERROR("host", "hot reload failed: %s", err.c_str());
            }
            renderer_.poll_shader_reload();
        }
        poll_debug_server();

        double now = now_seconds();
        double dt = std::min(now - last, 0.25);
        last = now;
        if (dt > 0) fps_ = fps_ * 0.95f + static_cast<float>(1.0 / dt) * 0.05f;
        if (fly_cam_) update_fly_camera(static_cast<float>(dt));

        int steps = 0;
        if (!paused_) steps = timestep_.advance(dt);
        else if (step_once_) steps = 1;
        step_once_ = false;
        for (int s = 0; s < steps && !game_.faulted(); ++s) {
            sample_keyboard();
            tick();
        }
        frame_wall_ = now;
        frame_sim_ = static_cast<double>(tick_) * timestep_.step + (paused_ ? 0.0 : timestep_.accumulator);
        audio_.update();

        std::string shot = screenshot_request;
        if (shot.empty() && !pending_screenshots_.empty()) shot = pending_screenshots_.front().second;
        bool ok = render_frame(paused_ ? 1.0f : timestep_.alpha(), shot);
        for (auto& [client, path] : pending_screenshots_)
            server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}});
        if (pending_screenshots_.size() > 1)
            GAMIC_WARN("debug", "multiple screenshots requested in one frame; only the first path was written");
        pending_screenshots_.clear();
        for (auto& [client, path] : pending_window_captures_)
            server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}, {"window", true}});
        pending_window_captures_.clear();
        screenshot_request.clear();

        char title[160];
        std::snprintf(title, sizeof(title), "gamic — %s — tick %llu%s%s%s", game_.exports()->name,
                      static_cast<unsigned long long>(tick_), paused_ ? " [paused]" : "",
                      game_.faulted() ? " [CRASHED]" : "", args_.record.empty() ? "" : " [REC]");
        SDL_SetWindowTitle(window_, title);
    }
    write_recording();
    return kExitOk;
}

// ---- Serve (headless, remote-controlled) ------------------------------------------------------
int App::run_serve() {
    scene_override_ = args_.scene;
    init_game(args_.seed.value_or(1));
    paused_ = true;
    double last = now_seconds();
    GAMIC_INFO("serve", "serving \"%s\" on port %d (paused; send {\"cmd\":\"step\"} or \"resume\")",
              game_.exports()->name, server_.port());
    while (!quit_) {
        poll_debug_server();
        double now = now_seconds();
        double dt = std::min(now - last, 0.25);
        last = now;
        if (!paused_)
            for (int s = timestep_.advance(dt); s > 0 && !game_.faulted(); --s) {
                std::copy(injected_.begin(), injected_.end(), raw_actions_.begin());
                tick();
            }
        if (!pending_screenshots_.empty()) {
            for (auto& [client, path] : pending_screenshots_) {
                bool ok = render_frame(1.0f, path) && renderer_.has_gpu();
                server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}});
            }
            pending_screenshots_.clear();
        }
        SDL_Delay(paused_ ? 2 : 1);
    }
    return kExitOk;
}

// ---- Headless scenario ------------------------------------------------------------------------
// Compares a scenario screenshot with its golden image (or replaces the golden with --update-goldens).
void App::check_golden(const ScenarioScreenshot& shot, std::vector<std::string>& failures) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (args_.update_goldens || !fs::exists(shot.golden, ec)) {
        fs::create_directories(fs::path(shot.golden).parent_path(), ec);
        fs::copy_file(shot.path, shot.golden, fs::copy_options::overwrite_existing, ec);
        if (ec) failures.push_back("cannot write golden " + shot.golden + ": " + ec.message());
        else GAMIC_INFO("scenario", "golden %s %s", args_.update_goldens ? "updated:" : "created (was missing):",
                        shot.golden.c_str());
        return;
    }
    std::string diff_path = fs::path(shot.path).replace_extension(".diff.png").string();
    ImageDiff d = compare_images(shot.path, shot.golden, diff_path);
    char buf[512];
    if (!d.ok) {
        std::snprintf(buf, sizeof(buf), "screenshot %s vs golden %s: %s", shot.path.c_str(), shot.golden.c_str(),
                      d.error.c_str());
        failures.push_back(buf);
    } else if (d.mean_diff > shot.max_mean_diff || d.changed_frac > shot.max_changed_frac) {
        std::snprintf(buf, sizeof(buf),
                      "screenshot %s differs from golden %s: mean diff %.2f (max %.2f), %.2f%% pixels changed "
                      "(max %.2f%%). Red pixels in %s. If the change is intended, rerun with --update-goldens.",
                      shot.path.c_str(), shot.golden.c_str(), static_cast<double>(d.mean_diff),
                      static_cast<double>(shot.max_mean_diff), static_cast<double>(d.changed_frac) * 100.0,
                      static_cast<double>(shot.max_changed_frac) * 100.0, diff_path.c_str());
        failures.push_back(buf);
    } else {
        fs::remove(diff_path, ec);
        GAMIC_INFO("scenario", "%s matches golden (mean diff %.2f, %.3f%% changed)", shot.path.c_str(),
                   static_cast<double>(d.mean_diff), static_cast<double>(d.changed_frac) * 100.0);
    }
}

int App::run_headless() {
    Scenario& sc = scenario_;
    if (args_.frames) sc.frames = *args_.frames;
    if (args_.seed) sc.seed = *args_.seed;
    if (!args_.dump_state.empty()) sc.dump_state = args_.dump_state;
    if (!args_.scene.empty()) sc.scene = args_.scene;
    for (const auto& s : args_.screenshots) sc.screenshots.push_back(s);
    scene_override_ = sc.scene;

    struct Event {
        uint64_t frame; // tick it is delivered to
        int action;     // -1 = pointer event
        bool down;
        Vec2 pos;
        double time;    // when it happened (s)
        bool move;
    };
    std::vector<Event> events;
    for (const auto& in : sc.input) {
        const double time = in.time >= 0 ? in.time : static_cast<double>(in.frame) * timestep_.step;
        const uint64_t deliver = in.deliver_frame >= 0 ? static_cast<uint64_t>(in.deliver_frame) : in.frame;
        if (in.has_pointer) {
            events.push_back({deliver, -1, in.down, {in.pointer_x, in.pointer_y}, time, in.move});
            continue;
        }
        int idx = action_map_.index_of_name(in.action);
        if (idx < 0) {
            std::string known;
            for (int a = 0; a < action_map_.count(); ++a) known += (a ? ", " : "") + action_map_.name(a);
            GAMIC_ERROR("scenario", "unknown action \"%s\" at frame %llu (known: %s)", in.action.c_str(),
                       static_cast<unsigned long long>(in.frame), known.c_str());
            return kExitSetup;
        }
        events.push_back({deliver, idx, in.down, {}, time, false});
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.frame < b.frame; });

    if (!sc.description.empty()) GAMIC_INFO("scenario", "%s", sc.description.c_str());
    GAMIC_INFO("scenario", "game \"%s\", %llu ticks, seed %llu%s%s", game_.exports()->name,
              static_cast<unsigned long long>(sc.frames), static_cast<unsigned long long>(sc.seed),
              sc.scene.empty() ? "" : ", scene ", sc.scene.c_str());

    init_game(sc.seed);
    std::vector<std::string> written;
    std::vector<std::string> failures;
    bool screenshot_failed = false;
    size_t next_event = 0;
    std::vector<uint8_t> script(action_map_.count(), 0);

    for (uint64_t f = 0; f <= sc.frames && !game_.faulted(); ++f) {
        std::vector<ScenarioExpect> now;
        for (const auto& x : sc.expect)
            if (x.frame == static_cast<int64_t>(f) && f != sc.frames) now.push_back(x);
        if (!now.empty())
            for (auto& m : evaluate_expectations(now, dump())) failures.push_back("[frame " + std::to_string(f) + "] " + m);
        for (const auto& shot : sc.screenshots) {
            if (shot.frame != f) continue;
            if (!render_frame(1.0f, shot.path)) {
                screenshot_failed = true;
            } else if (renderer_.has_gpu()) {
                written.push_back(shot.path);
                if (!shot.golden.empty()) check_golden(shot, failures);
            }
        }
        while (next_event < events.size() && events[next_event].frame == f) {
            const Event& ev = events[next_event++];
            if (ev.action >= 0) {
                script[ev.action] = ev.down ? 1 : 0;
                push_action_event(ev.action, ev.down, ev.time, ev.frame);
            } else if (ev.move) {
                pointer_pos_ = ev.pos;
                push_pointer_event(GAMIC_POINTER_MOVE, 0, ev.pos, ev.time, ev.frame);
            } else {
                pointer_pos_ = ev.pos;
                pointer_raw_ = ev.down;
                if (ev.down) pointer_latched_ = true;
                push_pointer_event(ev.down ? GAMIC_POINTER_DOWN : GAMIC_POINTER_UP, 0, ev.pos, ev.time, ev.frame);
            }
        }
        if (f == sc.frames) break;
        raw_actions_ = script;
        tick();
    }

    nlohmann::json summary;
    summary["game"] = game_.exports()->name;
    summary["ticks"] = tick_;
    summary["seed"] = sc.seed;
    summary["renderer"] = renderer_.has_gpu() ? "gpu" : "null";
    summary["screenshots"] = written;
    summary["sounds_played"] = audio_.plays();
    if (renderer_.has_gpu() && !written.empty()) {
        const Renderer::Stats& st = renderer_.last_stats();
        summary["render"] = {{"meshes", st.meshes}, {"mesh_batches", st.mesh_batches}, {"draw_calls", st.draw_calls},
                             {"sprites", st.sprites}, {"fx_quads", st.fx_quads}};
    }
    if (game_.faulted()) {
        summary["result"] = "crash";
        summary["error"] = game_.fault_message();
        std::cout << summary.dump() << std::endl;
        return kExitGameCrash;
    }

    nlohmann::json state = dump();
    if (!sc.dump_state.empty()) {
        if (write_text_file(sc.dump_state, state.dump(2) + "\n")) {
            GAMIC_INFO("scenario", "state written: %s", sc.dump_state.c_str());
            summary["dump_state"] = sc.dump_state;
        } else {
            GAMIC_ERROR("scenario", "failed to write %s", sc.dump_state.c_str());
        }
    }
    std::vector<ScenarioExpect> final_expects;
    for (const auto& x : sc.expect)
        if (x.frame < 0 || x.frame == static_cast<int64_t>(sc.frames)) final_expects.push_back(x);
    for (auto& m : evaluate_expectations(final_expects, state)) failures.push_back(m);
    for (const auto& msg : failures) GAMIC_ERROR("expect", "%s", msg.c_str());
    summary["expectations"] = sc.expect.size();
    summary["failures"] = failures;
    int code = !failures.empty() ? kExitExpectFailed : screenshot_failed ? kExitSetup : kExitOk;
    summary["result"] = code == kExitOk ? "pass" : "fail";
    std::cout << summary.dump() << std::endl;
    return code;
}

} // namespace gamic
