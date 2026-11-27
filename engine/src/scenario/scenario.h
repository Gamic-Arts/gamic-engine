// Scenarios: JSON files that drive a deterministic headless run — scripted input, screenshots,
// a state dump, and assertions on that dump. This is the main "did my change work?" tool.
//
// Timing convention: "frame N" means "the moment N ticks have completed".
//   - input events at frame N take effect for tick N (the N+1-th update)
//   - screenshots at frame N show the state after N ticks (frame 0 = right after init)
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace gamic {

struct ScenarioInput {
    uint64_t frame = 0;
    std::string action; // empty for pointer events
    bool down = true;
    bool has_pointer = false; // {"frame": N, "pointer": [x, y], "down": true} — virtual pixels
    float pointer_x = 0, pointer_y = 0;
};

struct ScenarioScreenshot {
    uint64_t frame = 0;
    std::string path;
};

struct ScenarioExpect {
    std::string path; // JSON pointer into the state dump, e.g. "/state/score" or "/entities/player/Transform/position/0"
    std::string op;   // == != < <= > >= exists
    nlohmann::json value;
    int64_t frame = -1; // evaluate after this many ticks; -1 = at the end of the run
};

struct Scenario {
    std::string description;
    std::string game;  // optional: which game this scenario targets ("testbed")
    std::string scene; // optional: scene override passed to the game's init
    uint64_t frames = 60;
    uint64_t seed = 1;
    std::vector<ScenarioInput> input;
    std::vector<ScenarioScreenshot> screenshots;
    std::string dump_state; // optional output path
    std::vector<ScenarioExpect> expect;
};

bool parse_scenario(const nlohmann::json& doc, Scenario& out, std::string* error);
bool load_scenario(const std::string& path, Scenario& out, std::string* error);

// Returns one human-readable message per failed expectation (empty = all passed).
std::vector<std::string> evaluate_expectations(const std::vector<ScenarioExpect>& expects,
                                               const nlohmann::json& state);

} // namespace gamic
