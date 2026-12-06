// Debug-server commands (docs/DEBUG_SERVER.md): one JSON object per request, {"cmd": name, ...}, answered
// with {"ok": true, ...} or {"ok": false, "error": ...}. Each command is a function in DebugCommands;
// kCommands maps names to them. The server loop and validation: app_debug.cpp.
#include "app/app.h"

#include <gamic/game.h>

#include <algorithm>

namespace gamic {
using nlohmann::json;

namespace {

const char* const kHelp = R"(commands (send one JSON object per line):
  {"cmd":"help"} | {"cmd":"status"} | {"cmd":"pause"} | {"cmd":"resume"} | {"cmd":"step","n":10}
  {"cmd":"dump"}                                   full state (same shape as scenario dumps)
  {"cmd":"entities","component":"RigidBody"}       list entities (optional component filter)
  {"cmd":"get","entity":"player"}                  one entity's components
  {"cmd":"set","entity":"player","component":"Transform","values":{"position":[0,2,0]}}
  {"cmd":"state"} | {"cmd":"set_state","values":{"score":3}}
  {"cmd":"spawn","prefab":"prefabs/crate.json","name":"c1","components":{"Transform":{"position":[0,5,0]}}}
  {"cmd":"destroy","entity":"c1"}
  {"cmd":"input","action":"jump","down":true}       hold/release an action (injected)
  {"cmd":"pointer","x":640,"y":360,"down":true}      move/press the pointer (virtual pixels)
  {"cmd":"save_state","path":"out/states/s.json","blobs":["name"]} | {"cmd":"load_state","path":"..."}   the whole game to a file and back
  {"cmd":"observe","max":60}                       entities in view (screen px, distance) and visible UI elements (id, text, rect)
  {"cmd":"game","text":"help"}                     a game command (the game reads g.commands() next tick)
  {"cmd":"speech","alternatives":["moe moe kyun"]} as if the microphone heard it ("final":false = interim)
  {"cmd":"mic","level":0.8}                        the simulated microphone's loudness (mic_level)
  {"cmd":"step_until","path":"/state/phase","op":"==","value":"shop","max":36000}   run until a dump condition holds
  {"cmd":"screenshot","path":"out/shot.png"}       game image; add "window":true for what the window shows (incl. inspector)
  {"cmd":"raycast","origin":[0,5,0],"direction":[0,-1,0],"max_distance":100}
  {"cmd":"physics_debug","enabled":true}           collider wireframes (also in screenshots)
  {"cmd":"inspector","visible":true,"select":"player"}  windowed only
  {"cmd":"load_scene","path":"scenes/testbed.json"} | {"cmd":"reset","seed":1} | {"cmd":"reload"} | {"cmd":"quit"})";

json err(const std::string& message)
{
    return {{"ok", false}, {"error", message}};
}

Vec3 vec3_of(const json& value, Vec3 fallback)
{
    if (!value.is_array() || value.size() != 3)
    {
        return fallback;
    }
    return {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
}

} // namespace

// One request: its JSON, the client that sent it, and whether the reply is sent later (screenshots).
struct CommandRequest
{
    const json& body;
    int client;
    bool* deferred;
};

struct DebugCommands
{
    using Handler = json (*)(App& app, const CommandRequest& request);

    // The entity a request names in "entity" (name, key like "crate#7", or id). Returns an error message,
    // empty when found.
    static std::string entity_arg(App& app, const json& body, GamicEntity* out)
    {
        if (!body.contains("entity"))
        {
            return "missing \"entity\" (name, key like \"crate#7\", or id)";
        }
        *out = app.serializer_->resolve_entity_ref(body["entity"]);
        return *out ? "" : "no entity matches " + body["entity"].dump();
    }

    // Runs one tick with the debug server's injected actions (--serve) or the keyboard (windowed).
    static void step_once(App& app, bool sample_keyboard)
    {
        if (app.args_.serve)
        {
            std::copy(app.injected_.begin(), app.injected_.end(), app.raw_actions_.begin());
        }
        else if (sample_keyboard)
        {
            app.sample_keyboard();
        }
        app.tick();
    }

