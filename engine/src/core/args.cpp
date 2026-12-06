// Command-line parsing for the gamic executable (see usage_text for the options).
#include "core/args.h"

#include <charconv>
#include <cstdio>
#include <cstring>

#ifndef GAMIC_DEFAULT_GAME
#define GAMIC_DEFAULT_GAME "testbed"
#endif

namespace gamic {
namespace {

// Parses a whole string as a non-negative integer; false if it has anything else in it.
bool parse_u64(const char* text, uint64_t& out)
{
    auto [end, error] = std::from_chars(text, text + std::strlen(text), out);
    return error == std::errc() && *end == '\0';
}

bool fail(std::string* error, const std::string& message)
{
    if (error)
    {
        *error = message;
    }
    return false;
}

// Options without a value: each sets its flags on Args.
bool parse_switch(const char* option, Args& out)
{
    const auto matches = [&](const char* name)
    {
        return std::strcmp(option, name) == 0;
    };
    if (matches("--help") || matches("-h"))
    {
        out.help = true;
    }
    else if (matches("--headless"))
    {
        out.headless = true;
    }
    else if (matches("--no-gpu"))
    {
        out.no_gpu = true;
    }
    else if (matches("--no-hot-reload"))
    {
        out.hot_reload = false;
    }
    else if (matches("--log-json"))
    {
        out.log_json = true;
    }
    else if (matches("--gpu-debug"))
    {
        out.gpu_debug = true;
    }
    else if (matches("--serve"))
    {
        out.serve = true;
        out.headless = true;
    }
    else if (matches("--validate"))
    {
        out.validate = true;
        out.headless = true;
        out.no_gpu = true;
    }
    else if (matches("--debug-physics"))
    {
        out.physics_debug = true;
    }
    else if (matches("--no-audio"))
    {
        out.audio = false;
    }
    else if (matches("--update-goldens"))
    {
        out.update_goldens = true;
    }
    else
    {
        return false;
    }
    return true;
}

// The string-valued options: the Args field each one sets, or null if option isn't one of them.
std::string* string_option(const char* option, Args& out)
{
    const auto matches = [&](const char* name)
    {
        return std::strcmp(option, name) == 0;
    };
    if (matches("--game"))
    {
        return &out.game;
    }
    if (matches("--scene"))
    {
        return &out.scene;
    }
    if (matches("--record"))
    {
        return &out.record;
    }
    if (matches("--scenario"))
    {
        out.headless = true;
        return &out.scenario;
    }
    if (matches("--assets"))
    {
        return &out.assets_dir;
    }
    if (matches("--load-state"))
    {
        return &out.load_state;
    }
    if (matches("--dump-state"))
    {
        return &out.dump_state;
    }
    return nullptr;
}

// Options that take a value needing more than a copy into a string.
bool parse_value_option(const char* option, const char* value, Args& out, std::string* error)
{
    const auto matches = [&](const char* name)
    {
        return std::strcmp(option, name) == 0;
    };
    uint64_t number = 0;
    if (matches("--port"))
    {
        if (!parse_u64(value, number) || number > 65535)
        {
            return fail(error, std::string("--port expects 0..65535, got ") + value);
        }
        out.port = static_cast<int>(number);
    }
    else if (matches("--frames") || matches("--seed"))
    {
        if (!parse_u64(value, number))
        {
            return fail(error, std::string(option) + ": not a non-negative integer: " + value);
        }
        (matches("--frames") ? out.frames : out.seed) = number;
    }
    else if (matches("--screenshot"))
    {
        const char* colon = std::strchr(value, ':');
        if (!colon || !parse_u64(std::string(value, colon).c_str(), number) || !colon[1])
        {
            return fail(error, std::string("--screenshot expects <frame>:<path>, got ") + value);
        }
        ScenarioScreenshot shot;
        shot.frame = number;
        shot.path = colon + 1;
        out.screenshots.push_back(std::move(shot));
    }
    else if (matches("--size"))
    {
        int width = 0;
        int height = 0;
        if (std::sscanf(value, "%dx%d", &width, &height) != 2 || width <= 0 || height <= 0)
        {
            return fail(error, std::string("--size expects <w>x<h>, got ") + value);
        }
        out.width = width;
        out.height = height;
        out.size_given = true;
    }
    return true;
}

bool takes_value(const char* option)
{
    static const char* const kValueOptions[] = {"--game",   "--scene",      "--record",     "--scenario",
                                                "--assets", "--load-state", "--dump-state", "--port",
                                                "--frames", "--seed",       "--screenshot", "--size"};
    for (const char* name : kValueOptions)
    {
        if (std::strcmp(option, name) == 0)
        {
            return true;
        }
    }
    return false;
}

} // namespace

const char* usage_text()
{
    return R"(gamic — LLM-friendly game engine

Usage: gamic [options]

Modes:
  (default)                 Open a window and run the game with hot reload + debug server.
  --headless                No window. Runs a fixed number of ticks and exits.
  --scenario <file.json>    Run a scenario (implies --headless). See docs/SCENARIOS.md.
  --serve                   Headless, paused, driven by debug-server commands (step/get/set...).
  --validate                Load every scene/prefab/scenario for the game and report errors.

Headless options:
  --frames <n>              Ticks to simulate (overrides scenario).      default 60
  --seed <n>                RNG seed passed to game init (overrides).    default 1
  --screenshot <n>:<path>   Write a PNG after n ticks. Repeatable.
  --dump-state <path>       Write the game's JSON state dump at the end.
  --load-state <path>       Start from a save state (debug server save_state / scenario from_state).
  --no-gpu                  Simulation only; skip all rendering.
  --update-goldens          Copy this run's screenshots over their "golden" reference images.

General:
  --game <name|path>        Game name (libgame_<name>.dylib next to gamic) or a .dylib path. default: )" GAMIC_DEFAULT_GAME
           R"(
  --scene <path>            Scene override passed to the game (relative to assets/).
  --assets <dir>            Assets directory.                 default: <project>/assets
  --port <n>                Debug server port (0 = off).      default: 7777 (windowed/serve)
  --record <file.json>      Windowed: save your play session as a replayable scenario.
  --debug-physics           Draw collider wireframes (F3 toggles).
  --no-audio                Disable sound output.
  --size <w>x<h>            Virtual resolution.               default 1280x720 (or display.json)
  --no-hot-reload           Do not watch the game library for changes.
  --log-json                Emit logs as JSON lines on stderr.
  --gpu-debug               Enable GPU validation layers.
  --help                    Show this text.

Exit codes: 0 ok, 1 scenario expectation failed, 2 setup/usage error, 3 game crashed.

Window hotkeys: F1 inspector, F2 fly camera (RMB look, WASD/QE move), F3 physics debug,
                F5 reload game, F6 reset state, F12 screenshot, P pause, . step one tick,
                Esc quit (when the game binds no action to Escape).
)";
}

bool parse_args(int argc, const char* const* argv, Args& out, std::string* error)
{
    out = Args{};
    for (int i = 1; i < argc; ++i)
    {
        const char* option = argv[i];
        if (parse_switch(option, out))
        {
            continue;
        }
        if (!takes_value(option))
        {
            return fail(error, std::string("unknown option: ") + option + " (see --help)");
        }
        if (i + 1 >= argc)
        {
            return fail(error, std::string(option) + " requires a value");
        }
        const char* value = argv[++i];
        if (std::string* field = string_option(option, out))
        {
            *field = value;
        }
        else if (!parse_value_option(option, value, out, error))
        {
            return false;
        }
    }
    return true;
}

} // namespace gamic
