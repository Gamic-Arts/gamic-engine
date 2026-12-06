// Action bindings from input.json and per-tick action state (see input.h).
#include "input/input.h"
#include "input/back_swipe.h"
#include "input/gamepad.h"

#include <gamic/game.h>

#include <SDL3/SDL_keyboard.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace gamic {

namespace {
bool fail(std::string* error, const std::string& message)
{
    if (error)
    {
        *error = message;
    }
    return false;
}
} // namespace

bool ActionMap::parse_binding(const std::string& action, const std::string& key, std::vector<int>& codes,
                              std::string* error)
{
    if (key == "Gesture:Back")
    {
        // the back swipe (input/back_swipe.h), and Android's back button / gesture
        codes.push_back(kGestureBack);
        codes.push_back(static_cast<int>(SDL_SCANCODE_AC_BACK));
        uses_back_ = true;
        return true;
    }
    if (key.rfind("Gesture:", 0) == 0)
    {
        return fail(error,
                    "action \"" + action + "\": unknown gesture \"" + key + "\" (valid: Gesture:Back)");
    }
    if (key.rfind("Mouse:", 0) == 0)
    {
        constexpr const char* kButtons[kMouseButtonCount] = {"Mouse:Left", "Mouse:Right", "Mouse:Middle"};
        for (int button = 0; button < kMouseButtonCount; ++button)
        {
            if (key == kButtons[button])
            {
                codes.push_back(kMouseCodeBase + button);
                return true;
            }
        }
        return fail(error, "action \"" + action + "\": unknown mouse button \"" + key +
                               "\" (valid: Mouse:Left, Mouse:Right, Mouse:Middle)");
    }
    if (key.rfind("Pad:", 0) == 0)
    {
        const int code = pad_code(key);
        if (code < 0)
        {
            return fail(error, "action \"" + action + "\": unknown gamepad control \"" + key +
                                   "\" (valid: " + pad_names() + ")");
        }
        codes.push_back(code);
        return true;
    }
    const SDL_Scancode scancode = SDL_GetScancodeFromName(key.c_str());
    if (scancode == SDL_SCANCODE_UNKNOWN)
    {
        return fail(error, "action \"" + action + "\": unknown key name \"" + key +
                               "\" (use SDL scancode names, e.g. \"A\", \"Left\", \"Space\", or Pad:A, "
                               "Pad:LeftStickUp..., Mouse:Left, Mouse:Right, Mouse:Middle, or Gesture:Back)");
    }
    codes.push_back(static_cast<int>(scancode));
    return true;
}

bool ActionMap::load_json(const nlohmann::json& doc, std::string* error)
{
    names_.clear();
    ids_.clear();
    scancodes_.clear();
    if (!doc.is_object() || !doc.contains("actions") || !doc["actions"].is_object())
    {
        if (error)
        {
            *error = "input config must be an object with an \"actions\" object";
        }
        return false;
    }
    for (const auto& [name, keys] : doc["actions"].items())
    {
        if (!keys.is_array())
        {
            if (error)
            {
                *error = "action \"" + name + "\" must map to an array of key names";
            }
            return false;
        }
        std::vector<int> codes;
        for (const auto& key : keys)
        {
            if (!key.is_string())
            {
                return fail(error, "action \"" + name + "\" has a non-string key");
            }
            if (!parse_binding(name, key.get<std::string>(), codes, error))
            {
                return false;
            }
        }
        GamicActionId id = action_id(name.c_str());
        if (index_of(id) >= 0)
        {
            if (error)
            {
                *error = "action \"" + name + "\" hash collides with another action";
            }
            return false;
        }
        names_.push_back(name);
        ids_.push_back(id);
        scancodes_.push_back(std::move(codes));
    }
    return true;
}

bool ActionMap::load_file(const std::string& path, std::string* error)
{
    std::ifstream file(path);
    if (!file)
    {
        return fail(error, "cannot open input config: " + path);
    }
    nlohmann::json doc = nlohmann::json::parse(file, nullptr, false);
    if (doc.is_discarded())
    {
        if (error)
        {
            *error = "invalid JSON in input config: " + path;
        }
        return false;
    }
    return load_json(doc, error);
}

bool ActionMap::binds_code(int code) const
{
    for (const std::vector<int>& codes : scancodes_)
    {
        if (std::find(codes.begin(), codes.end(), code) != codes.end())
        {
            return true;
        }
    }
    return false;
}

int ActionMap::index_of(GamicActionId id) const
{
    for (size_t i = 0; i < ids_.size(); ++i)
    {
        if (ids_[i] == id)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int ActionMap::index_of_name(const std::string& name) const
{
    return index_of(action_id(name.c_str()));
}

void ActionState::resize(int count)
{
    current_.assign(count, 0);
    previous_.assign(count, 0);
}

void ActionState::step(const std::vector<uint8_t>& raw_down)
{
    previous_ = current_;
    for (size_t i = 0; i < current_.size(); ++i)
    {
        current_[i] = i < raw_down.size() && raw_down[i] ? 1 : 0;
    }
}

} // namespace gamic
