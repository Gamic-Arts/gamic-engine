#include "app/app.h"

#include "core/log.h"

#include <gamic/game.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
// The page's safe-area insets (CSS env(safe-area-inset-*): a phone's notch, rounded corners and home
// indicator, given viewport-fit=cover), in CSS px: left, top, right, bottom. SDL's window safe rect is the
// whole canvas in a browser.
// clang-format off
EM_JS(void, gamic_web_safe_insets, (float* out), {
    let p = document.getElementById('gamic-safe-probe');
    if (!p) {
        p = document.createElement('div');
        p.id = 'gamic-safe-probe';
        p.style.cssText = 'position:fixed;left:0;top:0;width:0;height:0;visibility:hidden;pointer-events:none;' +
                          'padding:env(safe-area-inset-top) env(safe-area-inset-right) env(safe-area-inset-bottom) env(safe-area-inset-left)';
        document.body.appendChild(p);
    }
    const s = getComputedStyle(p);
    HEAPF32[(out >> 2) + 0] = parseFloat(s.paddingLeft) || 0;
    HEAPF32[(out >> 2) + 1] = parseFloat(s.paddingTop) || 0;
    HEAPF32[(out >> 2) + 2] = parseFloat(s.paddingRight) || 0;
    HEAPF32[(out >> 2) + 3] = parseFloat(s.paddingBottom) || 0;
});
// clang-format on
#endif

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
double now_seconds()
{
    return static_cast<double>(SDL_GetTicksNS()) * 1e-9;
}

const GamicTypeDesc* const kBuiltinTypes[] = {
    &type_desc<GamicTransform>(),       &type_desc<GamicSprite>(),
    &type_desc<GamicSpriteAnimator>(),  &type_desc<GamicMeshRenderer>(),
    &type_desc<GamicCamera>(),          &type_desc<GamicDirectionalLight>(),
    &type_desc<GamicRigidBody>(),       &type_desc<GamicCharacterController>(),
    &type_desc<GamicAnimator>(),        &type_desc<GamicAttachment>(),
    &type_desc<GamicLimbIK>(),          &type_desc<GamicPostProcess>(),
    &type_desc<GamicParticleEmitter>(), &type_desc<GamicTrail>(),
};
} // namespace

App::App() = default;
App::~App() = default;

// SDL_TOUCH_MOUSEID without its C-style cast: mouse events synthesized from touches (we use the finger
// events).
constexpr SDL_MouseID kTouchMouse = static_cast<SDL_MouseID>(-1);

double App::sim_time_at(double wall_seconds) const
{
    if (paused_)
    {
        return static_cast<double>(tick_) * timestep_.step; // delivered on the next stepped tick
    }
    return frame_sim_ + std::max(0.0, wall_seconds - frame_wall_);
}

void App::push_pointer_event(uint32_t kind, uint32_t id, Vec2 pos, double time, uint64_t deliver)
{
    GamicInputEvent ev{};
    ev.kind = kind;
    ev.pointer_id = id;
    ev.position = pos;
    ev.time = time;
    input_events_.push(ev, deliver);
}

void App::push_action_event(int action, bool down, double time, uint64_t deliver)
{
    GamicInputEvent ev{};
    ev.kind = down ? GAMIC_ACTION_DOWN : GAMIC_ACTION_UP;
    ev.action = action_id(action_map_.name(action).c_str());
    ev.time = time;
    input_events_.push(ev, deliver);
}

GamicPointer App::api_pointer() const
{
    return {pointer_pos_, pointer_down_, pointer_down_ && !pointer_prev_, !pointer_down_ && pointer_prev_};
}

Vec2 App::window_to_virtual(float x, float y) const
{
    int pw = 0;
    int ph = 0;
    SDL_GetWindowSizeInPixels(window_, &pw, &ph);
    float density = SDL_GetWindowPixelDensity(window_);
    const Renderer::Rect r = renderer_.display_rect(static_cast<uint32_t>(pw), static_cast<uint32_t>(ph));
    if (r.w <= 0 || r.h <= 0)
    {
        return {0, 0};
    }
    return {(x * density - r.x) * static_cast<float>(renderer_.width()) / r.w,
            (y * density - r.y) * static_cast<float>(renderer_.height()) / r.h};
}

