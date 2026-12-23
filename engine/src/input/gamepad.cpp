// Gamepads: binding names, hot-plug, the polled state (see gamepad.h).
#include "input/gamepad.h"

#include "core/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

namespace gamic {

namespace {

struct Control
{
    const char* name;
    int button; // SDL_GamepadButton, or -1 for an axis control
    int axis;   // SDL_GamepadAxis
    int sign;   // stick direction (-1 / +1) or 0 for a trigger
};

// clang-format off
const Control kControls[] = {
    {"A", SDL_GAMEPAD_BUTTON_SOUTH, 0, 0}, {"B", SDL_GAMEPAD_BUTTON_EAST, 0, 0}, {"X", SDL_GAMEPAD_BUTTON_WEST, 0, 0},
    {"Y", SDL_GAMEPAD_BUTTON_NORTH, 0, 0}, {"Back", SDL_GAMEPAD_BUTTON_BACK, 0, 0}, {"Start", SDL_GAMEPAD_BUTTON_START, 0, 0},
    {"LB", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0, 0}, {"RB", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0, 0},
    {"L3", SDL_GAMEPAD_BUTTON_LEFT_STICK, 0, 0}, {"R3", SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0, 0},
    {"Up", SDL_GAMEPAD_BUTTON_DPAD_UP, 0, 0}, {"Down", SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0, 0},
    {"Left", SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0, 0}, {"Right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0, 0},
    {"LT", -1, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0}, {"RT", -1, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0},
    {"LeftStickLeft", -1, SDL_GAMEPAD_AXIS_LEFTX, -1}, {"LeftStickRight", -1, SDL_GAMEPAD_AXIS_LEFTX, 1},
    {"LeftStickUp", -1, SDL_GAMEPAD_AXIS_LEFTY, -1}, {"LeftStickDown", -1, SDL_GAMEPAD_AXIS_LEFTY, 1},
    {"RightStickLeft", -1, SDL_GAMEPAD_AXIS_RIGHTX, -1}, {"RightStickRight", -1, SDL_GAMEPAD_AXIS_RIGHTX, 1},
    {"RightStickUp", -1, SDL_GAMEPAD_AXIS_RIGHTY, -1}, {"RightStickDown", -1, SDL_GAMEPAD_AXIS_RIGHTY, 1},
};
// clang-format on
constexpr int kControlCount = static_cast<int>(sizeof kControls / sizeof kControls[0]);
constexpr float kDeadZone = 0.15f;  // stick deflection below this reads as centered
constexpr float kPressPoint = 0.5f; // a trigger or stick direction past this counts as a held button

// An axis as -1..1 (sticks) or 0..1 (triggers).
float axis(SDL_Gamepad* pad, int axis_index)
{
    return static_cast<float>(SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(axis_index))) / 32767.0f;
}

// A stick with a radial dead zone, rescaled so it still reaches 1; +y is up.
GamicVec2 stick(float x, float y)
{
    const float length = std::sqrt(x * x + y * y);
    if (length < kDeadZone)
    {
        return {0, 0};
    }
    const float scale = std::min(1.0f, (length - kDeadZone) / (1.0f - kDeadZone)) / length;
    return {x * scale, -y * scale};
}

// Whether a pad's face buttons arrive swapped (A with B, X with Y). GameSir's pads are labelled like an Xbox
// pad but introduce themselves to a phone as a Switch Pro Controller, and SDL places a Switch pad's buttons
// by Nintendo's labels: the bottom button, marked A, then reads as the right one.
bool faces_swapped(SDL_Gamepad* pad)
{
    const char* name = SDL_GetGamepadName(pad);
    return name && SDL_GetGamepadType(pad) == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO &&
           SDL_strncasecmp(name, "GameSir", 7) == 0;
}

// The face button on the other side of the swap; any other button is itself.
int swapped_face(int button)
{
    switch (button)
    {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return SDL_GAMEPAD_BUTTON_EAST;
    case SDL_GAMEPAD_BUTTON_EAST:
        return SDL_GAMEPAD_BUTTON_SOUTH;
    case SDL_GAMEPAD_BUTTON_WEST:
        return SDL_GAMEPAD_BUTTON_NORTH;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return SDL_GAMEPAD_BUTTON_WEST;
    default:
        return button;
    }
}

// Whether a control is held on this pad.
bool held(SDL_Gamepad* pad, bool swapped, const Control& control)
{
    if (control.button >= 0)
    {
        const int button = swapped ? swapped_face(control.button) : control.button;
        return SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(button));
    }
    const float value = axis(pad, control.axis);
    return control.sign == 0 ? value > kPressPoint : value * static_cast<float>(control.sign) > kPressPoint;
}

} // namespace

