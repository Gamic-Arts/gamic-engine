// The engine's top level: run, the game's lifecycle (init, hot reload, tick), input events, dumps, and the
// serve loop. Setup: app_setup.cpp. The windowed loop: app_windowed.cpp. Scenarios: app_scenario.cpp.
#include "app/app.h"

#include "core/log.h"

#include <gamic/game.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace gamic {
namespace fs = std::filesystem;

namespace {

constexpr double kToastSeconds = 2.0;

std::string join_notes(const std::vector<std::string>& notes)
{
    std::string joined;
    for (const std::string& note : notes)
    {
        joined += " " + note;
    }
    return joined;
}

const char* speech_state_name(SpeechState state)
{
    switch (state)
    {
    case SpeechState::Listening:
        return "listening";
    case SpeechState::Idle:
        return "idle";
    default:
        return "unavailable";
    }
}

} // namespace

App::App() = default;
App::~App() = default;

double App::now_seconds()
{
    return static_cast<double>(SDL_GetTicksNS()) * 1e-9;
}

// ---- Input events and queries -----------------------------------------------------------------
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
    GamicInputEvent event{};
    event.kind = kind;
    event.pointer_id = id;
    event.position = pos;
    event.time = time;
    input_events_.push(event, deliver);
}

void App::push_action_event(int action, bool down, double time, uint64_t deliver)
{
    GamicInputEvent event{};
    event.kind = down ? GAMIC_ACTION_DOWN : GAMIC_ACTION_UP;
    event.action = action_id(action_map_.name(action).c_str());
    event.time = time;
    input_events_.push(event, deliver);
}

void App::mouse_button(int button, bool down, double time, uint64_t deliver)
{
    const uint32_t bit = 1u << button;
    mouse_acc_.buttons = down ? (mouse_acc_.buttons | bit) : (mouse_acc_.buttons & ~bit);
    if (down)
    {
        mouse_latched_ |= bit;
    }
    for (int action = 0; action < action_map_.count(); ++action)
    {
        for (int code : action_map_.scancodes(action))
        {
            if (code == kMouseCodeBase + button)
            {
                push_action_event(action, down, time, deliver);
            }
        }
    }
}

GamicPointer App::api_pointer() const
{
    return {pointer_pos_, pointer_down_, pointer_down_ && !pointer_prev_, !pointer_down_ && pointer_prev_};
}

bool App::api_action(GamicActionId id, int kind) const
{
    const int index = action_map_.index_of(id);
    if (index < 0)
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
    switch (kind)
    {
    case 0:
        return actions_.down(index);
    case 1:
        return actions_.pressed(index);
    default:
        return actions_.released(index);
    }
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
        args_.width = scenario_.width;
        args_.height = scenario_.height;
        args_.size_given = true;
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
    int code = kExitOk;
    if (args_.validate)
    {
        code = run_validate();
    }
    else if (args_.serve)
    {
        code = run_serve();
    }
    else if (args_.headless)
    {
        code = run_headless();
    }
    else
    {
        code = run_windowed();
    }
    teardown();
    return code;
}