void App::update_animators(float dt)
{
    // Sprite flipbooks: advance the clip, then point the Sprite at the frame's cell.
    const GamicComponentId sprite_ids[] = {component_id<GamicSpriteAnimator>(), component_id<GamicSprite>()};
    for (GamicEntity e : world_.query(sprite_ids, 2))
    {
        auto& an = *static_cast<GamicSpriteAnimator*>(world_.get(e, sprite_ids[0]));
        auto& sp = *static_cast<GamicSprite*>(world_.get(e, sprite_ids[1]));
        const int count = std::clamp(an.count, 1, 16);
        if (an.playing && an.fps > 0)
        {
            an.time += dt;
        }
        auto index = static_cast<int>(std::floor(std::max(0.0f, an.time) * an.fps));
        if (an.loop)
        {
            index %= count;
        }
        else if (index >= count)
        {
            index = count - 1, an.playing = false;
        }
        an.frame = std::max(0, an.frames[index]);
        const Vec2 size = assets_->texture_size(sp.texture.id);
        if (size.x <= 0 || size.y <= 0 || an.cell.x <= 0 || an.cell.y <= 0)
        {
            continue;
        }
        const int columns = std::max(1, an.columns);
        const Vec2 stride{an.stride.x > 0 ? an.stride.x : an.cell.x,
                          an.stride.y > 0 ? an.stride.y : an.cell.y};
        const float x = an.origin.x + static_cast<float>(an.frame % columns) * stride.x;
        const float y = an.origin.y + static_cast<float>(an.frame / columns) * stride.y;
        sp.uv_min = {x / size.x, y / size.y};
        sp.uv_max = {(x + an.cell.x) / size.x, (y + an.cell.y) / size.y};
    }

    const GamicComponentId ids[] = {component_id<GamicAnimator>(), component_id<GamicMeshRenderer>()};
    for (GamicEntity e : world_.query(ids, 2))
    {
        auto& an = *static_cast<GamicAnimator*>(world_.get(e, ids[0]));
        auto& mr = *static_cast<GamicMeshRenderer*>(world_.get(e, ids[1]));
        const Skeleton* sk = assets_->skeleton(mr.mesh.id);
        if (!sk)
        {
            continue;
        }
        const Skeleton* src = assets_->clip_source(mr.mesh.id, an.library.id); // its own clips or a library's
        if (std::strncmp(an.clip, an.last, sizeof an.clip) != 0)
        {
            // a new clip: fade the old one out
            if (an.fade > 0 && an.last[0] && src->clip(an.last))
            {
                std::memcpy(an.fading, an.last, sizeof an.fading);
                an.blend = 0;
            }
            else
            {
                an.fading[0] = 0, an.blend = 1;
            }
            std::memcpy(an.last, an.clip, sizeof an.last);
        }
        if (an.fading[0])
        {
            const AnimClip* from = src->clip(an.fading);
            an.fading_time += dt * an.speed;
            if (from && from->duration > 0)
            {
                an.fading_time = std::fmod(an.fading_time, from->duration);
            }
            an.blend = an.fade > 0 ? std::min(1.0f, an.blend + dt / an.fade) : 1.0f;
            if (an.blend >= 1)
            {
                an.fading[0] = 0;
            }
        }
        if (!an.fading[0])
        {
            an.fading_time = an.time; // the next fade starts from where this clip is
        }
        if (!an.clip[0] || !an.playing)
        {
            continue;
        }
        const AnimClip* clip = src->clip(an.clip);
        if (!clip)
        {
            static std::vector<std::string> warned;
            std::string key = world_.name(e) + "/" + an.clip;
            if (std::find(warned.begin(), warned.end(), key) == warned.end())
            {
                warned.push_back(key);
                GAMIC_WARN("anim", "entity %s: no clip \"%s\" in %s (clips: %s)", world_.name(e).c_str(),
                           an.clip, assets_->path_of(GAMIC_FIELD_MESH, mr.mesh.id).c_str(),
                           src->clip_names().c_str());
            }
            continue;
        }
        if (clip->duration <= 0)
        {
            continue;
        }
        an.time += dt * an.speed;
        if (an.loop)
        {
            an.time = std::fmod(an.time, clip->duration);
            if (an.time < 0)
            {
                an.time += clip->duration;
            }
        }
        else if (an.time >= clip->duration || an.time <= 0)
        {
            an.time = std::clamp(an.time, 0.0f, clip->duration);
            an.playing = false;
        }
    }
}

bool App::api_action(GamicActionId id, int kind) const
{
    int idx = action_map_.index_of(id);
    if (idx < 0)
    {
        static std::vector<GamicActionId> warned;
        if (std::find(warned.begin(), warned.end(), id) == warned.end())
        {
            warned.push_back(id);
            GAMIC_WARN("input", "game queried unknown action id 0x%08x — is it defined in config/input.json?",
                       id);
        }
        return false;
    }
    return kind == 0 ? actions_.down(idx) : kind == 1 ? actions_.pressed(idx) : actions_.released(idx);
}

// ---- Setup ------------------------------------------------------------------------------------
std::string App::resolve_game_path() const
{
    std::string g =
        args_.game.empty() ? (scenario_.game.empty() ? GAMIC_DEFAULT_GAME : scenario_.game) : args_.game;
    if (g.find('/') != std::string::npos || (g.size() > 6 && g.substr(g.size() - 6) == ".dylib"))
    {
        return g;
    }
    const char* base = SDL_GetBasePath();
    return (fs::path(base ? base : "") / ("libgame_" + g + ".dylib")).string();
}

#ifdef GAMIC_SHIPPING
// Shipping builds bundle assets/ and the engine's shaders (as gamic_shaders/) next to the executable
// (app bundle resources on Apple platforms, the preloaded file system on the web, unpacked files on Android).
static std::string bundled(const char* name)
{
#ifdef __ANDROID__
    // Android: GamicActivity unpacks the APK's bundle/ into internal storage (the engine reads plain files)
    const char* base = SDL_GetAndroidInternalStoragePath();
    return (fs::path(base ? base : "") / "bundle" / name).string();
#else
    const char* base = SDL_GetBasePath();
    return (fs::path(base ? base : "") / name).string();
#endif
}
#endif