int pad_code(const std::string& name)
{
    if (name.rfind("Pad:", 0) != 0)
    {
        return -1;
    }
    const std::string control = name.substr(4);
    for (int i = 0; i < kControlCount; ++i)
    {
        if (control == kControls[i].name)
        {
            return kPadCodeBase + i;
        }
    }
    return -1;
}

std::string pad_names()
{
    std::string names;
    for (int i = 0; i < kControlCount; ++i)
    {
        names += (i ? ", Pad:" : "Pad:") + std::string(kControls[i].name);
    }
    return names;
}

Gamepads::~Gamepads()
{
    for (const Pad& pad : pads_)
    {
        SDL_CloseGamepad(static_cast<SDL_Gamepad*>(pad.handle));
    }
}

void Gamepads::added(uint32_t id)
{
    if (SDL_Gamepad* pad = SDL_OpenGamepad(id))
    {
        const bool swapped = faces_swapped(pad);
        pads_.push_back({pad, swapped});
        const char* name = SDL_GetGamepadName(pad);
        const char* type = SDL_GetGamepadStringForType(SDL_GetGamepadType(pad));
        GAMIC_INFO("input", "gamepad connected: %s (type %s, %04x:%04x%s)", name ? name : "?",
                   type ? type : "?", SDL_GetGamepadVendor(pad), SDL_GetGamepadProduct(pad),
                   swapped ? ", face buttons unswapped" : "");
    }
}

void Gamepads::removed(uint32_t id)
{
    for (auto it = pads_.begin(); it != pads_.end(); ++it)
    {
        if (SDL_GetGamepadID(static_cast<SDL_Gamepad*>(it->handle)) == id)
        {
            SDL_CloseGamepad(static_cast<SDL_Gamepad*>(it->handle));
            pads_.erase(it);
            GAMIC_INFO("input", "gamepad disconnected");
            return;
        }
    }
}

bool Gamepads::down(int code) const
{
    const int index = code - kPadCodeBase;
    if (index < 0 || index >= kControlCount)
    {
        return false;
    }
    for (const Pad& pad : pads_)
    {
        if (held(static_cast<SDL_Gamepad*>(pad.handle), pad.swapped_faces, kControls[index]))
        {
            return true;
        }
    }
    return false;
}

int Gamepads::code_of_button(uint32_t id, int sdl_button) const
{
    int button = sdl_button;
    for (const Pad& pad : pads_)
    {
        if (pad.swapped_faces && SDL_GetGamepadID(static_cast<SDL_Gamepad*>(pad.handle)) == id)
        {
            button = swapped_face(sdl_button);
        }
    }
    for (int i = 0; i < kControlCount; ++i)
    {
        if (kControls[i].button == button)
        {
            return kPadCodeBase + i;
        }
    }
    return -1;
}

GamicGamepad Gamepads::state() const
{
    GamicGamepad result{};
    result.left = simulated_left_;
    result.right = simulated_right_;
    result.connected = !pads_.empty();
    for (const Pad& entry : pads_)
    {
        auto* pad = static_cast<SDL_Gamepad*>(entry.handle);
        const GamicVec2 left = stick(axis(pad, SDL_GAMEPAD_AXIS_LEFTX), axis(pad, SDL_GAMEPAD_AXIS_LEFTY));
        const GamicVec2 right = stick(axis(pad, SDL_GAMEPAD_AXIS_RIGHTX), axis(pad, SDL_GAMEPAD_AXIS_RIGHTY));
        const float left_trigger = std::max(0.0f, axis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        const float right_trigger = std::max(0.0f, axis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        const bool in_use = left.x != 0 || left.y != 0 || right.x != 0 || right.y != 0 || left_trigger > 0 ||
                            right_trigger > 0;
        if (in_use)
        {
            last_used_ = true;
            result.left = left;
            result.right = right;
            result.left_trigger = left_trigger;
            result.right_trigger = right_trigger;
            break;
        }
    }
    result.last_used = last_used_ && result.connected;
    return result;
}

void Gamepads::simulate(bool left, GamicVec2 value)
{
    (left ? simulated_left_ : simulated_right_) = value;
}

} // namespace gamic