    static json help(App&, const CommandRequest&) { return {{"ok", true}, {"help", kHelp}}; }

    static json status(App& app, const CommandRequest&)
    {
        return {{"ok", true},
                {"game", app.game_.exports()->name},
                {"tick", app.tick_},
                {"paused", app.paused_},
                {"entities", app.world_.entity_count()},
                {"bodies", app.physics_->body_count()},
                {"faulted", app.game_.faulted()},
                {"fault", app.game_.fault_message()},
                {"renderer", app.renderer_.has_gpu() ? "gpu" : "null"},
                {"audio",
                 {{"device", app.audio_.device_name()},
                  {"plays", app.audio_.plays()},
                  {"voices", app.audio_.active_voices()}}},
                {"mode", app.args_.serve ? "serve" : "windowed"}};
    }

    static json pause(App& app, const CommandRequest&)
    {
        app.paused_ = true;
        return {{"ok", true}, {"tick", app.tick_}};
    }

    static json resume(App& app, const CommandRequest&)
    {
        app.paused_ = false;
        return {{"ok", true}, {"tick", app.tick_}};
    }

    static json step(App& app, const CommandRequest& request)
    {
        const int count = std::clamp(request.body.value("n", 1), 1, 100000);
        for (int i = 0; i < count && !app.game_.faulted(); ++i)
        {
            step_once(app, true);
        }
        json reply = {{"ok", !app.game_.faulted()}, {"tick", app.tick_}};
        if (app.game_.faulted())
        {
            reply["error"] = app.game_.fault_message();
        }
        return reply;
    }

    // Runs until a dump condition holds (the same ops as a scenario's expect), or "max" ticks.
    static json step_until(App& app, const CommandRequest& request)
    {
        const json& body = request.body;
        ScenarioExpect condition;
        condition.path = body.value("path", "");
        condition.op = body.value("op", "==");
        condition.value = body.contains("value") ? body["value"] : json();
        if (condition.path.empty())
        {
            return err("step_until: give \"path\" (a JSON pointer into the dump), \"op\" and \"value\"");
        }
        const int max_ticks = std::clamp(body.value("max", 36000), 1, 1000000);
        const int check_every = std::clamp(body.value("every", 10), 1, 600);
        int ticks = 0;
        bool met = false;
        while (ticks < max_ticks && !app.game_.faulted())
        {
            for (int i = 0; i < check_every && ticks < max_ticks; ++i, ++ticks)
            {
                step_once(app, false);
            }
            if (evaluate_expectations({condition}, app.dump()).empty())
            {
                met = true;
                break;
            }
        }
        json reply = {
            {"ok", met && !app.game_.faulted()}, {"met", met}, {"ticks", ticks}, {"tick", app.tick_}};
        if (!met)
        {
            reply["error"] = "condition not met after " + std::to_string(ticks) + " ticks";
        }
        if (app.game_.faulted())
        {
            reply["error"] = app.game_.fault_message();
        }
        return reply;
    }

    static json observe(App& app, const CommandRequest& request)
    {
        return {{"ok", true}, {"observe", app.observe(request.body.value("max", 60))}};
    }

    // "blobs": false saves none, ["name", ...] just those; without it, all of them.
    static json save_state(App& app, const CommandRequest& request)
    {
        const json& body = request.body;
        const std::string path = body.value("path", "out/states/state.json");
        std::vector<std::string> only;
        if (body.contains("blobs") && body["blobs"].is_array())
        {
            for (const auto& blob : body["blobs"])
            {
                only.push_back(blob.get<std::string>());
            }
        }
        const bool some = body.contains("blobs") && (body["blobs"].is_array() || body["blobs"] == false);
        std::string error;
        if (!app.save_state(path, &error, some ? &only : nullptr))
        {
            return err(error);
        }
        return {{"ok", true}, {"path", path}, {"tick", app.tick_}};
    }

