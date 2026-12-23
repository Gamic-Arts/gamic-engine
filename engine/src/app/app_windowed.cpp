// The windowed loop: SDL events (pointer, touch, keys, gamepads, text input), hot reload, the mobile
// background and full-screen ads, fixed-step ticks, and rendering with the debug server's screenshots.
#include "app/app.h"

#include "core/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <ctime>

namespace gamic {
namespace {

// SDL_TOUCH_MOUSEID without its C-style cast: mouse events synthesized from touches (we use the finger
// events).
constexpr SDL_MouseID kTouchMouse = static_cast<SDL_MouseID>(-1);
constexpr double kToastSeconds = 2.0;
constexpr float kFlyLookSpeed = 0.004f; // radians per mouse px

// Mobile: iOS/Android forbid GPU work in the background (iOS loses the device). The flag is set from an
// event watch, i.e. as soon as the OS announces it, not when the event is next polled.
bool on_lifecycle_event(void* flag, SDL_Event* event)
{
    auto* background = static_cast<std::atomic<bool>*>(flag);
    if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND || event->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    {
        *background = true;
    }
    if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND)
    {
        *background = false;
    }
    return true;
}

// GamicMouse.buttons bit index of an SDL mouse button (-1 for the others).
int mouse_button_index(uint8_t button)
{
    switch (button)
    {
    case SDL_BUTTON_LEFT:
        return 0;
    case SDL_BUTTON_RIGHT:
        return 1;
    case SDL_BUTTON_MIDDLE:
        return 2;
    default:
        return -1;
    }
}

uint32_t finger_kind(uint32_t type)
{
    if (type == SDL_EVENT_FINGER_DOWN)
    {
        return GAMIC_POINTER_DOWN;
    }
    return type == SDL_EVENT_FINGER_UP ? GAMIC_POINTER_UP : GAMIC_POINTER_MOVE;
}

// A text field's editing keys (repeats too: hold Backspace); nothing for other keys.
std::optional<UiKey> editing_key(SDL_Scancode scancode)
{
    switch (scancode)
    {
    case SDL_SCANCODE_BACKSPACE:
        return UiKey::Backspace;
    case SDL_SCANCODE_DELETE:
        return UiKey::Delete;
    case SDL_SCANCODE_LEFT:
        return UiKey::Left;
    case SDL_SCANCODE_RIGHT:
        return UiKey::Right;
    case SDL_SCANCODE_HOME:
        return UiKey::Home;
    case SDL_SCANCODE_END:
        return UiKey::End;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        return UiKey::Enter;
    default:
        return std::nullopt;
    }
}

} // namespace

int App::run_windowed()
{
    windowed_begin();
    while (windowed_frame())
    {
    }
    return windowed_end();
}

