// Input is action-based: the game never sees keys, only named actions from
// assets/config/input.json. Headless scenarios drive the same actions directly.
#pragma once

#include <gamic/game_api.h>

#include <nlohmann/json_fwd.hpp>

#include <string>
#include <vector>

namespace gamic {

class ActionMap
{
  public:
    // Format: { "actions": { "move_left": ["A", "Left", "Pad:LeftStickLeft"], ... } } — key names as
    // SDL_GetScancodeFromName, gamepad controls as "Pad:<control>" (input/gamepad.h; codes >= kPadCodeBase),
    // "Gesture:Back" for the back swipe (input/back_swipe.h; kGestureBack, plus Android's AC Back key).
    bool load_json(const nlohmann::json& doc, std::string* error);
    bool load_file(const std::string& path, std::string* error);

    int count() const { return static_cast<int>(names_.size()); }
    int index_of(GamicActionId id) const;
    int index_of_name(const std::string& name) const;
    const std::string& name(int index) const { return names_[index]; }
    const std::vector<int>& scancodes(int index) const { return scancodes_[index]; }
    bool uses_back_gesture() const { return uses_back_; } // some action binds "Gesture:Back"

  private:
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
    void resize(int count);
    void step(const std::vector<uint8_t>& raw_down);
    bool down(int i) const { return valid(i) && cur_[i]; }
    bool pressed(int i) const { return valid(i) && cur_[i] && !prev_[i]; }
    bool released(int i) const { return valid(i) && !cur_[i] && prev_[i]; }

  private:
    bool valid(int i) const { return i >= 0 && i < static_cast<int>(cur_.size()); }
    std::vector<uint8_t> cur_, prev_;
};

} // namespace gamic
