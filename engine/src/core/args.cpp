#include "core/args.h"

#include <charconv>
#include <cstring>

#ifndef GAMIC_DEFAULT_GAME
#define GAMIC_DEFAULT_GAME "testbed"
#endif

namespace gamic {
namespace {

bool parse_u64(const char* s, uint64_t& out)
{
    auto [p, ec] = std::from_chars(s, s + std::strlen(s), out);
    return ec == std::errc() && *p == '\0';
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
                F5 reload game, F6 reset state, F12 screenshot, P pause, . step one tick, Esc quit.
)";
}

bool parse_args(int argc, const char* const* argv, Args& out, std::string* error)
{
    out = Args{};
    auto need = [&](int& i, const char* flag) -> const char*
    {
        if (i + 1 >= argc)
        {
            if (error)
            {
                *error = std::string(flag) + " requires a value";
            }
            return nullptr;
        }
        return argv[++i];
    };
    for (int i = 1; i < argc; ++i)
    {
        const char* a = argv[i];
        const char* v = nullptr;
        if (!std::strcmp(a, "--help") || !std::strcmp(a, "-h"))
        {
            out.help = true;
        }
        else if (!std::strcmp(a, "--headless"))
        {
            out.headless = true;
        }
        else if (!std::strcmp(a, "--no-gpu"))
        {
            out.no_gpu = true;
        }
        else if (!std::strcmp(a, "--no-hot-reload"))
        {
            out.hot_reload = false;
        }
        else if (!std::strcmp(a, "--log-json"))
        {
            out.log_json = true;
        }
        else if (!std::strcmp(a, "--gpu-debug"))
        {
            out.gpu_debug = true;
        }
        else if (!std::strcmp(a, "--serve"))
        {
            out.serve = out.headless = true;
        }
        else if (!std::strcmp(a, "--validate"))
        {
            out.validate = out.headless = out.no_gpu = true;
        }
        else if (!std::strcmp(a, "--debug-physics"))
        {
            out.physics_debug = true;
        }
        else if (!std::strcmp(a, "--no-audio"))
        {
            out.audio = false;
        }
        else if (!std::strcmp(a, "--update-goldens"))
        {
            out.update_goldens = true;
        }
        else if (!std::strcmp(a, "--game"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            out.game = v;
        }
        else if (!std::strcmp(a, "--scene"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            out.scene = v;
        }
        else if (!std::strcmp(a, "--record"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            out.record = v;
        }
        else if (!std::strcmp(a, "--port"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            uint64_t n = 0;
            if (!parse_u64(v, n) || n > 65535)
            {
                if (error)
                {
                    *error = std::string("--port expects 0..65535, got ") + v;
                }
                return false;
            }
            out.port = static_cast<int>(n);
        }
        else if (!std::strcmp(a, "--scenario"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            out.scenario = v;
            out.headless = true;
        }
        else if (!std::strcmp(a, "--assets"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            out.assets_dir = v;
        }
        else if (!std::strcmp(a, "--load-state"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            out.load_state = v;
        }
        else if (!std::strcmp(a, "--dump-state"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            out.dump_state = v;
        }
        else if (!std::strcmp(a, "--frames") || !std::strcmp(a, "--seed"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            uint64_t n = 0;
            if (!parse_u64(v, n))
            {
                if (error)
                {
                    *error = std::string(a) + ": not a non-negative integer: " + v;
                }
                return false;
            }
            (a[2] == 'f' ? out.frames : out.seed) = n;
        }
        else if (!std::strcmp(a, "--screenshot"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            const char* colon = std::strchr(v, ':');
            uint64_t n = 0;
            if (!colon || !parse_u64(std::string(v, colon).c_str(), n) || !colon[1])
            {
                if (error)
                {
                    *error = std::string("--screenshot expects <frame>:<path>, got ") + v;
                }
                return false;
            }
            ScenarioScreenshot shot;
            shot.frame = n;
            shot.path = colon + 1;
            out.screenshots.push_back(std::move(shot));
        }
        else if (!std::strcmp(a, "--size"))
        {
            if (!(v = need(i, a)))
            {
                return false;
            }
            int w = 0, h = 0;
            if (std::sscanf(v, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0)
            {
                if (error)
                {
                    *error = std::string("--size expects <w>x<h>, got ") + v;
                }
                return false;
            }
            out.width = w;
            out.height = h;
            out.size_given = true;
        }
        else
        {
            if (error)
            {
                *error = std::string("unknown option: ") + a + " (see --help)";
            }
            return false;
        }
    }
    return true;
}

} // namespace gamic