bool App::setup(std::string* error)
{
#ifdef GAMIC_SHIPPING
    assets_dir_ = args_.assets_dir.empty() ? bundled("assets") : args_.assets_dir;
    args_.hot_reload = false;
    args_.port = 0;
#else
    assets_dir_ = args_.assets_dir.empty() ? GAMIC_DEFAULT_ASSET_DIR : args_.assets_dir;
#endif
    physics_debug_ = args_.physics_debug;
    GAMIC_INFO("engine", "assets: %s", assets_dir_.c_str());
    if (!load_display_config(error))
    {
        return false;
    }

    // The GPU API needs the video subsystem even when no window is created (headless).
    if (!SDL_Init((args_.no_gpu ? 0 : SDL_INIT_VIDEO) | (args_.headless ? 0 : SDL_INIT_GAMEPAD)))
    {
        *error = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }
    sdl_initialized_ = true;
    if (!args_.headless)
    {
        SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if defined(__APPLE__)
        flags |= SDL_WINDOW_METAL;
#endif
#if defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_ANDROID)
        flags |= SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS;
#endif
        int ww = args_.width;
        int wh = args_.height;
        if (fit_ ==
            Fit::Integer) // pixel art: open at the largest whole-number zoom that fits ~80% of the display
        {
            if (const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
                dm && dm->w > 0)
            {
                const int zoom =
                    std::max(1, std::min(dm->w * 4 / 5 / args_.width, dm->h * 4 / 5 / args_.height));
                ww = args_.width * zoom, wh = args_.height * zoom;
            }
        }
        window_ = SDL_CreateWindow("gamic", ww, wh, flags);
        if (!window_)
        {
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
#ifdef GAMIC_SHIPPING
    rd.shader_dir = bundled("gamic_shaders");
#else
    rd.shader_dir = GAMIC_SHADER_DIR;
#endif
    std::string render_error;
    if (!renderer_.init(rd, &render_error))
    {
        // Only a missing GPU may degrade to the null renderer; shader/pipeline errors are real bugs.
        if (!args_.headless || renderer_.has_gpu())
        {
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
    fonts_.set_crisp(pixel_text_);
    for (const std::string& f : fallback_fonts_)
    {
        fonts_.add_fallback((fs::path(assets_dir_) / f).string());
    }
    ui_.set_fallback_fonts(fallback_fonts_);
    ui_.set_i18n(&i18n_);
    renderer_.set_ui_nearest(pixel_ui_);
    renderer_.set_pixel_perfect(fit_ == Fit::Integer);
    {
        std::string ui_err;
        if (!ui_.init(&renderer_, assets_.get(), renderer_.width(), renderer_.height(), assets_dir_, &ui_err))
        {
            GAMIC_WARN("ui", "%s — UI documents disabled", ui_err.c_str());
        }
    }

    for (const GamicTypeDesc* d : kBuiltinTypes)
    {
        if (!world_.register_type(type_from_desc(*d, true), nullptr, error))
        {
            return false;
        }
    }

    std::string input_path = (fs::path(assets_dir_) / "config" / "input.json").string();
    if (!action_map_.load_file(input_path, error))
    {
        return false;
    }
    // Android: the back button / gesture comes to the game (its "Gesture:Back" action) instead of closing the
    // app
    if (action_map_.uses_back_gesture())
    {
        SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    }
    actions_.resize(action_map_.count());
    raw_actions_.assign(action_map_.count(), 0);
    latched_down_.assign(action_map_.count(), 0);
    injected_.assign(action_map_.count(), 0);

    build_api();
    install_crash_guard();
    std::string game_path = static_game_ ? std::string("(linked in)") : resolve_game_path();
    if (static_game_ ? !game_.load_static(static_game_, error) : !game_.load(game_path, error))
    {
        return false;
    }
    if (!register_game_types(false, error))
    {
        return false;
    }
    platform_.init(game_.exports()->name, args_.headless);
    {
        // the platform services; headless: simulated as the scenario says
        ServicesSim sim;
        const nlohmann::json& sv = scenario_.services;
        if (sv.is_object())
        {
            sim.ads = sv.value("ads", true), sim.tracking_prompt = sv.value("tracking_prompt", false);
            sim.fill = sv.value("fill", true), sim.reward = sv.value("reward", true);
            sim.signed_in = sv.value("signed_in", true),
            sim.notify = sv.value("notify", std::string("granted"));
            if (sv.contains("cloud") && sv["cloud"].is_object())
            {
                for (const auto& [k, v] : sv["cloud"].items())
                {
                    sim.cloud[k] = v.is_string() ? v.get<std::string>() : v.dump();
                }
            }
            if (sv.contains("app_files") && sv["app_files"].is_object())
            {
                for (const auto& [k, v] : sv["app_files"].items())
                {
                    sim.app_files[k] = v.is_string() ? v.get<std::string>() : v.dump();
                }
            }
        }
        services_.init(args_.headless, sim);
    }
    speech_.set_simulated(args_.headless); // scenarios and --serve: no microphone, injected results
    mic_.set_simulated(args_.headless);
    GAMIC_INFO("host", "loaded game \"%s\" from %s (state %u bytes, %u component types)",
               game_.exports()->name, game_path.c_str(), state_type_.size, game_.exports()->component_count);

#ifndef GAMIC_SHIPPING
    if (window_ && renderer_.has_gpu())
    {
        inspector_.init(window_, renderer_.device(), renderer_.swapchain_format());
    }
#endif
    if (window_)
    {
        SDL_SetWindowTitle(window_, game_.exports()->name);
    }
    renderer_.set_overlay([this](const wgpu::RenderPassEncoder& pass) { inspector_.draw(pass); });

    int port = args_.port >= 0 ? args_.port : ((!args_.headless || args_.serve) ? 7777 : 0);
    if (port > 0)
    {
        std::string err;
        if (!server_.start(port, &err))
        {
            if (args_.serve)
            {
                *error = err;
                return false;
            }
            GAMIC_WARN("debug", "%s — debug server disabled", err.c_str());
        }
    }
    return true;
}

void App::teardown()
{
    server_.stop();
    inspector_.shutdown();
    music_.clear();
    world_.clear();
    if (physics_)
    {
        physics_->reset();
    }
    audio_.shutdown();
    ui_.shutdown();
    renderer_.shutdown();
    if (window_)
    {
        SDL_DestroyWindow(window_);
    }
    window_ = nullptr;
    if (sdl_initialized_)
    {
        SDL_Quit();
    }
    sdl_initialized_ = false;
}

int App::run(const Args& args)
{
    args_ = args;
    if (!args_.scenario.empty())
    {
        std::string error;
        if (!load_scenario(args_.scenario, scenario_, &error))
        {
            GAMIC_ERROR("scenario", "%s", error.c_str());
            return kExitSetup;
        }
    }
    if (scenario_.width > 0)
    {
        args_.width = scenario_.width, args_.height = scenario_.height, args_.size_given = true;
    }
    std::copy(scenario_.safe_area, scenario_.safe_area + 4, safe_);
    std::string error;
    if (!setup(&error))
    {
        GAMIC_ERROR("engine", "%s", error.c_str());
        teardown();
        return kExitSetup;
    }
    ui_.set_safe_area(safe_);
#ifdef __EMSCRIPTEN__
    if (!args_.headless && !args_.validate && !args_.serve)
    {
        // The browser owns the loop: one frame per animation frame; the App must outlive main().
        windowed_begin();
        emscripten_set_main_loop_arg([](void* app)
        {
            if (!static_cast<App*>(app)->windowed_frame())
            {
                emscripten_cancel_main_loop();
            }
        }, this, 0, false);
        return kExitOk;
    }
#endif
    int code = args_.validate   ? run_validate()
               : args_.serve    ? run_serve()
               : args_.headless ? run_headless()
                                : run_windowed();
    teardown();
    return code;
}

// ---- Game lifecycle ---------------------------------------------------------------------------
bool App::register_game_types(bool reloading, std::string* error)
{
    const GamicGameExports* ex = game_.exports();
    TypeInfo st = type_from_desc(*ex->state_type, false);
    if (!reloading || state_.empty())
    {
        state_ = st.defaults;
    }
    else if (st.layout_hash != state_type_.layout_hash)
    {
        std::vector<uint8_t> migrated = st.defaults;
        migrate_instance(state_type_, state_.data(), st, migrated.data());
        std::string notes;
        for (const auto& n : describe_layout_change(state_type_, st))
        {
            notes += " " + n;
        }
        GAMIC_WARN("host", "game state %s layout changed, migrated:%s", st.name.c_str(), notes.c_str());
        state_ = std::move(migrated);
    }
    state_type_ = std::move(st);
    if (state_.size() < 1)
    {
        state_.resize(1);
    }

    for (uint32_t i = 0; i < ex->component_count; ++i)
    {
        std::vector<std::string> notes;
        TypeInfo t = type_from_desc(*ex->components[i], false);
        if (!world_.register_type(t, &notes, error))
        {
            return false;
        }
        if (!notes.empty())
        {
            std::string s;
            for (const auto& n : notes)
            {
                s += " " + n;
            }
            GAMIC_WARN("host", "component %s layout changed, migrated:%s", t.name.c_str(), s.c_str());
        }
    }
    if (ui_.ready())
    {
        ui_.bind_state(&state_type_, &state_);
    }
    return true;
}

std::string App::language() const
{
    if (!scenario_.locale.empty())
    {
        return scenario_.locale;
    }
    if (args_.headless || args_.serve)
    {
        return "en"; // deterministic runs: English unless the scenario says
    }
    return preferred_language();
}

bool App::set_language(const std::string& lang)
{
    std::string error;
    const bool ok = i18n_.set_language(assets_dir_, lang, &error);
    if (!ok)
    {
        GAMIC_WARN("i18n", "%s", error.c_str());
    }
    if (ui_.ready())
    {
        ui_.retranslate();
    }
    return ok;
}

void App::local_time(GamicLocalTime* out) const
{
    const double local =
        clock_start_ + static_cast<double>(clock_offset_) + static_cast<double>(tick_) * timestep_.step;
    const time_t t = static_cast<time_t>(std::floor(local));
    std::tm tm{};
    gmtime_r(&t, &tm);
    out->year = tm.tm_year + 1900, out->month = tm.tm_mon + 1, out->day = tm.tm_mday;
    out->hour = tm.tm_hour, out->minute = tm.tm_min, out->second = tm.tm_sec, out->weekday = tm.tm_wday;
    out->day_number = static_cast<int32_t>(std::floor(local / 86400.0));
    out->seconds_to_midnight = (out->day_number + 1) * 86400.0 - local;
    out->unix_time = local - static_cast<double>(clock_offset_);
    out->utc_offset = static_cast<int32_t>(clock_offset_);
}

void App::init_game(uint64_t seed)
{
    seed_ = seed;
    tick_ = 0;
    log_set_tick(0);
    world_.clear();
    physics_->reset();
    music_.clear();
    audio_.bgm_play("", nullptr, 0, 0, 0, 0, 0); // background music stops (its blob is about to go)
    blobs_.clear();
    websockets_.close_all();
    input_events_.clear();
    effects_.reset();
    ui_.clear();
    state_ = state_type_.defaults;
    if (state_.empty())
    {
        state_.resize(1);
    }
    prev_owner_.clear();
    recording_.clear();
    record_prev_.assign(action_map_.count(), 0);
    std::fill(raw_actions_.begin(), raw_actions_.end(), 0);
    actions_.resize(action_map_.count());
    GamicInitInfo info{seed, scene_override_.empty() ? nullptr : scene_override_.c_str()};
    const GamicGameExports* ex = game_.exports();
    game_.guarded("init", [&] { ex->init(state_.data(), &api_, &info); });
}

bool App::reload_game(std::string* error)
{
    if (!game_.reload(error))
    {
        return false;
    }
    if (!register_game_types(true, error))
    {
        return false;
    }
    const GamicGameExports* ex = game_.exports();
    game_.guarded("on_reload", [&] { ex->on_reload(state_.data(), &api_); });
    GAMIC_INFO("host", "game reloaded (generation %d)", game_.generation());
    toast_ = "game reloaded";
    toast_until_ = now_seconds() + 2.0;
    return true;
}

bool App::tick()
{
    snapshot_transforms();
    if (back_fire_)
    {
        // the back swipe completed last tick: its actions are pressed now
        std::vector<uint8_t> raw = raw_actions_;
        for (int a = 0; a < action_map_.count(); ++a)
        {
            for (int sc : action_map_.scancodes(a))
            {
                if (sc == kGestureBack)
                {
                    raw[a] = 1;
                }
            }
        }
        actions_.step(raw);
        back_fire_ = false;
    }
    else
    {
        actions_.step(raw_actions_);
    }
    pointer_prev_ = pointer_down_;
    pointer_down_ = pointer_raw_ || pointer_latched_;
#ifndef __ANDROID__ // (Android's system owns the edge: its back gesture arrives as the AC Back key)
    if (action_map_.uses_back_gesture())
    {
        back_fire_ = back_swipe_.update(pointer_pos_, pointer_down_, pointer_prev_,
                                        static_cast<float>(renderer_.width()), safe_[0]);
    }
#endif
    pointer_latched_ = false;
    mouse_tick_ = mouse_acc_;
    mouse_acc_.delta = {0, 0}, mouse_acc_.wheel = 0; // buttons stay as held
    game_cmds_.swap(game_cmds_pending_);
    game_cmds_pending_.clear();
    speech_.begin_tick(static_cast<double>(tick_) * timestep_.step);
    mic_.poll();
    services_.tick();
    record_tick();
    input_events_.begin_tick(tick_, timestep_.step,
                             [&](double t) { return music_.time_at(t, timestep_.step); });
    GamicFrameInfo fi{tick_,
                      timestep_.step,
                      static_cast<double>(tick_) * timestep_.step,
                      renderer_.width(),
                      renderer_.height(),
                      safe_[0],
                      safe_[1],
                      safe_[2],
                      safe_[3]};
    const GamicGameExports* ex = game_.exports();
    // a back swipe owns the pointer: the UI's press is let go away from everything (no click, no scroll)
    const bool swiping = back_swipe_.claimed();
    ui_.set_back_swipe(back_swipe_.shown(), back_swipe_.progress(), back_swipe_.at());
    ui_.begin_tick(static_cast<double>(tick_) * timestep_.step,
                   swiping ? Vec2{-100000, -100000} : pointer_pos_, pointer_down_ && !swiping);
    if (!game_.guarded("update", [&] { ex->update(state_.data(), &api_, &fi); }))
    {
        return false;
    }
    ui_.end_tick();
    update_animators(static_cast<float>(timestep_.step));
    effects_.step(world_, timestep_.step, static_cast<double>(tick_ + 1) * timestep_.step);
    physics_->step(world_, static_cast<float>(timestep_.step));
    log_set_tick(++tick_);
    return true;
}

nlohmann::json App::dump()
{
    nlohmann::json j;
    j["tick"] = tick_;
    j["game"] = game_.exports() ? game_.exports()->name : "";
    j["state"] = serializer_->instance_to_json(state_type_, state_.data());
    j["entities"] = serializer_->world_to_json();
    if (nlohmann::json m = music_.status(tick_, timestep_.step); !m.is_null())
    {
        j["music"] = m;
    }
    j["bgm"] = {{"blob", audio_.bgm_name()}, {"volume", audio_.bgm_volume()}}; // blob "" = none playing
    j["services"] = services_.dump();
    if (speech_.state() != SpeechState::Idle || !speech_.reason().empty())
    {
        j["speech"] = {{"state", speech_.state() == SpeechState::Listening ? "listening"
                                 : speech_.state() == SpeechState::Idle    ? "idle"
                                                                           : "unavailable"},
                       {"reason", speech_.reason()}};
    }
    if (ui_.ready())
    {
        nlohmann::json u = ui_.dump();
        if (!u["documents"].empty())
        {
            j["ui"] = u;
        }
    }
    if (!blobs_.empty())
    {
        nlohmann::json b = nlohmann::json::object();
        for (const auto& [name, bytes] : blobs_)
        {
            b[name] = bytes.size();
        }
        j["blobs"] = b;
    }
    if (websockets_.count() > 0)
    {
        j["websockets"] = websockets_.count();
    }
    return j;
}

// ---- Windowed ---------------------------------------------------------------------------------
void App::sample_keyboard()
{
    const bool* keys = SDL_GetKeyboardState(nullptr);
    bool block = fly_cam_ || inspector_.wants_keyboard() || text_active_;
    for (int a = 0; a < action_map_.count(); ++a)
    {
        bool down = latched_down_[a] != 0 || injected_[a] != 0;
        if (!block)
        {
            for (int sc : action_map_.scancodes(a))
            {
                down = down || (sc >= kPadCodeBase ? gamepads_.down(sc) : keys[sc]);
            }
        }
        raw_actions_[a] = down ? 1 : 0;
    }
    std::fill(latched_down_.begin(), latched_down_.end(), 0);
}

int App::run_windowed()
{
    windowed_begin();
    while (windowed_frame())
    {
    }
    return windowed_end();
}

// Safe area (notch, home indicator) in virtual px, from SDL's window safe rect.
void App::update_safe_area()
{
    if (!window_)
    {
        return;
    }
    SDL_Rect r{};
    int ww = 0;
    int wh = 0;
    if (!SDL_GetWindowSafeArea(window_, &r) || !SDL_GetWindowSize(window_, &ww, &wh) || ww <= 0 || wh <= 0)
    {
        return;
    }
#ifdef __EMSCRIPTEN__
    {
        // the browser's insets (window size is in CSS px there)
        float in[4] = {};
        gamic_web_safe_insets(in);
        const int x0 = std::max(r.x, static_cast<int>(in[0])), y0 = std::max(r.y, static_cast<int>(in[1]));
        const int x1 = std::min(r.x + r.w, ww - static_cast<int>(in[2])),
                  y1 = std::min(r.y + r.h, wh - static_cast<int>(in[3]));
        r = SDL_Rect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
    }
#endif
    const Vec2 a = window_to_virtual(static_cast<float>(r.x), static_cast<float>(r.y));
    const Vec2 b = window_to_virtual(static_cast<float>(r.x + r.w), static_cast<float>(r.y + r.h));
    const float W = static_cast<float>(renderer_.width());
    const float H = static_cast<float>(renderer_.height());
    const float s[4] = {std::max(0.0f, a.x), std::max(0.0f, a.y), std::max(0.0f, W - b.x),
                        std::max(0.0f, H - b.y)};
    if (std::equal(s, s + 4, safe_))
    {
        return;
    }
    std::copy(s, s + 4, safe_);
    ui_.set_safe_area(safe_);
}

// Optional config/display.json:
//   "fit": "letterbox" (default: fixed virtual resolution, scaled to fit), "short_side" (the virtual
//     resolution follows the window's aspect; its short side stays at min(width, height), so a 16:9 window
//     is still 1280x720 and a portrait phone gets 720 x ~1560) or "integer" (pixel art: rendered at exactly
//     the virtual resolution and shown at the largest whole-number zoom, nearest-filtered, letterboxed);
//   "resolution": [w, h] the virtual resolution (default 1280x720; --size and scenarios override it);
//   "pixel_text": true  TrueType text is rasterized with hard edges (pixel fonts stay crisp);
//   "pixel_ui": true    UI documents sample their images nearest, so scaled pixel-art icons stay hard-edged;
//   "fallback_fonts": ["fonts/x.ttf", ...]  fonts for glyphs the text's own font lacks (Japanese, Korean), in
//   order.
bool App::load_display_config(std::string* error)
{
    const fs::path display = fs::path(assets_dir_) / "config" / "display.json";
    std::error_code ec;
    if (fs::exists(display, ec) || !scenario_.display.empty())
    {
        try
        {
            nlohmann::json j = nlohmann::json::object();
            if (fs::exists(display, ec))
            {
                std::ifstream in(display);
                j = nlohmann::json::parse(in);
            }
            for (const auto& [k, v] : scenario_.display.items())
            {
                j[k] = v; // a scenario's "display" wins
            }
            static const char* kKeys[] = {"fit", "resolution", "pixel_text", "pixel_ui", "fallback_fonts"};
            for (const auto& [k, _] : j.items())
            {
                if (std::find_if(std::begin(kKeys), std::end(kKeys), [&](const char* n) { return k == n; }) ==
                    std::end(kKeys))
                {
                    *error = display.string() + ": unknown key \"" + k +
                             "\" (valid: fit, resolution, pixel_text, pixel_ui, fallback_fonts)";
                    return false;
                }
            }
            const std::string fit = j.value("fit", "letterbox");
            if (fit == "letterbox")
            {
                fit_ = Fit::Letterbox;
            }
            else if (fit == "short_side")
            {
                fit_ = Fit::ShortSide;
            }
            else if (fit == "integer")
            {
                fit_ = Fit::Integer;
            }
            else
            {
                *error = display.string() +
                         ": \"fit\" must be \"letterbox\", \"short_side\" or \"integer\", got \"" + fit +
                         "\"";
                return false;
            }
            if (j.contains("resolution"))
            {
                const auto& r = j["resolution"];
                if (!r.is_array() || r.size() != 2 || !r[0].is_number_integer() ||
                    !r[1].is_number_integer() || r[0].get<int>() <= 0 || r[1].get<int>() <= 0)
                {
                    *error =
                        display.string() +
                        ": \"resolution\" must be [width, height] in whole virtual pixels, e.g. [384, 216]";
                    return false;
                }
                if (!args_.size_given)
                {
                    args_.width = r[0].get<int>(), args_.height = r[1].get<int>();
                }
            }
            pixel_text_ = j.value("pixel_text", false);
            pixel_ui_ = j.value("pixel_ui", false);
            fallback_fonts_.clear();
            if (j.contains("fallback_fonts"))
            {
                if (!j["fallback_fonts"].is_array())
                {
                    *error = display.string() + ": \"fallback_fonts\" must be a list of font paths under "
                                                "assets/, e.g. [\"fonts/ArkPixel12-ja.otf\"]";
                    return false;
                }
                for (const auto& f : j["fallback_fonts"])
                {
                    fallback_fonts_.push_back(f.get<std::string>());
                }
            }
        }
        catch (const std::exception& ex)
        {
            *error = display.string() + ": " + ex.what();
            return false;
        }
    }
    short_side_ = std::min(args_.width, args_.height);
    return true;
}

void App::fit_to_window()
{
    if (!window_)
    {
        return;
    }
    int pw = 0;
    int ph = 0;
    SDL_GetWindowSizeInPixels(window_, &pw, &ph);
    if (pw <= 0 || ph <= 0)
    {
        return update_safe_area();
    }
    if (fit_ == Fit::ShortSide)
    {
        const double aspect = static_cast<double>(pw) / ph;
        const int w = aspect >= 1 ? static_cast<int>(std::lround(short_side_ * aspect)) : short_side_;
        const int h = aspect >= 1 ? short_side_ : static_cast<int>(std::lround(short_side_ / aspect));
        if (w != renderer_.width() || h != renderer_.height())
        {
            renderer_.set_resolution(w, h);
            ui_.resize(renderer_.width(), renderer_.height());
            GAMIC_INFO("render", "virtual resolution %dx%d (window %dx%d px)", renderer_.width(),
                       renderer_.height(), pw, ph);
        }
    }
    if (fit_ == Fit::Integer)
    {
        return update_safe_area(); // render scale stays 1: the zoom happens in present
    }
    // render at the window's pixel density (a Retina window: 2x), the virtual resolution unchanged; the
    // graphics resolution only shrinks the 3D scene (set_scene_fraction), the UI stays at the window's
    // density (clamped here as the renderer clamps it: compared unclamped, a 3.28x phone re-applied it every
    // frame)
    const float scale = std::clamp(std::min(static_cast<float>(pw) / static_cast<float>(renderer_.width()),
                                            static_cast<float>(ph) / static_cast<float>(renderer_.height())),
                                   Renderer::kMinRenderScale, Renderer::kMaxRenderScale);
    if (std::fabs(scale - renderer_.render_scale()) > 1e-3f)
    {
        renderer_.set_render_scale(scale);
        ui_.set_scale(renderer_.render_scale());
        GAMIC_INFO("render", "render scale %.2f (%dx%d px for %dx%d virtual)", renderer_.render_scale(),
                   renderer_.pixel_width(), renderer_.pixel_height(), renderer_.width(), renderer_.height());
    }
    update_safe_area();
}

// Mobile: iOS/Android forbid GPU work in the background (iOS loses the device). The flag is set from an
// event watch, i.e. as soon as the OS announces it, not when the event is next polled.
static bool on_lifecycle_event(void* flag, SDL_Event* e)
{
    auto* background = static_cast<std::atomic<bool>*>(flag);
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND || e->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        *background = true;
    }
    if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        *background = false;
    }
    return true;
}

void App::windowed_begin()
{
    SDL_AddEventWatch(on_lifecycle_event, &background_);
    {
        // the player's calendar clock: now, in the local time zone
        const time_t now = std::time(nullptr);
        std::tm tm{};
        localtime_r(&now, &tm);
        set_clock(static_cast<double>(now), tm.tm_gmtoff);
    }
    fit_to_window();
    scene_override_ = args_.scene;
    init_game(args_.seed.value_or(1));
    if (std::string e; !args_.load_state.empty() && !load_state(args_.load_state, &e))
    {
        GAMIC_ERROR("state", "%s", e.c_str());
    }
    loop_last_ = now_seconds();
    screenshot_request_.clear();
}

int App::windowed_end()
{
    SDL_RemoveEventWatch(on_lifecycle_event, &background_);
    write_recording();
    return kExitOk;
}

bool App::windowed_frame()
{
    std::string& screenshot_request = screenshot_request_;
    fit_to_window();
    if (const bool typing = ui_.text_focused(); typing != text_active_)
    {
        // a text field took or lost focus: the OS keyboard
        text_active_ = typing;
        if (typing)
        {
            SDL_StartTextInput(window_);
        }
        else
        {
            SDL_StopTextInput(window_);
        }
    }
    {
        SDL_Event e;
        while (SDL_PollEvent(&e))
        {
            if (text_active_ && e.type == SDL_EVENT_TEXT_INPUT)
            {
                ui_.queue_text(e.text.text);
            }
            if (text_active_ && e.type == SDL_EVENT_KEY_DOWN)
            {
                // editing keys (repeats too: hold Backspace)
                switch (e.key.scancode)
                {
                case SDL_SCANCODE_BACKSPACE:
                    ui_.queue_key(UiKey::Backspace);
                    break;
                case SDL_SCANCODE_DELETE:
                    ui_.queue_key(UiKey::Delete);
                    break;
                case SDL_SCANCODE_LEFT:
                    ui_.queue_key(UiKey::Left);
                    break;
                case SDL_SCANCODE_RIGHT:
                    ui_.queue_key(UiKey::Right);
                    break;
                case SDL_SCANCODE_HOME:
                    ui_.queue_key(UiKey::Home);
                    break;
                case SDL_SCANCODE_END:
                    ui_.queue_key(UiKey::End);
                    break;
                case SDL_SCANCODE_RETURN:
                case SDL_SCANCODE_KP_ENTER:
                    ui_.queue_key(UiKey::Enter);
                    break;
                default:
                    break;
                }
            }
            if (inspector_.process_event(e))
            {
                continue;
            }
            if (e.type == SDL_EVENT_QUIT)
            {
                quit_ = true;
            }
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data)
            {
                platform_.push_picked_file(e.drop.data);
            }
            const double ev_time = sim_time_at(static_cast<double>(e.common.timestamp) * 1e-9);
            if (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which != kTouchMouse)
            {
                pointer_pos_ = window_to_virtual(e.motion.x, e.motion.y);
                if (pointer_raw_)
                {
                    push_pointer_event(GAMIC_POINTER_MOVE, 0, pointer_pos_, ev_time);
                }
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT && !fly_cam_ &&
                e.button.which != kTouchMouse)
            {
                pointer_pos_ = window_to_virtual(e.button.x, e.button.y);
                pointer_raw_ = pointer_latched_ = true;
                push_pointer_event(GAMIC_POINTER_DOWN, 0, pointer_pos_, ev_time);
            }
            if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT &&
                e.button.which != kTouchMouse && pointer_raw_)
            {
                pointer_raw_ = false;
                push_pointer_event(GAMIC_POINTER_UP, 0, window_to_virtual(e.button.x, e.button.y), ev_time);
            }
            if (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION ||
                e.type == SDL_EVENT_FINGER_UP)
            {
                int ww = 0;
                int wh = 0;
                SDL_GetWindowSize(window_, &ww, &wh);
                const Vec2 p = window_to_virtual(e.tfinger.x * static_cast<float>(ww),
                                                 e.tfinger.y * static_cast<float>(wh));
                const auto id = static_cast<uint32_t>(e.tfinger.fingerID) | 1u; // never 0 (= mouse)
                const uint32_t kind = e.type == SDL_EVENT_FINGER_DOWN ? GAMIC_POINTER_DOWN
                                      : e.type == SDL_EVENT_FINGER_UP ? GAMIC_POINTER_UP
                                                                      : GAMIC_POINTER_MOVE;
                push_pointer_event(kind, id, p, ev_time);
                pointer_pos_ = p;
                if (kind == GAMIC_POINTER_DOWN)
                {
                    pointer_raw_ = pointer_latched_ = true;
                }
                if (kind == GAMIC_POINTER_UP)
                {
                    pointer_raw_ = false;
                }
            }
            if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && !e.key.repeat && !fly_cam_ &&
                !inspector_.wants_keyboard() &&
                !text_active_) // typing in a text field: the keys are not game actions
            {
                for (int a = 0; a < action_map_.count(); ++a)
                {
                    for (int sc : action_map_.scancodes(a))
                    {
                        if (sc == static_cast<int>(e.key.scancode))
                        {
                            push_action_event(a, e.type == SDL_EVENT_KEY_DOWN, ev_time);
                        }
                    }
                }
            }
            if (e.type == SDL_EVENT_GAMEPAD_ADDED)
            {
                gamepads_.added(e.gdevice.which);
            }
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED)
            {
                gamepads_.removed(e.gdevice.which);
            }
            if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP)
            {
                // like keys: timestamped, and a tap between ticks still counts
                const int code = gamepads_.code_of_button(e.gbutton.button);
                for (int a = 0; a < action_map_.count() && code >= 0; ++a)
                {
                    for (int sc : action_map_.scancodes(a))
                    {
                        if (sc == code)
                        {
                            push_action_event(a, e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN, ev_time);
                            if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
                            {
                                latched_down_[a] = 1;
                            }
                        }
                    }
                }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && !fly_cam_ && e.motion.which != kTouchMouse)
            {
                mouse_acc_.delta.x += e.motion.xrel, mouse_acc_.delta.y += e.motion.yrel;
            }
            if (e.type == SDL_EVENT_MOUSE_WHEEL && !fly_cam_)
            {
                mouse_acc_.wheel += e.wheel.y;
            }
            if ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                e.button.which != kTouchMouse)
            {
                const uint32_t bit = e.button.button == SDL_BUTTON_LEFT     ? 1u
                                     : e.button.button == SDL_BUTTON_RIGHT  ? 2u
                                     : e.button.button == SDL_BUTTON_MIDDLE ? 4u
                                                                            : 0u;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !inspector_.wants_mouse())
                {
                    mouse_acc_.buttons |= bit;
                }
                if (e.type == SDL_EVENT_MOUSE_BUTTON_UP)
                {
                    mouse_acc_.buttons &= ~bit;
                }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION && fly_cam_ && (e.motion.state & SDL_BUTTON_RMASK))
            {
                fly_yaw_ -= e.motion.xrel * 0.004f;
                fly_pitch_ = clampf(fly_pitch_ - e.motion.yrel * 0.004f, -1.5f, 1.5f);
            }
            if (e.type != SDL_EVENT_KEY_DOWN || e.key.repeat || text_active_)
            {
                continue;
            }
