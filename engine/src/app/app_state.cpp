// Save states: the whole running game (entities, game state, blobs, tick) as one JSON file, and back.
// For agents and tests: start a scenario mid-game ("from_state"), or jump the debug server to a saved
// moment ({"cmd":"load_state"}). Loading runs the game's init (documents, assets), then replaces the
// world, state and blobs (those in the file) and calls on_reload, as after a hot reload, so the game rebuilds
// its caches.
#include "app/app.h"
#include "core/log.h"
#include "world/serialize.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace gamic {
namespace fs = std::filesystem;
using nlohmann::json;

namespace {
std::string to_hex(const std::vector<uint8_t>& b)
{
    static const char* digits = "0123456789abcdef";
    std::string text;
    text.reserve(b.size() * 2);
    for (uint8_t byte : b)
    {
        text += digits[byte >> 4], text += digits[byte & 15];
    }
    return text;
}
bool from_hex(const std::string& text, std::vector<uint8_t>& out)
{
    auto digit = [](char letter)
    {
        if (letter >= '0' && letter <= '9')
        {
            return letter - '0';
        }
        if (letter >= 'a' && letter <= 'f')
        {
            return letter - 'a' + 10;
        }
        return -1;
    };
    if (text.size() % 2)
    {
        return false;
    }
    out.resize(text.size() / 2);
    for (size_t i = 0; i < out.size(); ++i)
    {
        int high = digit(text[i * 2]);
        int low = digit(text[i * 2 + 1]);
        if (high < 0 || low < 0)
        {
            return false;
        }
        out[i] = static_cast<uint8_t>(high * 16 + low);
    }
    return true;
}
} // namespace

bool App::save_state(const std::string& path, std::string* error, const std::vector<std::string>* only_blobs)
{
    json j;
    j["gamic_state"] = 1;
    j["game"] = game_.exports() ? game_.exports()->name : "";
    j["tick"] = tick_;
    j["seed"] = seed_;
    j["state"] = serializer_->instance_to_json(state_type_, state_.data());
    json ents = json::array();
    for (GamicEntity entity : world_.entities())
    {
        // unnamed entities keep their dump key as a name, so references resolve
        json entity_json = serializer_->entity_to_json(entity);
        entity_json.erase("id");
        entity_json.erase("name");
        ents.push_back({{"name", serializer_->entity_key(entity)}, {"components", entity_json}});
    }
    j["entities"] = std::move(ents);
    json b = json::object();
    for (const auto& [name, bytes] :
         blobs_) // all, or only the listed ones (decoded audio is big and init remakes it)
    {
        if (!only_blobs || std::find(only_blobs->begin(), only_blobs->end(), name) != only_blobs->end())
        {
            b[name] = to_hex(bytes);
        }
    }
    j["blobs"] = std::move(b);
    std::error_code fs_error;
    if (fs::path(path).has_parent_path())
    {
        fs::create_directories(fs::path(path).parent_path(), fs_error);
    }
    std::ofstream out(path);
    if (!out)
    {
        if (error)
        {
            *error = "cannot write save state " + path;
        }
        return false;
    }
    out << j.dump();
    GAMIC_INFO("state", "saved tick %llu to %s", static_cast<unsigned long long>(tick_), path.c_str());
    return true;
}

bool App::load_state(const std::string& path, std::string* error)
{
    std::ifstream file(path);
    if (!file)
    {
        if (error)
        {
            *error = "cannot read save state " + path;
        }
        return false;
    }
    json j;
    try
    {
        j = json::parse(file);
    }
    catch (const std::exception& failure)
    {
        if (error)
        {
            *error = path + ": " + failure.what();
        }
        return false;
    }
    const std::string game = game_.exports() ? game_.exports()->name : "";
    if (j.value("gamic_state", 0) != 1 || j.value("game", "") != game)
    {
        if (error)
        {
            *error =
                path + ": not a save state of game \"" + game + "\" (it is \"" + j.value("game", "?") + "\")";
        }
        return false;
    }
    init_game(j.value("seed", seed_));
    world_.clear();
    physics_->reset();
    effects_.reset();
    if (!serializer_->load_scene({{"entities", j["entities"]}}, error))
    {
        return false;
    }
    // field by field, like a hot reload's layout migration: a field the game renamed, dropped or resized
    // since the save keeps its default (logged) instead of rejecting the whole state
    for (const auto& [key, value] : j["state"].items())
    {
        std::string load_error;
        if (!serializer_->instance_from_json(state_type_, json{{key, value}}, state_.data(), &load_error))
        {
            GAMIC_WARN("state", "%s: state field %s not restored (%s); it keeps its default", path.c_str(),
                       key.c_str(), load_error.c_str());
        }
    }
    // blobs in the file replace init's; a blob the file lacks (saved without blobs, or one init makes
    // anyway such as decoded audio) keeps init's version
    for (const auto& [name, hex] : j["blobs"].items())
    {
        std::vector<uint8_t> bytes;
        if (!from_hex(hex.get<std::string>(), bytes))
        {
            if (error)
            {
                *error = path + ": blob " + name + " is not hex";
            }
            return false;
        }
        blobs_[name] = std::move(bytes);
    }
    tick_ = j.value("tick", uint64_t{0});
    log_set_tick(tick_);
    const GamicGameExports* exports = game_.exports();
    game_.guarded("on_reload", [&] { exports->on_reload(state_.data(), &api_); });
    GAMIC_INFO("state", "loaded %s (tick %llu)", path.c_str(), static_cast<unsigned long long>(tick_));
    return true;
}

} // namespace gamic
