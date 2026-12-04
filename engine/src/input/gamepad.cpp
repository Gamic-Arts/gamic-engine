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

float axis(SDL_Gamepad* p, int a)
{
    return static_cast<float>(SDL_GetGamepadAxis(p, static_cast<SDL_GamepadAxis>(a))) / 32767.0f;
}

GamicVec2 stick(float x, float y)
{ // radial dead zone, rescaled; +y up
    const float m = std::sqrt(x * x + y * y);
    if (m < 0.15f)
    {
        return {0, 0};
    }
    const float k = std::min(1.0f, (m - 0.15f) / 0.85f) / m;
    return {x * k, -y * k};
}

} // namespace

int pad_code(const std::string& name)
{
    if (name.rfind("Pad:", 0) != 0)
    {
        return -1;
    }
    const std::string n = name.substr(4);
    for (int i = 0; i < kControlCount; ++i)
    {
        if (n == kControls[i].name)
        {
            return kPadCodeBase + i;
        }
    }
    return -1;
}

std::string pad_names()
{
    std::string s;
    for (int i = 0; i < kControlCount; ++i)
    {
        s += (i ? ", Pad:" : "Pad:") + std::string(kControls[i].name);
    }
    return s;
}

Gamepads::~Gamepads()
{
    for (void* p : pads_)
    {
        SDL_CloseGamepad(static_cast<SDL_Gamepad*>(p));
    }
}

void Gamepads::added(uint32_t id)
{
    if (SDL_Gamepad* p = SDL_OpenGamepad(id))
    {
        pads_.push_back(p);
        GAMIC_INFO("input", "gamepad connected: %s", SDL_GetGamepadName(p) ? SDL_GetGamepadName(p) : "?");
    }
}

void Gamepads::removed(uint32_t id)
{
    for (auto it = pads_.begin(); it != pads_.end(); ++it)
    {
        if (SDL_GetGamepadID(static_cast<SDL_Gamepad*>(*it)) == id)
        {
            SDL_CloseGamepad(static_cast<SDL_Gamepad*>(*it));
            pads_.erase(it);
            GAMIC_INFO("input", "gamepad disconnected");
            return;
        }
    }
}

bool Gamepads::down(int code) const
{
    const int i = code - kPadCodeBase;
    if (i < 0 || i >= kControlCount)
    {
        return false;
    }
    const Control& c = kControls[i];
    for (void* v : pads_)
    {
        auto* p = static_cast<SDL_Gamepad*>(v);
        if (c.button >= 0 ? SDL_GetGamepadButton(p, static_cast<SDL_GamepadButton>(c.button))
            : c.sign == 0 ? axis(p, c.axis) > 0.5f
                          : axis(p, c.axis) * static_cast<float>(c.sign) > 0.5f)
        {
            return true;
        }
    }
    return false;
}

int Gamepads::code_of_button(int b) const
{
    for (int i = 0; i < kControlCount; ++i)
    {
        if (kControls[i].button == b)
        {
            return kPadCodeBase + i;
        }
    }
    return -1;
}

GamicGamepad Gamepads::state() const
{
    GamicGamepad g{};
    g.left = sim_left_, g.right = sim_right_;
    g.connected = !pads_.empty();
    for (void* v : pads_)
    {
        auto* p = static_cast<SDL_Gamepad*>(v);
        const GamicVec2 l = stick(axis(p, SDL_GAMEPAD_AXIS_LEFTX), axis(p, SDL_GAMEPAD_AXIS_LEFTY));
        const GamicVec2 r = stick(axis(p, SDL_GAMEPAD_AXIS_RIGHTX), axis(p, SDL_GAMEPAD_AXIS_RIGHTY));
        const float lt = std::max(0.0f, axis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)),
                    rt = std::max(0.0f, axis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        if (l.x != 0 || l.y != 0 || r.x != 0 || r.y != 0 || lt > 0 || rt > 0)
        { // the pad being used
            g.left = l, g.right = r, g.left_trigger = lt, g.right_trigger = rt;
            break;
        }
    }
    return g;
}

void Gamepads::simulate(bool left, GamicVec2 v)
{
    (left ? sim_left_ : sim_right_) = v;
}

} // namespace gamic