    static json load_state(App& app, const CommandRequest& request)
    {
        const std::string path = request.body.value("path", "out/states/state.json");
        std::string error;
        if (!app.load_state(path, &error))
        {
            return err(error);
        }
        return {{"ok", true}, {"path", path}, {"tick", app.tick_}};
    }

    static json dump(App& app, const CommandRequest&) { return {{"ok", true}, {"dump", app.dump()}}; }

    static json state(App& app, const CommandRequest&)
    {
        return {{"ok", true},
                {"state", app.serializer_->instance_to_json(app.state_type_, app.state_.data())}};
    }

    static json set_state(App& app, const CommandRequest& request)
    {
        std::string error;
        std::vector<uint8_t> scratch = app.state_;
        if (!app.serializer_->instance_from_json(
                app.state_type_, request.body.value("values", json::object()), scratch.data(), &error))
        {
            return err(error);
        }
        app.state_ = scratch;
        return state(app, request);
    }

    static json entities(App& app, const CommandRequest& request)
    {
        const TypeInfo* filter = nullptr;
        if (request.body.contains("component"))
        {
            filter = app.world_.type_by_name(request.body["component"].get<std::string>());
            if (!filter)
            {
                return err("unknown component (known: " + app.world_.type_names() + ")");
            }
        }
        json list = json::array();
        for (GamicEntity entity : app.world_.entities())
        {
            if (filter && !app.world_.get(entity, filter->id))
            {
                continue;
            }
            json components = json::array();
            for (GamicComponentId id : app.world_.components_of(entity))
            {
                components.push_back(app.world_.type(id)->name);
            }
            list.push_back(
                {{"key", app.serializer_->entity_key(entity)}, {"id", entity}, {"components", components}});
        }
        return {{"ok", true}, {"entities", list}};
    }

    static json get(App& app, const CommandRequest& request)
    {
        GamicEntity entity = 0;
        if (std::string error = entity_arg(app, request.body, &entity); !error.empty())
        {
            return err(error);
        }
        return {{"ok", true},
                {"key", app.serializer_->entity_key(entity)},
                {"entity", app.serializer_->entity_to_json(entity)}};
    }

    static json set(App& app, const CommandRequest& request)
    {
        GamicEntity entity = 0;
        if (std::string error = entity_arg(app, request.body, &entity); !error.empty())
        {
            return err(error);
        }
        json components = request.body.value("components", json::object());
        if (request.body.contains("component"))
        {
            components[request.body["component"].get<std::string>()] =
                request.body.value("values", json::object());
        }
        std::string error;
        if (!app.serializer_->apply_components(entity, components, &error))
        {
            return err(error);
        }
        return {{"ok", true}, {"entity", app.serializer_->entity_to_json(entity)}};
    }

    static json spawn(App& app, const CommandRequest& request)
    {
        const json& body = request.body;
        std::string error;
        const std::string name = body.value("name", "");
        GamicEntity entity =
            body.contains("prefab")
                ? app.serializer_->spawn_prefab(body["prefab"].get<std::string>(), name, &error)
                : app.world_.create(name);
        if (!entity)
        {
            return err(error);
        }
        if (body.contains("components") &&
            !app.serializer_->apply_components(entity, body["components"], &error))
        {
            app.world_.destroy(entity);
            return err(error);
        }
        return {{"ok", true},
                {"key", app.serializer_->entity_key(entity)},
                {"entity", app.serializer_->entity_to_json(entity)}};
    }

    static json destroy(App& app, const CommandRequest& request)
    {
        GamicEntity entity = 0;
        if (std::string error = entity_arg(app, request.body, &entity); !error.empty())
        {
            return err(error);
        }
        app.world_.destroy(entity);
        return {{"ok", true}};
    }

    static json input(App& app, const CommandRequest& request)
    {
        const std::string action = request.body.value("action", "");
        const int index = app.action_map_.index_of_name(action);
        if (index < 0)
        {
            std::string known;
            for (int other = 0; other < app.action_map_.count(); ++other)
            {
                known += (other ? ", " : "") + app.action_map_.name(other);
            }
            return err("unknown action \"" + action + "\" (known: " + known + ")");
        }
        app.injected_[index] = request.body.value("down", true) ? 1 : 0;
        app.push_action_event(index, app.injected_[index] != 0,
                              static_cast<double>(app.tick_) * app.timestep_.step);
        return {{"ok", true}, {"action", action}, {"down", app.injected_[index] != 0}};
    }

