// The engine's top level: owns the window, renderer, input, game module and game memory, and
// runs either the interactive loop or a deterministic headless run.
#pragma once

#include "core/args.h"
#include "core/timestep.h"
#include "host/game_module.h"
#include "input/input.h"
#include "render/renderer.h"
#include "scenario/scenario.h"

#include <engine/game_api.h>

#include <cstdint>
#include <string>
#include <vector>

struct SDL_Window;

namespace vibe {

enum ExitCode : int { kExitOk = 0, kExitExpectFailed = 1, kExitSetup = 2, kExitGameCrash = 3 };

class App {
public:
    int run(const Args& args);

    // Called by the C trampolines in the engine API table.
    bool api_action(VibeActionId id, int kind) const;
    VibeTexture api_load_texture(const char* path);
    Renderer& renderer() { return renderer_; }

private:
    bool setup(const Args& args, std::string* error);
    void teardown();
    int run_windowed();
    int run_headless();

    void init_game_state(uint64_t seed);
    void handle_reload_result(const VibeGameExports* before);
    bool tick(); // one fixed update; false if the game faulted
    bool render(float alpha, const std::string& screenshot_path = {});
    bool dump_state(nlohmann::json& out);
    void draw_engine_overlay();

    Args args_;
    std::string assets_dir_;
    SDL_Window* window_ = nullptr;
    bool sdl_initialized_ = false;
    Renderer renderer_;
    ActionMap action_map_;
    ActionState actions_;
    std::vector<uint8_t> raw_actions_;  // raw "down" for this tick (keys or scenario)
    std::vector<uint8_t> latched_down_; // key presses since last tick (so fast taps aren't lost)
    GameModule game_;
    VibeEngineAPI api_{};
    std::vector<uint8_t> game_memory_;
    uint32_t state_version_ = 0;
    size_t state_size_ = 0;
    uint64_t seed_ = 1;
    uint64_t tick_ = 0;
    FixedTimestep timestep_;

    // windowed-mode UI state
    bool paused_ = false;
    bool step_once_ = false;
    std::string toast_;
    double toast_until_ = 0;
};

} // namespace vibe