void App::windowed_begin()
{
    SDL_AddEventWatch(on_lifecycle_event, &background_);
    // the player's calendar clock: now, in the local time zone
    const time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    set_clock(static_cast<double>(now), local.tm_gmtoff);
    fit_to_window();
    scene_override_ = args_.scene;
    init_game(args_.seed.value_or(1));
    if (std::string error; !args_.load_state.empty() && !load_state(args_.load_state, &error))
    {
        GAMIC_ERROR("state", "%s", error.c_str());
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
    fit_to_window();
    update_text_input();
    SDL_Event event;
    while (SDL_PollEvent(&event))
    {
        handle_event(event);
    }
    if (args_.hot_reload)
    {
        poll_hot_reload();
    }
    poll_debug_server();
    if (hold_frame())
    {
        return !quit_;
    }
    run_frame_ticks();
    render_and_reply();
#ifndef GAMIC_SHIPPING
    char title[160];
    std::snprintf(title, sizeof(title), "gamic — %s — tick %llu%s%s%s", game_.exports()->name,
                  static_cast<unsigned long long>(tick_), paused_ ? " [paused]" : "",
                  game_.faulted() ? " [CRASHED]" : "", args_.record.empty() ? "" : " [REC]");
    SDL_SetWindowTitle(window_, title);
#endif
    return !quit_;
}

// Keys and gamepad buttons held now (and pressed since the last tick) -> this tick's raw actions.
void App::sample_keyboard()
{
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const bool blocked = fly_cam_ || inspector_.wants_keyboard() || text_active_;
    for (int action = 0; action < action_map_.count(); ++action)
    {
        bool down = latched_down_[action] != 0 || injected_[action] != 0;
        if (!blocked)
        {
            for (int code : action_map_.scancodes(action))
            {
                down = down || (code >= kPadCodeBase ? gamepads_.down(code) : keys[code]);
            }
        }
        raw_actions_[action] = down ? 1 : 0;
    }
    std::fill(latched_down_.begin(), latched_down_.end(), 0);
}

Vec2 App::window_to_virtual(float x, float y) const
{
    int pixel_width = 0;
    int pixel_height = 0;
    SDL_GetWindowSizeInPixels(window_, &pixel_width, &pixel_height);
    const float density = SDL_GetWindowPixelDensity(window_);
    const Renderer::Rect rect =
        renderer_.display_rect(static_cast<uint32_t>(pixel_width), static_cast<uint32_t>(pixel_height));
    if (rect.w <= 0 || rect.h <= 0)
    {
        return {0, 0};
    }
    return {(x * density - rect.x) * static_cast<float>(renderer_.width()) / rect.w,
            (y * density - rect.y) * static_cast<float>(renderer_.height()) / rect.h};
}

// A text field took or lost focus: the OS keyboard comes or goes.
void App::update_text_input()
{
    const bool typing = ui_.text_focused();
    if (typing == text_active_)
    {
        return;
    }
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

void App::handle_event(const SDL_Event& event)
{
    handle_text_event(event);
    if (inspector_.process_event(event))
    {
        return;
    }
    if (event.type == SDL_EVENT_QUIT)
    {
        quit_ = true;
    }
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data)
    {
        platform_.push_picked_file(event.drop.data);
    }
    const double time = sim_time_at(static_cast<double>(event.common.timestamp) * 1e-9);
    handle_pointer_event(event, time);
    handle_key_event(event, time);
    handle_gamepad_event(event, time);
    handle_mouse_state(event, time);
}

// Typing into a focused UI text field.
void App::handle_text_event(const SDL_Event& event)
{
    if (!text_active_)
    {
        return;
    }
    if (event.type == SDL_EVENT_TEXT_INPUT)
    {
        ui_.queue_text(event.text.text);
    }
    if (event.type == SDL_EVENT_KEY_DOWN)
    {
        if (const std::optional<UiKey> key = editing_key(event.key.scancode))
        {
            ui_.queue_key(*key);
        }
    }
}

// The pointer (the left mouse button, or a finger) and its timestamped events.
void App::handle_pointer_event(const SDL_Event& event, double time)
{
    if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which != kTouchMouse)
    {
        pointer_pos_ = window_to_virtual(event.motion.x, event.motion.y);
        if (pointer_raw_)
        {
            push_pointer_event(GAMIC_POINTER_MOVE, 0, pointer_pos_, time);
        }
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT && !fly_cam_ &&
        event.button.which != kTouchMouse)
    {
        pointer_pos_ = window_to_virtual(event.button.x, event.button.y);
        pointer_raw_ = true;
        pointer_latched_ = true;
        push_pointer_event(GAMIC_POINTER_DOWN, 0, pointer_pos_, time);
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT &&
        event.button.which != kTouchMouse && pointer_raw_)
    {
        pointer_raw_ = false;
        push_pointer_event(GAMIC_POINTER_UP, 0, window_to_virtual(event.button.x, event.button.y), time);
    }
    if (event.type != SDL_EVENT_FINGER_DOWN && event.type != SDL_EVENT_FINGER_MOTION &&
        event.type != SDL_EVENT_FINGER_UP)
    {
        return;
    }
    int window_width = 0;
    int window_height = 0;
    SDL_GetWindowSize(window_, &window_width, &window_height);
    const Vec2 position = window_to_virtual(event.tfinger.x * static_cast<float>(window_width),
                                            event.tfinger.y * static_cast<float>(window_height));
    const auto id = static_cast<uint32_t>(event.tfinger.fingerID) | 1u; // never 0 (= mouse)
    const uint32_t kind = finger_kind(event.type);
    push_pointer_event(kind, id, position, time);
    pointer_pos_ = position;
    if (kind == GAMIC_POINTER_DOWN)
    {
        pointer_raw_ = true;
        pointer_latched_ = true;
        gamepads_.set_last_used(false);
    }
    if (kind == GAMIC_POINTER_UP)
    {
        pointer_raw_ = false;
    }
}