    // A game command (game_api.h game_command), delivered on the next tick.
    static json game(App& app, const CommandRequest& request)
    {
        const std::string text = request.body.value("text", "");
        if (text.empty())
        {
            return err("game: give \"text\", e.g. {\"cmd\":\"game\",\"text\":\"help\"}");
        }
        app.queue_game_command(text);
        return {{"ok", true}, {"queued", text}};
    }

    // As if the microphone heard this (a voice-input game under test).
    static json speech(App& app, const CommandRequest& request)
    {
        const json& body = request.body;
        SpeechResult result;
        result.final = body.value("final", true);
        if (body.contains("alternatives") && body["alternatives"].is_array())
        {
            for (const auto& alternative : body["alternatives"])
            {
                result.alternatives.push_back(alternative.get<std::string>());
            }
        }
        else if (body.contains("text"))
        {
            result.alternatives.push_back(body["text"].get<std::string>());
        }
        if (result.alternatives.empty())
        {
            return err("speech: give \"text\" or \"alternatives\": [best, ...] (and \"final\": false for an "
                       "interim result)");
        }
        app.speech_.inject(std::move(result));
        return {{"ok", true}};
    }

    // The simulated microphone's loudness (headless / --serve).
    static json mic(App& app, const CommandRequest& request)
    {
        if (!request.body.contains("level"))
        {
            return err("mic: give \"level\": 0..1");
        }
        app.mic_.set_level(request.body["level"].get<float>());
        return {{"ok", true}, {"open", app.mic_.is_open()}};
    }

    static json pointer(App& app, const CommandRequest& request)
    {
        const json& body = request.body;
        app.pointer_pos_ = {body.value("x", app.pointer_pos_.x), body.value("y", app.pointer_pos_.y)};
        const double now = static_cast<double>(app.tick_) * app.timestep_.step;
        if (body.contains("down"))
        {
            const bool was_down = app.pointer_raw_;
            app.pointer_raw_ = body["down"].get<bool>();
            if (app.pointer_raw_)
            {
                app.pointer_latched_ = true;
            }
            if (app.pointer_raw_ != was_down)
            {
                app.push_pointer_event(app.pointer_raw_ ? GAMIC_POINTER_DOWN : GAMIC_POINTER_UP, 0,
                                       app.pointer_pos_, now);
                app.mouse_button(0, app.pointer_raw_, now); // the pointer's button is the left one
            }
        }
        else if (app.pointer_raw_)
        {
            app.push_pointer_event(GAMIC_POINTER_MOVE, 0, app.pointer_pos_, now);
        }
        return {
            {"ok", true}, {"x", app.pointer_pos_.x}, {"y", app.pointer_pos_.y}, {"down", app.pointer_raw_}};
    }

    // Replied to after the next frame is drawn (render_and_reply).
    static json screenshot(App& app, const CommandRequest& request)
    {
        const std::string path =
            request.body.value("path", "out/screenshots/debug_" + std::to_string(app.tick_) + ".png");
        if (!app.renderer_.has_gpu())
        {
            return err("no GPU (null renderer): screenshots unavailable");
        }
        if (request.body.value("window", false))
        {
            if (!app.window_)
            {
                return err("\"window\": true needs windowed mode");
            }
            app.renderer_.capture_window_next(path);
            app.pending_window_captures_.push_back({request.client, path});
        }
        else
        {
            app.pending_screenshots_.push_back({request.client, path});
        }
        *request.deferred = true;
        return {};
    }