#ifndef GAMIC_SHIPPING // dev hotkeys
            switch (e.key.scancode)
            {
            case SDL_SCANCODE_ESCAPE:
                quit_ = true;
                break;
            case SDL_SCANCODE_P:
                paused_ = !paused_;
                break;
            case SDL_SCANCODE_PERIOD:
                step_once_ = true;
                break;
            case SDL_SCANCODE_F1:
                inspector_.toggle();
                break;
            case SDL_SCANCODE_F2:
                fly_cam_ = !fly_cam_;
                if (fly_cam_)
                {
                    fly_pos_ = last_cam_pos_;
                    Vec3 f = rotate(last_cam_rot_, {0, 0, -1});
                    fly_yaw_ = std::atan2(-f.x, -f.z);
                    fly_pitch_ = std::asin(clampf(f.y, -1, 1));
                }
                break;
            case SDL_SCANCODE_F3:
                physics_debug_ = !physics_debug_;
                break;
            case SDL_SCANCODE_F6:
                init_game(seed_);
                toast_ = "state reset", toast_until_ = now_seconds() + 2.0;
                break;
            case SDL_SCANCODE_F12:
                screenshot_request = "out/screenshots/tick_" + std::to_string(tick_) + ".png";
                break;
            case SDL_SCANCODE_F5:
            {
                std::string err;
                if (!reload_game(&err))
                {
                    GAMIC_ERROR("host", "reload failed: %s", err.c_str());
                }
                break;
            }
            default:
                break;
            }