// ---- Game lifecycle ---------------------------------------------------------------------------
bool App::register_game_types(bool reloading, std::string* error)
{
    const GamicGameExports* exports = game_.exports();
    TypeInfo state_type = type_from_desc(*exports->state_type, false);
    if (!reloading || state_.empty())
    {
        state_ = state_type.defaults;
    }
    else if (state_type.layout_hash != state_type_.layout_hash)
    {
        std::vector<uint8_t> migrated = state_type.defaults;
        migrate_instance(state_type_, state_.data(), state_type, migrated.data());
        GAMIC_WARN("host", "game state %s layout changed, migrated:%s", state_type.name.c_str(),
                   join_notes(describe_layout_change(state_type_, state_type)).c_str());
        state_ = std::move(migrated);
    }
    state_type_ = std::move(state_type);
    if (state_.empty())
    {
        state_.resize(1);
    }
    for (uint32_t i = 0; i < exports->component_count; ++i)
    {
        std::vector<std::string> notes;
        const TypeInfo type = type_from_desc(*exports->components[i], false);
        if (!world_.register_type(type, &notes, error))
        {
            return false;
        }
        if (!notes.empty())
        {
            GAMIC_WARN("host", "component %s layout changed, migrated:%s", type.name.c_str(),
                       join_notes(notes).c_str());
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
    const auto seconds = static_cast<time_t>(std::floor(local));
    std::tm calendar{};
    gmtime_r(&seconds, &calendar);
    out->year = calendar.tm_year + 1900;
    out->month = calendar.tm_mon + 1;
    out->day = calendar.tm_mday;
    out->hour = calendar.tm_hour;
    out->minute = calendar.tm_min;
    out->second = calendar.tm_sec;
    out->weekday = calendar.tm_wday;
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
    const GamicGameExports* exports = game_.exports();
    game_.guarded("init", [&] { exports->init(state_.data(), &api_, &info); });
}

bool App::reload_game(std::string* error)
{
    if (!game_.reload(error) || !register_game_types(true, error))
    {
        return false;
    }
    after_reload();
    return true;
}

void App::after_reload()
{
    const GamicGameExports* exports = game_.exports();
    game_.guarded("on_reload", [&] { exports->on_reload(state_.data(), &api_); });
    GAMIC_INFO("host", "game reloaded (generation %d)", game_.generation());
    toast_ = "game reloaded";
    toast_until_ = now_seconds() + kToastSeconds;
}

bool App::tick()
{
    snapshot_transforms();
    mouse_tick_ = mouse_acc_;
    mouse_tick_.buttons |= mouse_latched_; // a click between ticks is held for this one (like the pointer)
    mouse_acc_.delta = {0, 0};             // buttons stay as held
    mouse_acc_.wheel = 0;
    step_actions();
    sample_pointer();
    game_cmds_.swap(game_cmds_pending_);
    game_cmds_pending_.clear();
    const double time = static_cast<double>(tick_) * timestep_.step;
    speech_.begin_tick(time);
    mic_.poll();
    services_.tick();
    record_tick();
    input_events_.begin_tick(tick_, timestep_.step,
                             [&](double event_time) { return music_.time_at(event_time, timestep_.step); });
    GamicFrameInfo frame{tick_,    timestep_.step, time,     renderer_.width(), renderer_.height(),
                         safe_[0], safe_[1],       safe_[2], safe_[3]};
    const GamicGameExports* exports = game_.exports();
    // a back swipe owns the pointer: the UI's press is let go away from everything (no click, no scroll)
    const bool swiping = back_swipe_.claimed();
    ui_.set_back_swipe(back_swipe_.shown(), back_swipe_.progress(), back_swipe_.at());
    ui_.begin_tick(time, swiping ? Vec2{-100000, -100000} : pointer_pos_, pointer_down_ && !swiping);
    if (!game_.guarded("update", [&] { exports->update(state_.data(), &api_, &frame); }))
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

// This tick's actions from the raw ones; mouse buttons held (or clicked since the last tick) press their
// "Mouse:" actions, and a back swipe that completed last tick presses its actions now.
void App::step_actions()
{
    const uint32_t mouse_buttons = fly_cam_ ? 0u : mouse_tick_.buttons;
    mouse_latched_ = 0;
    if (!back_fire_ && mouse_buttons == 0)
    {
        actions_.step(raw_actions_);
        return;
    }
    std::vector<uint8_t> raw = raw_actions_;
    for (int action = 0; action < action_map_.count(); ++action)
    {
        for (int code : action_map_.scancodes(action))
        {
            const bool mouse_held =
                is_mouse_code(code) && (mouse_buttons & (1u << (code - kMouseCodeBase))) != 0;
            if ((back_fire_ && code == kGestureBack) || mouse_held)
            {
                raw[action] = 1;
            }
        }
    }
    actions_.step(raw);
    back_fire_ = false;
}

// The pointer this tick (a press between ticks still counts), and the back swipe it may start.
void App::sample_pointer()
{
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
}

nlohmann::json App::dump()
{
    nlohmann::json out;
    out["tick"] = tick_;
    out["game"] = game_.exports() ? game_.exports()->name : "";
    out["state"] = serializer_->instance_to_json(state_type_, state_.data());
    out["entities"] = serializer_->world_to_json();
    if (nlohmann::json music = music_.status(tick_, timestep_.step); !music.is_null())
    {
        out["music"] = music;
    }
    out["bgm"] = {{"blob", audio_.bgm_name()}, {"volume", audio_.bgm_volume()}}; // blob "" = none playing
    out["services"] = services_.dump();
    if (speech_.state() != SpeechState::Idle || !speech_.reason().empty())
    {
        out["speech"] = {{"state", speech_state_name(speech_.state())}, {"reason", speech_.reason()}};
    }
    if (ui_.ready())
    {
        nlohmann::json ui = ui_.dump();
        if (!ui["documents"].empty())
        {
            out["ui"] = ui;
        }
    }
    if (!blobs_.empty())
    {
        nlohmann::json blobs = nlohmann::json::object();
        for (const auto& [name, bytes] : blobs_)
        {
            blobs[name] = bytes.size();
        }
        out["blobs"] = blobs;
    }
    if (websockets_.count() > 0)
    {
        out["websockets"] = websockets_.count();
    }
    return out;
}

// ---- Serve (headless, remote-controlled) ------------------------------------------------------
int App::run_serve()
{
    scene_override_ = args_.scene;
    init_game(args_.seed.value_or(1));
    if (std::string error; !args_.load_state.empty() && !load_state(args_.load_state, &error))
    {
        GAMIC_ERROR("state", "%s", error.c_str());
    }
    paused_ = true;
    double last = now_seconds();
    GAMIC_INFO("serve", "serving \"%s\" on port %d (paused; send {\"cmd\":\"step\"} or \"resume\")",
               game_.exports()->name, server_.port());
    while (!quit_)
    {
        poll_debug_server();
        const double now = now_seconds();
        const double dt = std::min(now - last, 0.25);
        last = now;
        if (!paused_)
        {
            for (int steps = timestep_.advance(dt); steps > 0 && !game_.faulted(); --steps)
            {
                std::copy(injected_.begin(), injected_.end(), raw_actions_.begin());
                tick();
            }
        }
        for (auto& [client, path] : pending_screenshots_)
        {
            const bool ok = render_frame(1.0f, path) && renderer_.has_gpu();
            server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}});
        }
        pending_screenshots_.clear();
        SDL_Delay(paused_ ? 2 : 1);
    }
    return kExitOk;
}

} // namespace gamic
