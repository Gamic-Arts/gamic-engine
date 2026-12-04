// The debug server loop, asset validation (--validate), and input recording (--record). The commands:
// app_commands.cpp.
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
json err(const std::string& msg)
{
    return {{"ok", false}, {"error", msg}};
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

// ---- Validation -------------------------------------------------------------------------------
namespace {

// The JSON files under assets/<folder>, relative to assets/ and sorted (so reports read the same each run).
std::vector<std::string> json_files_under(const std::string& assets_dir, const std::string& folder)
{
    std::vector<std::string> files;
    std::error_code fs_error;
    const fs::path root = fs::path(assets_dir) / folder;
    if (!fs::exists(root, fs_error))
    {
        return files;
    }
    for (const auto& entry : fs::recursive_directory_iterator(root, fs_error))
    {
        if (entry.path().extension() == ".json")
        {
            files.push_back(fs::relative(entry.path(), assets_dir).string());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

} // namespace

bool App::Validation::belongs(const json& document) const
{
    return !document.is_object() || !document.contains("game") || document["game"] == game;
}

int App::run_validate()
{
    Validation report;
    report.game = game_.exports()->name;
    assets_->set_placeholder_generated_meshes(true);
    validate_scenes(report);
    validate_prefabs(report);
    validate_scenarios(report);
    world_.clear();
    validate_ui(report);
    json summary = {{"game", report.game},
                    {"checked", report.checked},
                    {"problems", report.problems},
                    {"result", report.problems.empty() ? "pass" : "fail"}};
    for (const auto& problem : report.problems)
    {
        GAMIC_ERROR("validate", "%s", problem.c_str());
    }
    std::printf("%s\n", summary.dump().c_str());
    return report.problems.empty() ? kExitOk : kExitSetup;
}

void App::validate_scenes(Validation& report)
{
    for (const std::string& file : json_files_under(assets_dir_, "scenes"))
    {
        json document;
        std::string error;
        if (!serializer_->read_json_file(file, document, &error))
        {
            report.problems.push_back(error);
            continue;
        }
        if (!report.belongs(document))
        {
            continue;
        }
        ++report.checked;
        world_.clear();
        if (!serializer_->load_scene(document, &error))
        {
            report.problems.push_back(file + ": " + error);
        }
    }
}

void App::validate_prefabs(Validation& report)
{
    for (const std::string& file : json_files_under(assets_dir_, "prefabs"))
    {
        json document;
        std::string error;
        if (!serializer_->read_json_file(file, document, &error))
        {
            report.problems.push_back(error);
            continue;
        }
        if (!report.belongs(document))
        {
            continue;
        }
        ++report.checked;
        world_.clear();
        if (!serializer_->spawn_prefab(file, "", &error))
        {
            report.problems.push_back(file + ": " + error);
        }
    }
}

void App::validate_scenarios(Validation& report)
{
    for (const std::string& file : json_files_under(assets_dir_, "scenarios"))
    {
        Scenario scenario;
        std::string error;
        if (!load_scenario((fs::path(assets_dir_) / file).string(), scenario, &error))
        {
            report.problems.push_back(file + ": " + error);
            continue;
        }
        if (!scenario.game.empty() && scenario.game != report.game)
        {
            continue;
        }
        ++report.checked;
        for (const auto& input : scenario.input)
        {
            if (!input.has_pointer && action_map_.index_of_name(input.action) < 0)
            {
                report.problems.push_back(file + ": unknown action \"" + input.action + "\"");
            }
        }
        if (!scenario.scene.empty())
        {
            world_.clear();
            if (!serializer_->load_scene_file(scenario.scene, &error))
            {
                report.problems.push_back(file + ": " + error);
            }
        }
    }
}

void App::validate_ui(Validation& report)
{
    // UI documents: load each one and report RmlUi errors/warnings (unknown properties, bad bindings). The
    // game's init runs first so bound values (colours, sprite names in data-style-*) are what the documents
    // see at run time, not an all-zero state that would make every bound style empty.
    if (!ui_.ready())
    {
        return;
    }
    init_game(args_.seed.value_or(1));
    world_.clear();
    std::error_code fs_error;
    const fs::path ui_dir = fs::path(assets_dir_) / "ui";
    const char* base = SDL_GetBasePath();
    for (auto it = fs::recursive_directory_iterator(ui_dir, fs_error);
         !fs_error && it != fs::recursive_directory_iterator(); it.increment(fs_error))
    {
        if (it->path().extension() != ".rml")
        {
            continue;
        }
        const std::string file = fs::relative(it->path(), assets_dir_).generic_string();
        // ui/<name>/... belongs to game <name> when such a game library exists (engine repo: testbed, orbs).
        const fs::path sub = fs::relative(it->path(), ui_dir);
        const std::string owner = sub.has_parent_path() ? sub.begin()->string() : "";
        if (!owner.empty() && owner != report.game &&
            fs::exists(fs::path(base ? base : "") / ("libgame_" + owner + ".dylib"), fs_error))
        {
            continue;
        }
        ui_.take_messages();
        std::string error;
        ++report.checked;
        if (!ui_.load(file, &error))
        {
            report.problems.push_back(file + ": " + error);
        }
        for (const std::string& message : ui_.take_messages())
        {
            report.problems.push_back(file + ": " + message);
        }
    }
    ui_.clear();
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
            ScenarioInput input;
            input.frame = tick_;
            input.action = action_map_.name(static_cast<int>(a));
            input.down = raw_actions_[a] != 0;
            recording_.push_back(std::move(input));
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
    for (const auto& recorded : recording_)
    {
        input.push_back({{"frame", recorded.frame}, {"action", recorded.action}, {"down", recorded.down}});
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
    std::error_code fs_error;
    auto parent = fs::path(args_.record).parent_path();
    if (!parent.empty())
    {
        fs::create_directories(parent, fs_error);
    }
    std::ofstream(args_.record) << doc.dump(2) << "\n";
    GAMIC_INFO("record", "wrote %s (%zu input events, %llu ticks) — replay with --scenario",
               args_.record.c_str(), recording_.size(), static_cast<unsigned long long>(tick_));
}

} // namespace gamic
