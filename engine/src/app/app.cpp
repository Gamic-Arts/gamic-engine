#include "app/app.h"

#include "core/log.h"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_set>

#ifndef VIBE_DEFAULT_ASSET_DIR
#define VIBE_DEFAULT_ASSET_DIR "assets"
#endif

namespace vibe {
namespace fs = std::filesystem;

// ---- Engine API trampolines (C function pointers -> App) --------------------------------------
namespace {
App* g_app = nullptr;

void api_log(VibeLogLevel level, const char* message) {
    log_message(static_cast<LogLevel>(std::clamp(static_cast<int>(level), 0, 3)), "game", message ? message : "");
}
bool api_action_down(VibeActionId id) { return g_app->api_action(id, 0); }
bool api_action_pressed(VibeActionId id) { return g_app->api_action(id, 1); }
bool api_action_released(VibeActionId id) { return g_app->api_action(id, 2); }
VibeTexture api_load_texture(const char* path) { return g_app->api_load_texture(path); }
void api_set_camera(const VibeCamera2D* cam) {
    if (cam) g_app->renderer().set_camera(*cam);
}
void api_set_clear_color(VibeColor c) { g_app->renderer().set_clear_color(c); }
void api_draw_sprite(const VibeSprite* s) {
    if (s) g_app->renderer().draw_sprite(*s);
}
void api_draw_text(VibeVec2 p, float scale, VibeColor c, const char* text) {
    g_app->renderer().draw_text(p, scale, c, text);
}

double now_seconds() { return static_cast<double>(SDL_GetTicksNS()) * 1e-9; }

bool write_text_file(const std::string& path, const std::string& text) {
    std::error_code ec;
    auto parent = fs::path(path).parent_path();
    if (!parent.empty()) fs::create_directories(parent, ec);
    std::ofstream out(path);
    out << text;
    return static_cast<bool>(out);
}
} // namespace

bool App::api_action(VibeActionId id, int kind) const {
    int idx = action_map_.index_of(id);
    if (idx < 0) {
        static std::unordered_set<VibeActionId> warned;
        if (warned.insert(id).second)
            VIBE_WARN("input", "game queried unknown action id 0x%08x — is it defined in config/input.json?", id);
        return false;
    }
    switch (kind) {
    case 0: return actions_.down(idx);
    case 1: return actions_.pressed(idx);
    default: return actions_.released(idx);
    }
}

VibeTexture App::api_load_texture(const char* path) {
    if (!path) return 0;
    return renderer_.load_texture((fs::path(assets_dir_) / path).string(), path);
}

// ---- Setup ------------------------------------------------------------------------------------
bool App::setup(const Args& args, std::string* error) {
    args_ = args;
    g_app = this;
    assets_dir_ = args.assets_dir.empty() ? VIBE_DEFAULT_ASSET_DIR : args.assets_dir;
    VIBE_INFO("engine", "assets: %s", assets_dir_.c_str());

    // The GPU API needs the video subsystem even when no window is created (headless).
    if (!SDL_Init(args.no_gpu ? 0 : SDL_INIT_VIDEO)) {
        *error = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }
    sdl_initialized_ = true;

    if (!args.headless) {
        window_ = SDL_CreateWindow("vibe", args.width, args.height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window_) {
            *error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
            return false;
        }
    }

    RendererDesc rd;
    rd.width = args.width;
    rd.height = args.height;
    rd.use_gpu = !args.no_gpu;
    rd.debug_gpu = args.gpu_debug;
    rd.window = window_;
    std::string render_error;
    if (!renderer_.init(rd, &render_error)) {
        if (!args.headless) {
            *error = render_error;
            return false;
        }
        VIBE_WARN("render", "%s — falling back to null renderer (no screenshots)", render_error.c_str());
        renderer_.shutdown();
        rd.use_gpu = false;
        renderer_.init(rd, nullptr);
    }

    std::string input_path = (fs::path(assets_dir_) / "config" / "input.json").string();
    if (!action_map_.load_file(input_path, error)) return false;
    actions_.resize(action_map_.count());
    raw_actions_.assign(action_map_.count(), 0);
    latched_down_.assign(action_map_.count(), 0);

    api_.api_version = VIBE_ENGINE_API_VERSION;
    api_.log = api_log;
    api_.action_down = api_action_down;
    api_.action_pressed = api_action_pressed;
    api_.action_released = api_action_released;
    api_.load_texture = vibe::api_load_texture;
    api_.set_camera = api_set_camera;
    api_.set_clear_color = api_set_clear_color;
    api_.draw_sprite = api_draw_sprite;
    api_.draw_text = api_draw_text;

    std::string game_path = args.game_path;
    if (game_path.empty()) {
        const char* base = SDL_GetBasePath();
        game_path = (fs::path(base ? base : "") / "libgame.dylib").string();
    }
    install_crash_guard();
    if (!game_.load(game_path, error)) return false;
    VIBE_INFO("host", "loaded game %s (state v%u, %zu bytes)", game_path.c_str(), game_.exports()->state_version,
              game_.exports()->state_size);
    return true;
}

void App::teardown() {
    renderer_.shutdown();
    if (window_) SDL_DestroyWindow(window_);
    window_ = nullptr;
    if (sdl_initialized_) SDL_Quit();
    sdl_initialized_ = false;
}

int App::run(const Args& args) {
    std::string error;
    if (!setup(args, &error)) {
        VIBE_ERROR("engine", "%s", error.c_str());
        teardown();
        return kExitSetup;
    }
    int code = args.headless ? run_headless() : run_windowed();
    teardown();
    return code;
}

// ---- Game state -------------------------------------------------------------------------------
void App::init_game_state(uint64_t seed) {
    const VibeGameExports* ex = game_.exports();
    seed_ = seed;
    tick_ = 0;
    log_set_tick(0);
    state_version_ = ex->state_version;
    state_size_ = ex->state_size;
    game_memory_.assign(std::max<size_t>(state_size_, 1), 0);
    game_.guarded("init", [&] { ex->init(game_memory_.data(), &api_, seed); });
}

void App::handle_reload_result(const VibeGameExports* before) {
    (void)before;
    const VibeGameExports* ex = game_.exports();
    if (ex->state_version != state_version_ || ex->state_size != state_size_) {
        VIBE_WARN("host", "game state layout changed (v%u/%zu bytes -> v%u/%zu bytes): re-initializing state",
                  state_version_, state_size_, ex->state_version, ex->state_size);
        init_game_state(seed_);
        toast_ = "reloaded (state reset: layout changed)";
    } else {
        game_.guarded("on_reload", [&] { ex->on_reload(game_memory_.data(), &api_); });
        toast_ = "reloaded";
    }
    VIBE_INFO("host", "game reloaded (generation %d)", game_.generation());
    toast_until_ = now_seconds() + 2.0;
}

bool App::tick() {
    actions_.step(raw_actions_);
    VibeFrameInfo fi{tick_, timestep_.step, static_cast<double>(tick_) * timestep_.step};
    const VibeGameExports* ex = game_.exports();
    bool ok = game_.guarded("update", [&] { ex->update(game_memory_.data(), &api_, &fi); });
    if (ok) log_set_tick(++tick_);
    return ok;
}

bool App::render(float alpha, const std::string& screenshot_path) {
    VibeRenderInfo ri{tick_, alpha, renderer_.width(), renderer_.height()};
    const VibeGameExports* ex = game_.exports();
    game_.guarded("render", [&] { ex->render(game_memory_.data(), &api_, &ri); });
    if (!args_.headless) draw_engine_overlay();
    return renderer_.end_frame(screenshot_path);
}

bool App::dump_state(nlohmann::json& out) {
    const VibeGameExports* ex = game_.exports();
    std::string buf(64 * 1024, '\0');
    size_t n = 0;
    if (!game_.guarded("dump_state", [&] { n = ex->dump_state(game_memory_.data(), buf.data(), buf.size()); }))
        return false;
    if (n >= buf.size()) {
        buf.assign(n + 1, '\0');
        if (!game_.guarded("dump_state", [&] { n = ex->dump_state(game_memory_.data(), buf.data(), buf.size()); }))
            return false;
    }
    buf.resize(std::min(n, buf.size()));
    out = nlohmann::json::parse(buf, nullptr, false);
    if (out.is_discarded()) {
        VIBE_ERROR("host", "game dump_state returned invalid JSON: %.200s", buf.c_str());
        return false;
    }
    return true;
}

void App::draw_engine_overlay() {
    std::vector<std::string> lines;
    if (game_.faulted()) lines.push_back("GAME CRASHED: " + game_.fault_message() + "  (fix + rebuild to reload)");
    if (paused_) lines.push_back("PAUSED  (P resume, . step)");
    if (!toast_.empty() && now_seconds() < toast_until_) lines.push_back(toast_);
    float y = static_cast<float>(renderer_.height()) - 24.0f;
    for (auto it = lines.rbegin(); it != lines.rend(); ++it, y -= 22.0f) {
        VibeColor c = game_.faulted() && it == lines.rend() - 1 ? VibeColor{1, 0.3f, 0.3f, 1} : VibeColor{1, 1, 0.4f, 1};
        renderer_.draw_text({12, y}, 1.5f, c, it->c_str());
    }
}

// ---- Windowed loop ----------------------------------------------------------------------------
int App::run_windowed() {
    init_game_state(args_.seed.value_or(1));
    double last = now_seconds();
    bool running = true;
    std::string screenshot_request;

    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = false;
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                switch (e.key.scancode) {
                case SDL_SCANCODE_ESCAPE: running = false; break;
                case SDL_SCANCODE_P: paused_ = !paused_; break;
                case SDL_SCANCODE_PERIOD: step_once_ = true; break;
                case SDL_SCANCODE_F6:
                    init_game_state(seed_);
                    toast_ = "state reset", toast_until_ = now_seconds() + 2.0;
                    break;
                case SDL_SCANCODE_F12:
                    screenshot_request = "out/screenshots/tick_" + std::to_string(tick_) + ".png";
                    break;
                case SDL_SCANCODE_F5: {
                    std::string err;
                    const VibeGameExports* before = game_.exports();
                    if (game_.reload(&err)) handle_reload_result(before);
                    else VIBE_ERROR("host", "reload failed: %s", err.c_str());
                    break;
                }
                default: break;
                }
                for (int a = 0; a < action_map_.count(); ++a)
                    for (int sc : action_map_.scancodes(a))
                        if (sc == static_cast<int>(e.key.scancode)) latched_down_[a] = 1;
            }
        }

        if (args_.hot_reload) {
            std::string err;
            const VibeGameExports* before = game_.exports();
            if (game_.poll_reload(&err)) handle_reload_result(before);
            else if (!err.empty()) VIBE_ERROR("host", "hot reload failed: %s", err.c_str());
        }

        double now = now_seconds();
        double dt = std::min(now - last, 0.25);
        last = now;

        int steps = 0;
        if (!paused_) steps = timestep_.advance(dt);
        else if (step_once_) steps = 1;
        step_once_ = false;

        const bool* keys = SDL_GetKeyboardState(nullptr);
        for (int s = 0; s < steps && !game_.faulted(); ++s) {
            for (int a = 0; a < action_map_.count(); ++a) {
                bool down = latched_down_[a] != 0;
                for (int sc : action_map_.scancodes(a)) down = down || keys[sc];
                raw_actions_[a] = down ? 1 : 0;
            }
            std::fill(latched_down_.begin(), latched_down_.end(), 0);
            tick();
        }

        render(paused_ ? 1.0f : timestep_.alpha(), screenshot_request);
        screenshot_request.clear();

        char title[128];
        std::snprintf(title, sizeof(title), "vibe — tick %llu%s%s", static_cast<unsigned long long>(tick_),
                      paused_ ? " [paused]" : "", game_.faulted() ? " [CRASHED]" : "");
        SDL_SetWindowTitle(window_, title);
    }
    return kExitOk;
}