    static json raycast(App& app, const CommandRequest& request)
    {
        const json& body = request.body;
        GamicRayHit hit{};
        const bool found = app.physics_->raycast(vec3_of(body.value("origin", json()), {0, 10, 0}),
                                                 vec3_of(body.value("direction", json()), {0, -1, 0}),
                                                 body.value("max_distance", 1000.0f), &hit);
        json reply = {{"ok", true}, {"hit", found}};
        if (found)
        {
            reply["result"] = {{"entity", app.world_.alive(hit.entity)
                                              ? json(app.serializer_->entity_key(hit.entity))
                                              : json(hit.entity)},
                               {"point", {hit.point.x, hit.point.y, hit.point.z}},
                               {"normal", {hit.normal.x, hit.normal.y, hit.normal.z}},
                               {"distance", hit.distance}};
        }
        return reply;
    }

    static json load_scene(App& app, const CommandRequest& request)
    {
        app.world_.clear();
        app.physics_->reset();
        std::string error;
        if (!app.serializer_->load_scene_file(request.body.value("path", ""), &error))
        {
            return err(error);
        }
        return {{"ok", true}, {"entities", app.world_.entity_count()}};
    }

    static json reset(App& app, const CommandRequest& request)
    {
        app.init_game(request.body.value("seed", app.seed_));
        return {{"ok", true}, {"tick", app.tick_}};
    }

    static json reload(App& app, const CommandRequest&)
    {
        std::string error;
        if (!app.reload_game(&error))
        {
            return err(error);
        }
        return {{"ok", true}, {"generation", app.game_.generation()}};
    }

    static json inspector(App& app, const CommandRequest& request)
    {
        if (!app.window_)
        {
            return err("inspector is only available in windowed mode");
        }
        app.inspector_.set_visible(request.body.value("visible", !app.inspector_.visible()));
        if (request.body.contains("select"))
        {
            app.inspector_.select(app.serializer_->resolve_entity_ref(request.body["select"]));
        }
        return {{"ok", true}, {"visible", app.inspector_.visible()}};
    }

    static json physics_debug(App& app, const CommandRequest& request)
    {
        app.physics_debug_ = request.body.value("enabled", !app.physics_debug_);
        return {{"ok", true}, {"enabled", app.physics_debug_}};
    }

    static json quit(App& app, const CommandRequest&)
    {
        app.quit_ = true;
        return {{"ok", true}};
    }
};

namespace {

struct NamedCommand
{
    const char* name;
    DebugCommands::Handler handler;
};

const NamedCommand kCommands[] = {
    {"help", DebugCommands::help},
    {"status", DebugCommands::status},
    {"pause", DebugCommands::pause},
    {"resume", DebugCommands::resume},
    {"step", DebugCommands::step},
    {"step_until", DebugCommands::step_until},
    {"observe", DebugCommands::observe},
    {"save_state", DebugCommands::save_state},
    {"load_state", DebugCommands::load_state},
    {"dump", DebugCommands::dump},
    {"state", DebugCommands::state},
    {"set_state", DebugCommands::set_state},
    {"entities", DebugCommands::entities},
    {"get", DebugCommands::get},
    {"set", DebugCommands::set},
    {"spawn", DebugCommands::spawn},
    {"destroy", DebugCommands::destroy},
    {"input", DebugCommands::input},
    {"game", DebugCommands::game},
    {"speech", DebugCommands::speech},
    {"mic", DebugCommands::mic},
    {"pointer", DebugCommands::pointer},
    {"screenshot", DebugCommands::screenshot},
    {"raycast", DebugCommands::raycast},
    {"load_scene", DebugCommands::load_scene},
    {"reset", DebugCommands::reset},
    {"reload", DebugCommands::reload},
    {"inspector", DebugCommands::inspector},
    {"physics_debug", DebugCommands::physics_debug},
    {"quit", DebugCommands::quit},
};

} // namespace

json App::handle_command(const json& request, int client, bool* deferred)
{
    const std::string name = request.value("cmd", "");
    for (const NamedCommand& command : kCommands)
    {
        if (name == command.name)
        {
            return command.handler(*this, CommandRequest{request, client, deferred});
        }
    }
    return err("unknown cmd \"" + name + "\" (try {\"cmd\":\"help\"})");
}

} // namespace gamic