// Keys: timestamped action events, dev hotkeys, and presses latched so a tap between ticks still counts.
void App::handle_key_event(const SDL_Event& event, double time)
{
    if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP)
    {
        return;
    }
    const int scancode = static_cast<int>(event.key.scancode);
    const bool down = event.type == SDL_EVENT_KEY_DOWN;
    if (down && !event.key.repeat)
    {
        gamepads_.set_last_used(false);
    }
    // typing in a text field: the keys are not game actions
    if (!event.key.repeat && !fly_cam_ && !inspector_.wants_keyboard() && !text_active_)
    {
        for (int action = 0; action < action_map_.count(); ++action)
        {
            for (int code : action_map_.scancodes(action))
            {
                if (code == scancode)
                {
                    push_action_event(action, down, time);
                }
            }
        }
    }
    if (!down || event.key.repeat || text_active_)
    {
        return;
    }
    handle_dev_hotkey(scancode);
    for (int action = 0; action < action_map_.count(); ++action)
    {
        for (int code : action_map_.scancodes(action))
        {
            if (code == scancode && !fly_cam_)
            {
                latched_down_[action] = 1;
            }
        }
    }
}

void App::handle_gamepad_event(const SDL_Event& event, double time)
{
    if (event.type == SDL_EVENT_GAMEPAD_ADDED)
    {
        gamepads_.added(event.gdevice.which);
    }
    if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
    {
        gamepads_.removed(event.gdevice.which);
    }
    if (event.type != SDL_EVENT_GAMEPAD_BUTTON_DOWN && event.type != SDL_EVENT_GAMEPAD_BUTTON_UP)
    {
        return;
    }
    // like keys: timestamped, and a tap between ticks still counts
    const bool down = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    if (down)
    {
        gamepads_.set_last_used(true);
    }
    const int button = gamepads_.code_of_button(event.gbutton.which, event.gbutton.button);
    for (int action = 0; action < action_map_.count() && button >= 0; ++action)
    {
        for (int code : action_map_.scancodes(action))
        {
            if (code != button)
            {
                continue;
            }
            push_action_event(action, down, time);
            if (down)
            {
                latched_down_[action] = 1;
            }
        }
    }
}

// The raw mouse for the game (motion, wheel, buttons, and the actions bound to them) and the fly camera's
// look.
void App::handle_mouse_state(const SDL_Event& event, double time)
{
    if (event.type == SDL_EVENT_MOUSE_MOTION && !fly_cam_ && event.motion.which != kTouchMouse)
    {
        mouse_acc_.delta.x += event.motion.xrel;
        mouse_acc_.delta.y += event.motion.yrel;
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL && !fly_cam_)
    {
        mouse_acc_.wheel += event.wheel.y;
    }
    if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
        event.button.which != kTouchMouse)
    {
        const int button = mouse_button_index(event.button.button);
        const bool down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        if (down)
        {
            gamepads_.set_last_used(false);
        }
        const bool held = button >= 0 && (mouse_acc_.buttons & (1u << button)) != 0;
        // a press the inspector takes is not the game's; a release only of a button the game saw go down
        if (button >= 0 && ((down && !inspector_.wants_mouse()) || (!down && held)))
        {
            mouse_button(button, down, time);
        }
    }
    if (event.type == SDL_EVENT_MOUSE_MOTION && fly_cam_ && (event.motion.state & SDL_BUTTON_RMASK))
    {
        fly_yaw_ -= event.motion.xrel * kFlyLookSpeed;
        fly_pitch_ = clampf(fly_pitch_ - event.motion.yrel * kFlyLookSpeed, -1.5f, 1.5f);
    }
}

