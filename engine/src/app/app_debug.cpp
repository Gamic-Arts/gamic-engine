// Debug-server commands, asset validation, and input recording.
#include "app/app.h"

#include "core/log.h"

#include <gamic/game.h>

#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace gamic {
namespace fs = std::filesystem;
using nlohmann::json;

namespace {
const char* kHelp = R"(commands (send one JSON object per line):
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

json err(const std::string& msg)
{
    return {{"ok", false}, {"error", msg}};
}

Vec3 vec3_of(const json& j, Vec3 fallback)
{
    if (!j.is_array() || j.size() != 3)
    {
        return fallback;
    }
    return {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
}
} // namespace

void App::poll_debug_server()
{
    for (auto& req : server_.poll())
    {
        bool deferred = false;
        json resp;
        try
        {
            resp = handle_command(req.body, req.client, &deferred);
        }
        catch (const std::exception& ex)
        {
            resp = err(std::string("bad request: ") + ex.what());
        }
        if (!deferred)
        {
            server_.reply(req.client, resp);
        }
    }
}

json App::handle_command(const json& req, int client, bool* deferred)
{
    const std::string cmd = req.value("cmd", "");
    auto entity_arg = [&](GamicEntity* out) -> std::string
    {
        if (!req.contains("entity"))
        {
            return "missing \"entity\" (name, key like \"crate#7\", or id)";
        }
        *out = serializer_->resolve_entity_ref(req["entity"]);
        return *out ? "" : "no entity matches " + req["entity"].dump();
    };

    if (cmd == "help")
    {
        return {{"ok", true}, {"help", kHelp}};
    }
    if (cmd == "status")
    {
        return {{"ok", true},
                {"game", game_.exports()->name},
                {"tick", tick_},
                {"paused", paused_},
                {"entities", world_.entity_count()},
                {"bodies", physics_->body_count()},
                {"faulted", game_.faulted()},
                {"fault", game_.fault_message()},
                {"renderer", renderer_.has_gpu() ? "gpu" : "null"},
                {"audio",
                 {{"device", audio_.device_name()},
                  {"plays", audio_.plays()},
                  {"voices", audio_.active_voices()}}},
                {"mode", args_.serve ? "serve" : "windowed"}};
    }
    if (cmd == "pause")
    {
        return paused_ = true, json{{"ok", true}, {"tick", tick_}};
    }
    if (cmd == "resume")
    {
        return paused_ = false, json{{"ok", true}, {"tick", tick_}};
    }
    if (cmd == "step")
    {
        int n = std::clamp(req.value("n", 1), 1, 100000);
        for (int i = 0; i < n && !game_.faulted(); ++i)
        {
            if (args_.serve)
            {
                std::copy(injected_.begin(), injected_.end(), raw_actions_.begin());
            }
            else
            {
                sample_keyboard();
            }
            tick();
        }
        json r = {{"ok", !game_.faulted()}, {"tick", tick_}};
        if (game_.faulted())
        {
            r["error"] = game_.fault_message();
        }
        return r;
    }
    if (cmd == "observe")
    {
        return {{"ok", true}, {"observe", observe(req.value("max", 60))}};
    }
    if (cmd == "save_state" || cmd == "load_state")
    {
        const std::string path = req.value("path", "out/states/state.json");
        std::string e;
        std::vector<std::string> only; // "blobs": false (none) or ["name", ...] (just those); default all
        if (req.contains("blobs") && req["blobs"].is_array())
        {
            for (const auto& b : req["blobs"])
            {
                only.push_back(b.get<std::string>());
            }
        }
        const bool some = req.contains("blobs") && (req["blobs"].is_array() || req["blobs"] == false);
        if (!(cmd == "save_state" ? save_state(path, &e, some ? &only : nullptr) : load_state(path, &e)))
        {
            return err(e);
        }
        return {{"ok", true}, {"path", path}, {"tick", tick_}};
    }
    if (cmd == "step_until")
    {
        // run until a dump condition holds (same ops as scenario expect), or "max" ticks
        ScenarioExpect x;
        x.path = req.value("path", "");
        x.op = req.value("op", "==");
        x.value = req.contains("value") ? req["value"] : json();
        if (x.path.empty())
        {
            return err("step_until: give \"path\" (a JSON pointer into the dump), \"op\" and \"value\"");
        }
        const int max = std::clamp(req.value("max", 36000), 1, 1000000),
                  every = std::clamp(req.value("every", 10), 1, 600);
        int n = 0;
        bool met = false;
        while (n < max && !game_.faulted())
        {
            for (int i = 0; i < every && n < max; ++i, ++n)
            {
                if (args_.serve)
                {
                    std::copy(injected_.begin(), injected_.end(), raw_actions_.begin());
                }
                tick();
            }
            if (evaluate_expectations({x}, dump()).empty())
            {
                met = true;
                break;
            }
        }
        json r = {{"ok", met && !game_.faulted()}, {"met", met}, {"ticks", n}, {"tick", tick_}};
        if (!met)
        {
            r["error"] = "condition not met after " + std::to_string(n) + " ticks";
        }
        if (game_.faulted())
        {
            r["error"] = game_.fault_message();
        }
        return r;
    }
    if (cmd == "dump")
    {
        return {{"ok", true}, {"dump", dump()}};
    }
    if (cmd == "state")
    {
        return {{"ok", true}, {"state", serializer_->instance_to_json(state_type_, state_.data())}};
    }
    if (cmd == "set_state")
    {
        std::string e;
        std::vector<uint8_t> scratch = state_;
        if (!serializer_->instance_from_json(state_type_, req.value("values", json::object()), scratch.data(),
                                             &e))
        {
            return err(e);
        }
        state_ = scratch;
        return {{"ok", true}, {"state", serializer_->instance_to_json(state_type_, state_.data())}};
    }
    if (cmd == "entities")
    {
        json list = json::array();
        const TypeInfo* filter = nullptr;
        if (req.contains("component"))
        {
            filter = world_.type_by_name(req["component"].get<std::string>());
            if (!filter)
            {
                return err("unknown component (known: " + world_.type_names() + ")");
            }
        }
        for (GamicEntity e : world_.entities())
        {
            if (filter && !world_.get(e, filter->id))
            {
                continue;
            }
            json comps = json::array();
            for (GamicComponentId id : world_.components_of(e))
            {
                comps.push_back(world_.type(id)->name);
            }
            list.push_back({{"key", serializer_->entity_key(e)}, {"id", e}, {"components", comps}});
        }
        return {{"ok", true}, {"entities", list}};
    }
    if (cmd == "get")
    {
        GamicEntity e = 0;
        if (auto m = entity_arg(&e); !m.empty())
        {
            return err(m);
        }
        return {
            {"ok", true}, {"key", serializer_->entity_key(e)}, {"entity", serializer_->entity_to_json(e)}};
    }
    if (cmd == "set")
    {
        GamicEntity e = 0;
        if (auto m = entity_arg(&e); !m.empty())
        {
            return err(m);
        }
        json comps = req.value("components", json::object());
        if (req.contains("component"))
        {
            comps[req["component"].get<std::string>()] = req.value("values", json::object());
        }
        std::string e2;
        if (!serializer_->apply_components(e, comps, &e2))
        {
            return err(e2);
        }
        return {{"ok", true}, {"entity", serializer_->entity_to_json(e)}};
    }
    if (cmd == "spawn")
    {
        std::string e2;
        std::string name = req.value("name", "");
        GamicEntity e = req.contains("prefab")
                            ? serializer_->spawn_prefab(req["prefab"].get<std::string>(), name, &e2)
                            : world_.create(name);
        if (!e)
        {
            return err(e2);
        }
        if (req.contains("components") && !serializer_->apply_components(e, req["components"], &e2))
        {
            world_.destroy(e);
            return err(e2);
        }
        return {
            {"ok", true}, {"key", serializer_->entity_key(e)}, {"entity", serializer_->entity_to_json(e)}};
    }
    if (cmd == "destroy")
    {
        GamicEntity e = 0;
        if (auto m = entity_arg(&e); !m.empty())
        {
            return err(m);
        }
        world_.destroy(e);
        return {{"ok", true}};
    }
    if (cmd == "input")
    {
        std::string action = req.value("action", "");
        int idx = action_map_.index_of_name(action);
        if (idx < 0)
        {
            std::string known;
            for (int a = 0; a < action_map_.count(); ++a)
            {
                known += (a ? ", " : "") + action_map_.name(a);
            }
            return err("unknown action \"" + action + "\" (known: " + known + ")");
        }
        injected_[idx] = req.value("down", true) ? 1 : 0;
        push_action_event(idx, injected_[idx] != 0, static_cast<double>(tick_) * timestep_.step);
        return {{"ok", true}, {"action", action}, {"down", injected_[idx] != 0}};
    }
    if (cmd == "game")
    {
        // a game command (game_api.h game_command), delivered on the next tick
        const std::string text = req.value("text", "");
        if (text.empty())
        {
            return err("game: give \"text\", e.g. {\"cmd\":\"game\",\"text\":\"help\"}");
        }
        queue_game_command(text);
        return {{"ok", true}, {"queued", text}};
    }
    if (cmd == "speech")
    {
        // as if the microphone heard this (a voice-input game under test)
        SpeechResult r;
        r.final = req.value("final", true);
        if (req.contains("alternatives") && req["alternatives"].is_array())
        {
            for (const auto& a : req["alternatives"])
            {
                r.alternatives.push_back(a.get<std::string>());
            }
        }
        else if (req.contains("text"))
        {
            r.alternatives.push_back(req["text"].get<std::string>());
        }
        if (r.alternatives.empty())
        {
            return err("speech: give \"text\" or \"alternatives\": [best, ...] (and \"final\": false for an "
                       "interim result)");
        }
        speech_.inject(std::move(r));
        return {{"ok", true}};
    }
    if (cmd == "mic")
    {
        // the simulated microphone's loudness (headless / --serve)
        if (!req.contains("level"))
        {
            return err("mic: give \"level\": 0..1");
        }
        mic_.set_level(req["level"].get<float>());
        return {{"ok", true}, {"open", mic_.is_open()}};
    }
    if (cmd == "pointer")
    {
        pointer_pos_ = {req.value("x", pointer_pos_.x), req.value("y", pointer_pos_.y)};
        const double now = static_cast<double>(tick_) * timestep_.step;
        if (req.contains("down"))
        {
            const bool was = pointer_raw_;
            pointer_raw_ = req["down"].get<bool>();
            if (pointer_raw_)
            {
                pointer_latched_ = true;
            }
            if (pointer_raw_ != was)
            {
                push_pointer_event(pointer_raw_ ? GAMIC_POINTER_DOWN : GAMIC_POINTER_UP, 0, pointer_pos_,
                                   now);
            }
        }
        else if (pointer_raw_)
        {
            push_pointer_event(GAMIC_POINTER_MOVE, 0, pointer_pos_, now);
        }
        return {{"ok", true}, {"x", pointer_pos_.x}, {"y", pointer_pos_.y}, {"down", pointer_raw_}};
    }
    if (cmd == "screenshot")
    {
        std::string path = req.value("path", "out/screenshots/debug_" + std::to_string(tick_) + ".png");
        if (!renderer_.has_gpu())
        {
            return err("no GPU (null renderer): screenshots unavailable");
        }
        if (req.value("window", false))
        {
            if (!window_)
            {
                return err("\"window\": true needs windowed mode");
            }
            renderer_.capture_window_next(path);
            pending_window_captures_.push_back({client, path});
            *deferred = true;
            return {};
        }
        pending_screenshots_.push_back({client, path});
        *deferred = true;
        return {};
    }
    if (cmd == "raycast")
    {
        GamicRayHit hit{};
        bool h = physics_->raycast(vec3_of(req.value("origin", json()), {0, 10, 0}),
                                   vec3_of(req.value("direction", json()), {0, -1, 0}),
                                   req.value("max_distance", 1000.0f), &hit);
        json r = {{"ok", true}, {"hit", h}};
        if (h)
        {
            r["result"] = {{"entity", world_.alive(hit.entity) ? json(serializer_->entity_key(hit.entity))
                                                               : json(hit.entity)},
                           {"point", {hit.point.x, hit.point.y, hit.point.z}},
                           {"normal", {hit.normal.x, hit.normal.y, hit.normal.z}},
                           {"distance", hit.distance}};
        }
        return r;
    }
    if (cmd == "load_scene")
    {
        world_.clear();
        physics_->reset();
        std::string e2;
        if (!serializer_->load_scene_file(req.value("path", ""), &e2))
        {
            return err(e2);
        }
        return {{"ok", true}, {"entities", world_.entity_count()}};
    }
    if (cmd == "reset")
    {
        init_game(req.value("seed", seed_));
        return {{"ok", true}, {"tick", tick_}};
    }
    if (cmd == "reload")
    {
        std::string e2;
        if (!reload_game(&e2))
        {
            return err(e2);
        }
        return {{"ok", true}, {"generation", game_.generation()}};
    }
    if (cmd == "inspector")
    {
        if (!window_)
        {
            return err("inspector is only available in windowed mode");
        }
        inspector_.set_visible(req.value("visible", !inspector_.visible()));
        if (req.contains("select"))
        {
            inspector_.select(serializer_->resolve_entity_ref(req["select"]));
        }
        return {{"ok", true}, {"visible", inspector_.visible()}};
    }
    if (cmd == "physics_debug")
    {
        return physics_debug_ = req.value("enabled", !physics_debug_),
               json{{"ok", true}, {"enabled", physics_debug_}};
    }
    if (cmd == "quit")
    {
        return quit_ = true, json{{"ok", true}};
    }
    return err("unknown cmd \"" + cmd + "\" (try {\"cmd\":\"help\"})");
}

// ---- Validation -------------------------------------------------------------------------------
int App::run_validate()
{
    const std::string game_name = game_.exports()->name;
    assets_->set_placeholder_generated_meshes(true);
    std::vector<std::string> problems;
    int checked = 0;
    auto belongs = [&](const json& j)
    {
        return !j.is_object() || !j.contains("game") || j["game"] == game_name;
    };
    auto scan = [&](const std::string& dir, auto&& fn)
    {
        std::error_code ec;
        fs::path root = fs::path(assets_dir_) / dir;
        if (!fs::exists(root, ec))
        {
            return;
        }
        std::vector<fs::path> files;
        for (auto& entry : fs::recursive_directory_iterator(root, ec))
        {
            if (entry.path().extension() == ".json")
            {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());
        for (auto& p : files)
        {
            fn(fs::relative(p, assets_dir_).string());
        }
    };

    scan("scenes", [&](const std::string& rel)
    {
        json doc;
        std::string e;
        if (!serializer_->read_json_file(rel, doc, &e))
        {
            return problems.push_back(e);
        }
        if (!belongs(doc))
        {
            return;
        }
        ++checked;
        world_.clear();
        if (!serializer_->load_scene(doc, &e))
        {
            problems.push_back(rel + ": " + e);
        }
    });
    scan("prefabs", [&](const std::string& rel)
    {
        json doc;
        std::string e;
        if (!serializer_->read_json_file(rel, doc, &e))
        {
            return problems.push_back(e);
        }
        if (!belongs(doc))
        {
            return;
        }
        ++checked;
        world_.clear();
        if (!serializer_->spawn_prefab(rel, "", &e))
        {
            problems.push_back(rel + ": " + e);
        }
    });
    scan("scenarios", [&](const std::string& rel)
    {
        Scenario sc;
        std::string e;
        if (!load_scenario((fs::path(assets_dir_) / rel).string(), sc, &e))
        {
            return problems.push_back(rel + ": " + e);
        }
        if (!sc.game.empty() && sc.game != game_name)
        {
            return;
        }
        ++checked;
        for (const auto& in : sc.input)
        {
            if (!in.has_pointer && action_map_.index_of_name(in.action) < 0)
            {
                problems.push_back(rel + ": unknown action \"" + in.action + "\"");
            }
        }
        if (!sc.scene.empty())
        {
            world_.clear();
            if (!serializer_->load_scene_file(sc.scene, &e))
            {
                problems.push_back(rel + ": " + e);
            }
        }
    });
    world_.clear();

    // UI documents: load each one and report RmlUi errors/warnings (unknown properties, bad bindings). The
    // game's init runs first so bound values (colours, sprite names in data-style-*) are what the documents
    // see at run time, not an all-zero state that would make every bound style empty.
    if (ui_.ready())
    {
        init_game(args_.seed.value_or(1));
        world_.clear();
        std::error_code ec;
        const fs::path ui_dir = fs::path(assets_dir_) / "ui";
        for (auto it = fs::recursive_directory_iterator(ui_dir, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        {
            if (it->path().extension() != ".rml")
            {
                continue;
            }
            const std::string rel = fs::relative(it->path(), assets_dir_).generic_string();
            // ui/<name>/... belongs to game <name> when such a game library exists (engine repo: testbed,
            // orbs).
            const fs::path sub = fs::relative(it->path(), ui_dir);
            const std::string owner = sub.has_parent_path() ? sub.begin()->string() : "";
            const char* base = SDL_GetBasePath();
            if (!owner.empty() && owner != game_name &&
                fs::exists(fs::path(base ? base : "") / ("libgame_" + owner + ".dylib"), ec))
            {
                continue;
            }
            ui_.take_messages();
            std::string err;
            ++checked;
            if (!ui_.load(rel, &err))
            {
                problems.push_back(rel + ": " + err);
            }
            for (const std::string& m : ui_.take_messages())
            {
                problems.push_back(rel + ": " + m);
            }
        }
        ui_.clear();
    }
    json summary = {{"game", game_name},
                    {"checked", checked},
                    {"problems", problems},
                    {"result", problems.empty() ? "pass" : "fail"}};
    for (const auto& p : problems)
    {
        GAMIC_ERROR("validate", "%s", p.c_str());
    }
    std::printf("%s\n", summary.dump().c_str());
    return problems.empty() ? kExitOk : kExitSetup;
}

// ---- Recording --------------------------------------------------------------------------------
void App::record_tick()
{
    if (args_.record.empty())
    {
        return;
    }
    if (record_prev_.size() != raw_actions_.size())
    {
        record_prev_.assign(raw_actions_.size(), 0);
    }
    for (size_t a = 0; a < raw_actions_.size(); ++a)
    {
        if (raw_actions_[a] != record_prev_[a])
        {
            ScenarioInput in;
            in.frame = tick_;
            in.action = action_map_.name(static_cast<int>(a));
            in.down = raw_actions_[a] != 0;
            recording_.push_back(std::move(in));
            record_prev_[a] = raw_actions_[a];
        }
    }
}

void App::write_recording()
{
    if (args_.record.empty())
    {
        return;
    }
    std::string stem = fs::path(args_.record).stem().string();
    json input = json::array();
    for (const auto& r : recording_)
    {
        input.push_back({{"frame", r.frame}, {"action", r.action}, {"down", r.down}});
    }
    json doc = {
        {"description", "Recorded play session (" + std::to_string(tick_) + " ticks). Add expectations!"},
        {"game", game_.exports()->name},
        {"frames", tick_},
        {"seed", seed_},
        {"input", input},
        {"screenshots", json::array({{{"frame", tick_}, {"path", "out/" + stem + "/end.png"}}})},
        {"dump_state", "out/" + stem + "/state.json"},
        {"expect", json::array({{{"path", "/tick"}, {"op", "=="}, {"value", tick_}}})}};
    if (!scene_override_.empty())
    {
        doc["scene"] = scene_override_;
    }
    std::error_code ec;
    auto parent = fs::path(args_.record).parent_path();
    if (!parent.empty())
    {
        fs::create_directories(parent, ec);
    }
    std::ofstream(args_.record) << doc.dump(2) << "\n";
    GAMIC_INFO("record", "wrote %s (%zu input events, %llu ticks) — replay with --scenario",
               args_.record.c_str(), recording_.size(), static_cast<unsigned long long>(tick_));
}

} // namespace gamic
