// Command-line parsing. Run `vibe --help` for the user-facing description.
#pragma once

#include "scenario/scenario.h"

#include <optional>
#include <string>
#include <vector>

namespace vibe {

struct Args {
    bool help = false;
    bool headless = false;
    bool no_gpu = false;
    bool hot_reload = true;
    bool log_json = false;
    bool gpu_debug = false;
    std::string scenario;
    std::string assets_dir;
    std::string game_path;
    std::string dump_state;
    std::optional<uint64_t> frames;
    std::optional<uint64_t> seed;
    std::vector<ScenarioScreenshot> screenshots;
    int width = 1280;
    int height = 720;
};

bool parse_args(int argc, const char* const* argv, Args& out, std::string* error);
const char* usage_text();

} // namespace vibe