#endif
            for (int a = 0; a < action_map_.count(); ++a)
            {
                for (int sc : action_map_.scancodes(a))
                {
                    if (sc == static_cast<int>(e.key.scancode) && !fly_cam_)
                    {
                        latched_down_[a] = 1;
                    }
                }
            }
        }

        if (args_.hot_reload)
        {
            std::string err;
            if (game_.poll_reload(&err))
            {
                if (!register_game_types(true, &err))
                {
                    GAMIC_ERROR("host", "%s", err.c_str());
                }
                const GamicGameExports* ex = game_.exports();
                game_.guarded("on_reload", [&] { ex->on_reload(state_.data(), &api_); });
                GAMIC_INFO("host", "game reloaded (generation %d)", game_.generation());
                toast_ = "game reloaded", toast_until_ = now_seconds() + 2.0;
            }
            else if (!err.empty())
            {
                GAMIC_ERROR("host", "hot reload failed: %s", err.c_str());
            }
            renderer_.poll_shader_reload();
            ui_.poll_reload();
        }
        poll_debug_server();

        if (background_)
        {
            // Hold everything: no ticks, no GPU work; the song waits at its position.
            if (music_.playing())
            {
                music_.sync(music_.time(tick_, timestep_.step), true);
            }
            if (!was_background_)
            {
                renderer_.drop_surface(); // Android: the window's surface goes away
            }
            was_background_ = true;
            SDL_Delay(50);
            return !quit_;
        }
        if (was_background_)
        {
            loop_last_ = now_seconds(), was_background_ = false; // no time jump on return
            renderer_.recreate_surface();
        }
        if (services_.ad_showing() != ad_hold_)
        {
            // a full-screen ad: the game waits, silent; no time jump after
            ad_hold_ = services_.ad_showing();
            audio_.set_muted(ad_hold_);
            loop_last_ = now_seconds();
        }
        if (ad_hold_)
        {
            if (music_.playing())
            {
                music_.sync(music_.time(tick_, timestep_.step), true);
            }
            SDL_PumpEvents();
            SDL_Delay(16);
            return !quit_;
        }

        double now = now_seconds();
        double dt = std::min(now - loop_last_, 0.25);
        loop_last_ = now;
        if (dt > 0)
        {
            fps_ = fps_ * 0.95f + static_cast<float>(1.0 / dt) * 0.05f;
        }
        if (fly_cam_)
        {
            update_fly_camera(static_cast<float>(dt));
        }

        int steps = 0;
        if (!paused_)
        {
            steps = timestep_.advance(dt);
        }
        else if (step_once_)
        {
            steps = 1;
        }
        step_once_ = false;
        for (int s = 0; s < steps && !game_.faulted(); ++s)
        {
            sample_keyboard();
            tick();
        }
        frame_wall_ = now;
        frame_sim_ = static_cast<double>(tick_) * timestep_.step + (paused_ ? 0.0 : timestep_.accumulator);
        audio_.update();

        std::string shot = screenshot_request;
        if (shot.empty() && !pending_screenshots_.empty())
        {
            shot = pending_screenshots_.front().second;
        }
        bool ok = render_frame(paused_ ? 1.0f : timestep_.alpha(), shot);
        for (auto& [client, path] : pending_screenshots_)
        {
            server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}});
        }
        if (pending_screenshots_.size() > 1)
        {
            GAMIC_WARN("debug",
                       "multiple screenshots requested in one frame; only the first path was written");
        }
        pending_screenshots_.clear();
        for (auto& [client, path] : pending_window_captures_)
        {
            server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}, {"window", true}});
        }
        pending_window_captures_.clear();
        screenshot_request.clear();