// ---- Headless run -----------------------------------------------------------------------------
int App::run_headless() {
    Scenario sc;
    std::string error;
    if (!args_.scenario.empty() && !load_scenario(args_.scenario, sc, &error)) {
        VIBE_ERROR("scenario", "%s", error.c_str());
        return kExitSetup;
    }
    if (args_.frames) sc.frames = *args_.frames;
    if (args_.seed) sc.seed = *args_.seed;
    if (!args_.dump_state.empty()) sc.dump_state = args_.dump_state;
    for (const auto& s : args_.screenshots) sc.screenshots.push_back(s);

    // Resolve action names up front so typos fail loudly.
    struct Event {
        uint64_t frame;
        int action;
        bool down;
    };
    std::vector<Event> events;
    for (const auto& in : sc.input) {
        int idx = action_map_.index_of_name(in.action);
        if (idx < 0) {
            std::string known;
            for (int a = 0; a < action_map_.count(); ++a) known += (a ? ", " : "") + action_map_.name(a);
            VIBE_ERROR("scenario", "unknown action \"%s\" at frame %llu (known: %s)", in.action.c_str(),
                       static_cast<unsigned long long>(in.frame), known.c_str());
            return kExitSetup;
        }
        events.push_back({in.frame, idx, in.down});
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.frame < b.frame; });

    if (!sc.description.empty()) VIBE_INFO("scenario", "%s", sc.description.c_str());
    VIBE_INFO("scenario", "running %llu ticks, seed %llu", static_cast<unsigned long long>(sc.frames),
              static_cast<unsigned long long>(sc.seed));

    init_game_state(sc.seed);
    std::vector<std::string> written;
    bool screenshot_failed = false;
    size_t next_event = 0;
    std::fill(raw_actions_.begin(), raw_actions_.end(), 0);

    for (uint64_t f = 0; f <= sc.frames && !game_.faulted(); ++f) {
        for (const auto& shot : sc.screenshots) {
            if (shot.frame != f) continue;
            if (!render(1.0f, shot.path)) screenshot_failed = true;
            else if (renderer_.has_gpu()) written.push_back(shot.path);
        }
        while (next_event < events.size() && events[next_event].frame == f) {
            raw_actions_[events[next_event].action] = events[next_event].down ? 1 : 0;
            ++next_event;
        }
        if (f == sc.frames) break;
        tick();
    }

    nlohmann::json summary;
    summary["ticks"] = tick_;
    summary["seed"] = sc.seed;
    summary["renderer"] = renderer_.has_gpu() ? "gpu" : "null";
    summary["screenshots"] = written;

    if (game_.faulted()) {
        summary["result"] = "crash";
        summary["error"] = game_.fault_message();
        std::cout << summary.dump() << std::endl;
        return kExitGameCrash;
    }

    nlohmann::json state;
    if (!dump_state(state)) {
        summary["result"] = game_.faulted() ? "crash" : "error";
        std::cout << summary.dump() << std::endl;
        return game_.faulted() ? kExitGameCrash : kExitSetup;
    }
    if (!sc.dump_state.empty()) {
        if (write_text_file(sc.dump_state, state.dump(2) + "\n")) {
            VIBE_INFO("scenario", "state written: %s", sc.dump_state.c_str());
            summary["dump_state"] = sc.dump_state;
        } else {
            VIBE_ERROR("scenario", "failed to write %s", sc.dump_state.c_str());
        }
    }

    auto failures = evaluate_expectations(sc.expect, state);
    for (const auto& msg : failures) VIBE_ERROR("expect", "%s", msg.c_str());
    summary["expectations"] = sc.expect.size();
    summary["failures"] = failures;
    int code = kExitOk;
    if (!failures.empty()) code = kExitExpectFailed;
    else if (screenshot_failed) code = kExitSetup;
    summary["result"] = code == kExitOk ? "pass" : "fail";
    std::cout << summary.dump() << std::endl;
    return code;
}

} // namespace vibe