// Escape quits (unless the game binds Escape to an action: then it is the game's, and closing the window
// quits), P pauses, . steps one tick, F1 inspector, F2 fly camera, F3 physics shapes, F5 reload the
// game, F6 reset its state, F12 screenshot. Not in shipping builds.
void App::handle_dev_hotkey([[maybe_unused]] int scancode)
{
#ifndef GAMIC_SHIPPING
    switch (scancode)
    {
    case SDL_SCANCODE_ESCAPE:
        if (!action_map_.binds_code(SDL_SCANCODE_ESCAPE))
        {
            quit_ = true;
        }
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
            const Vec3 forward = rotate(last_cam_rot_, {0, 0, -1});
            fly_yaw_ = std::atan2(-forward.x, -forward.z);
            fly_pitch_ = std::asin(clampf(forward.y, -1, 1));
        }
        break;
    case SDL_SCANCODE_F3:
        physics_debug_ = !physics_debug_;
        break;
    case SDL_SCANCODE_F5:
        if (std::string error; !reload_game(&error))
        {
            GAMIC_ERROR("host", "reload failed: %s", error.c_str());
        }
        break;
    case SDL_SCANCODE_F6:
        init_game(seed_);
        toast_ = "state reset";
        toast_until_ = now_seconds() + kToastSeconds;
        break;
    case SDL_SCANCODE_F12:
        screenshot_request_ = "out/screenshots/tick_" + std::to_string(tick_) + ".png";
        break;
    default:
        break;
    }
#endif
}

// A rebuilt game dylib, changed engine shaders, or changed UI documents: load them.
void App::poll_hot_reload()
{
    std::string error;
    if (game_.poll_reload(&error))
    {
        if (!register_game_types(true, &error))
        {
            GAMIC_ERROR("host", "%s", error.c_str());
        }
        after_reload();
    }
    else if (!error.empty())
    {
        GAMIC_ERROR("host", "hot reload failed: %s", error.c_str());
    }
    renderer_.poll_shader_reload();
    ui_.poll_reload();
}

bool App::hold_frame()
{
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
        return true;
    }
    if (was_background_)
    {
        loop_last_ = now_seconds(); // no time jump on return
        was_background_ = false;
        renderer_.recreate_surface();
    }
    if (services_.ad_showing() != ad_hold_)
    {
        // a full-screen ad: the game waits, silent; no time jump after
        ad_hold_ = services_.ad_showing();
        audio_.set_muted(ad_hold_);
        loop_last_ = now_seconds();
    }
    if (!ad_hold_)
    {
        return false;
    }
    if (music_.playing())
    {
        music_.sync(music_.time(tick_, timestep_.step), true);
    }
    SDL_PumpEvents();
    SDL_Delay(16);
    return true;
}

// The fixed-step ticks this frame's wall time covers (one when stepping while paused).
void App::run_frame_ticks()
{
    const double now = now_seconds();
    const double dt = std::min(now - loop_last_, 0.25);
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
    for (int step = 0; step < steps && !game_.faulted(); ++step)
    {
        sample_keyboard();
        tick();
    }
    frame_wall_ = now;
    frame_sim_ = static_cast<double>(tick_) * timestep_.step + (paused_ ? 0.0 : timestep_.accumulator);
    audio_.update();
}

// Draws the frame (writing the requested screenshot, if any) and answers the debug server's screenshot and
// window-capture requests.
void App::render_and_reply()
{
    std::string shot = screenshot_request_;
    if (shot.empty() && !pending_screenshots_.empty())
    {
        shot = pending_screenshots_.front().second;
    }
    const bool ok = render_frame(paused_ ? 1.0f : timestep_.alpha(), shot);
    for (auto& [client, path] : pending_screenshots_)
    {
        server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}});
    }
    if (pending_screenshots_.size() > 1)
    {
        GAMIC_WARN("debug", "multiple screenshots requested in one frame; only the first path was written");
    }
    pending_screenshots_.clear();
    for (auto& [client, path] : pending_window_captures_)
    {
        server_.reply(client, {{"ok", ok}, {"path", path}, {"tick", tick_}, {"window", true}});
    }
    pending_window_captures_.clear();
    screenshot_request_.clear();
}

} // namespace gamic