#ifndef GAMIC_SHIPPING
        char title[160];
        std::snprintf(title, sizeof(title), "gamic — %s — tick %llu%s%s%s", game_.exports()->name,
                      static_cast<unsigned long long>(tick_), paused_ ? " [paused]" : "",
                      game_.faulted() ? " [CRASHED]" : "", args_.record.empty() ? "" : " [REC]");
        SDL_SetWindowTitle(window_, title);
#endif
    }
    return !quit_;
}

// ---- Serve (headless, remote-controlled) ------------------------------------------------------
int App::run_serve()
{
    scene_override_ = args_.scene;
    init_game(args_.seed.value_or(1));
    if (std::string e; !args_.load_state.empty() && !load_state(args_.load_state, &e))
    {
        GAMIC_ERROR("state", "%s", e.c_str());
    }
    paused_ = true;
    double last = now_seconds();
    GAMIC_INFO("serve", "serving \"%s\" on port %d (paused; send {\"cmd\":\"step\"} or \"resume\")",
               game_.exports()->name, server_.port());
    while (!quit_)
    {
        poll_debug_server();
        double now = now_seconds();
        double dt = std::min(now - last, 0.25);
        last = now;
        if (!paused_)
        {
            for (int s = timestep_.advance(dt); s > 0 && !game_.faulted(); --s)
            {
                std::copy(injected_.begin(), injected_.end(), raw_actions_.begin());
                tick();
            }
        }
        if (!pending_screenshots_.empty())
        {
            for (auto& [client, path] : pending_screenshots_)
            {
                bool ok = render_frame(1.0f, path) && renderer_.has_gpu();
                server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}});
            }
            pending_screenshots_.clear();
        }
        SDL_Delay(paused_ ? 2 : 1);
    }
    return kExitOk;
}

} // namespace gamic
