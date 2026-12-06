// Input is action-based: the game never sees keys, only named actions from
// assets/config/input.json. Headless scenarios drive the same actions directly.
#pragma once

#include <gamic/game_api.h>

#include <nlohmann/json_fwd.hpp>

#include <string>
#include <vector>

namespace gamic {

// Action codes of the mouse buttons: "Mouse:Left" = kMouseCodeBase, "Mouse:Right" + 1, "Mouse:Middle" + 2
// (below kGestureBack; bit i of GamicMouse.buttons is code kMouseCodeBase + i).
constexpr int kMouseCodeBase = 1500;
constexpr int kMouseButtonCount = 3;

// Whether an action code is a mouse button.
constexpr bool is_mouse_code(int code)
{
    return code >= kMouseCodeBase && code < kMouseCodeBase + kMouseButtonCount;
}

class ActionMap
{
public:
    // Loads the bindings from input.json's contents:
    //   { "actions": { "move_left": ["A", "Left", "Pad:LeftStickLeft"], ... } }
    // Keys are SDL scancode names, gamepad controls are "Pad:<control>" (input/gamepad.h; codes >=
    // kPadCodeBase), mouse buttons are "Mouse:Left" / "Mouse:Right" / "Mouse:Middle" (kMouseCodeBase + i),
    // and "Gesture:Back" is the back swipe (input/back_swipe.h; kGestureBack, plus Android's back key).
    // Returns false with the reason, naming the action and the valid alternatives, in *error.
    bool load_json(const nlohmann::json& doc, std::string* error);

    // Reads and loads an input.json file.
    bool load_file(const std::string& path, std::string* error);

    // The number of actions.
    int count() const { return static_cast<int>(names_.size()); }

    // An action's index from its id (the hash of its name); -1 if there's no such action.
    int index_of(GamicActionId id) const;
    int index_of_name(const std::string& name) const;
    const std::string& name(int index) const { return names_[index]; }

    // The codes bound to an action: SDL scancodes, pad codes, mouse codes and gesture codes.
    const std::vector<int>& scancodes(int index) const { return scancodes_[index]; }

    // Whether some action binds "Gesture:Back".
    bool uses_back_gesture() const { return uses_back_; }

    // Whether some action binds this code (an SDL scancode, pad code, mouse code or gesture code).
    bool binds_code(int code) const;

private:
    bool parse_binding(const std::string& action, const std::string& key, std::vector<int>& codes,
                       std::string* error);

    std::vector<std::string> names_;
    std::vector<GamicActionId> ids_;
    std::vector<std::vector<int>> scancodes_;
    bool uses_back_ = false;
};

// Per-tick action state with edge detection. Feed it the raw "is down" value of each action
// once per simulation tick.
class ActionState
{
public:
    // Sets the number of actions and releases them all.
    void resize(int count);

    // Advances one tick: raw_down[i] is whether action i's input is held now.
    void step(const std::vector<uint8_t>& raw_down);

    // Held this tick.
    bool down(int index) const { return valid(index) && current_[index]; }

    // Held this tick but not the last one.
    bool pressed(int index) const { return valid(index) && current_[index] && !previous_[index]; }

    // Held last tick but not this one.
    bool released(int index) const { return valid(index) && !current_[index] && previous_[index]; }

private:
    bool valid(int index) const { return index >= 0 && index < static_cast<int>(current_.size()); }
    std::vector<uint8_t> current_;
    std::vector<uint8_t> previous_;
};

} // namespace gamic
