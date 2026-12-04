// Command-line parsing for the gamic executable. `gamic --help` (usage_text) describes every option.
#pragma once

#include "scenario/scenario.h"

#include <optional>
#include <string>
#include <vector>

namespace gamic {

struct Args
{
    bool help = false;
    bool headless = false;
    bool no_gpu = false;
    bool hot_reload = true;
    bool log_json = false;
    bool gpu_debug = false;
    bool serve = false;
    bool validate = false;
    bool physics_debug = false;
    bool audio = true;
    bool update_goldens = false; // scenario: overwrite golden images with this run's screenshots
    int port = -1;               // -1 = default (7777 when windowed or serving), 0 = off
    std::string game;            // name ("testbed") or path to a .dylib
    std::string scene;           // scene override passed to the game's init
    std::string record;          // windowed: write a replayable scenario here on exit
    std::string scenario;
    std::string assets_dir;
    std::string dump_state;
    std::string load_state; // start from a save state (app_state.cpp)
    std::optional<uint64_t> frames;
    std::optional<uint64_t> seed;
    std::vector<ScenarioScreenshot> screenshots;
    int width = 1280;
    int height = 720;
    // set by --size (or a scenario "resolution"): wins over config/display.json "resolution"
    bool size_given = false;
};

// Parses the command line into out (reset to defaults first). Returns false on an unknown option or a bad
// value, with a message for the user in *error (when error isn't null).
bool parse_args(int argc, const char* const* argv, Args& out, std::string* error);

// The --help text: every mode, option, exit code and window hotkey.
const char* usage_text();

} // namespace gamic
