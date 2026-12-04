// gamic_text.h — part of gamic.h (include that): format(), input actions and events (Input), and clicks on
// UI documents (UiAction).
#pragma once

#include <gamic/game.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace gamic {

// printf into a fixed buffer: ui.label_in(row, format("score %d", score)).
struct Text
{
    char str[256];
    operator const char*() const { return str; } // NOLINT(google-explicit-constructor)
};

// printf-style text, up to 255 characters (longer is cut).
#if defined(__clang__) || defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
inline Text format(const char* fmt, ...)
{
    Text text{};
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text.str, sizeof(text.str), fmt, args);
    va_end(args);
    return text;
}

// Named actions from assets/config/input.json, the pointer, the mouse and gamepads, this tick.
class Input
{
public:
    explicit Input(const GamicEngineAPI* api) : api_(api) {}

    // Whether the action is held.
    bool down(const char* action) const { return api_->action_down(action_id(action)); }
    // Whether the action went down this tick.
    bool pressed(const char* action) const { return api_->action_pressed(action_id(action)); }
    // Whether the action went up this tick.
    bool released(const char* action) const { return api_->action_released(action_id(action)); }

    // 2D axis from the actions <name>_left, <name>_right, <name>_down, <name>_up.
    // x = right, y = up, length <= 1 (diagonals are normalized).
    Vec2 axis(const char* name) const
    {
        auto held = [&](const char* direction)
        {
            return down(format("%s_%s", name, direction)) ? 1.0f : 0.0f;
        };
        return normalize_or_zero(Vec2{held("right") - held("left"), held("up") - held("down")});
    }

    // The pointer (mouse or first touch) this tick, in virtual px.
    GamicPointer pointer() const
    {
        GamicPointer state{};
        api_->pointer(&state);
        return state;
    }
    // Gamepad sticks (+y up, dead zone applied) and triggers this tick; buttons are actions ("Pad:A" in
    // input.json).
    GamicGamepad gamepad() const
    {
        GamicGamepad state{};
        api_->gamepad(&state);
        return state;
    }
    // Mouse motion/wheel/buttons this tick (camera orbit and zoom): bit 1 of buttons = right held.
    GamicMouse mouse() const
    {
        GamicMouse state{};
        api_->mouse(&state);
        return state;
    }

    // Events delivered this tick, oldest first, with sub-tick timestamps (`time`, `music_time`).
    // Use them when the exact moment matters (rhythm judging, swipes); `pressed`/`down` otherwise.
    std::vector<GamicInputEvent> events() const
    {
        std::vector<GamicInputEvent> out(16);
        uint32_t count = api_->input_events(out.data(), static_cast<uint32_t>(out.size()));
        if (count > out.size())
        {
            out.resize(count);
            count = api_->input_events(out.data(), count);
        }
        out.resize(count);
        return out;
    }
    // Whether an event is of this action.
    static bool is(const GamicInputEvent& event, const char* action)
    {
        return event.action == action_id(action);
    }

private:
    const GamicEngineAPI* api_;
};

// A click on a UI document element with data-event-click="action('name', args...)".
struct UiAction
{
    GamicUiAction raw;
    // Whether the action has this name.
    bool is(const char* name) const { return std::strcmp(raw.name, name) == 0; }
    // The id of the clicked element ("" if it has none).
    const char* element() const { return raw.element; }
    // Argument i as text ("" past the last).
    const char* text(uint32_t i) const { return i < raw.arg_count ? raw.args[i] : ""; }
    // Argument i as a number; fallback past the last or when it isn't one.
    double number(uint32_t i, double fallback = 0) const
    {
        if (i >= raw.arg_count)
        {
            return fallback;
        }
        char* end = nullptr;
        const double value = std::strtod(raw.args[i], &end);
        return end != raw.args[i] ? value : fallback;
    }
};

} // namespace gamic
