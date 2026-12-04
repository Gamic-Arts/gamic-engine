#include "input/input.h"
#include "input/back_swipe.h"
#include "input/gamepad.h"

#include <gamic/game.h>

#include <SDL3/SDL_keyboard.h>
#include <nlohmann/json.hpp>

#include <fstream>

namespace gamic {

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
                if (error)
                {
                    *error = "action \"" + name + "\" has a non-string key";
                }
                return false;
            }
            const std::string k = key.get<std::string>();
            if (k == "Gesture:Back")
            { // the back swipe (input/back_swipe.h), and Android's back button / gesture
                codes.push_back(kGestureBack);
                codes.push_back(static_cast<int>(SDL_SCANCODE_AC_BACK));
                uses_back_ = true;
                continue;
            }
            if (k.rfind("Gesture:", 0) == 0)
            {
                if (error)
                {
                    *error = "action \"" + name + "\": unknown gesture \"" + k + "\" (valid: Gesture:Back)";
                }
                return false;
            }
            if (k.rfind("Pad:", 0) == 0)
            { // a gamepad control (input/gamepad.h)
                const int code = pad_code(k);
                if (code < 0)
                {
                    if (error)
                    {
                        *error = "action \"" + name + "\": unknown gamepad control \"" + k +
                                 "\" (valid: " + pad_names() + ")";
                    }
                    return false;
                }
                codes.push_back(code);
                continue;
            }
            SDL_Scancode sc = SDL_GetScancodeFromName(k.c_str());
            if (sc == SDL_SCANCODE_UNKNOWN)
            {
                if (error)
                {
                    *error = "action \"" + name + "\": unknown key name \"" + k +
                             "\" (use SDL scancode names, e.g. \"A\", \"Left\", \"Space\", or Pad:A, "
                             "Pad:LeftStickUp..., or Gesture:Back)";
                }
                return false;
            }
            codes.push_back(static_cast<int>(sc));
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
    std::ifstream in(path);
    if (!in)
    {
        if (error)
        {
            *error = "cannot open input config: " + path;
        }
        return false;
    }
    nlohmann::json doc = nlohmann::json::parse(in, nullptr, false);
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
    cur_.assign(count, 0);
    prev_.assign(count, 0);
}

void ActionState::step(const std::vector<uint8_t>& raw_down)
{
    prev_ = cur_;
    for (size_t i = 0; i < cur_.size(); ++i)
    {
        cur_[i] = i < raw_down.size() && raw_down[i] ? 1 : 0;
    }
}

} // namespace gamic
