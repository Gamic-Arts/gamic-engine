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

// One scripted input event (an "input" entry). Exactly one kind is set: an action, a pointer event, or one of
// the other kinds below (has_pointer marks those as "not an action").
struct ScenarioInput
{
    uint64_t frame = 0;
    double time = -1;           // optional exact time (s, sub-tick); then frame = the tick containing it
    int64_t deliver_frame = -1; // optional: deliver this late (emulates a hitch; the timestamp stays `time`)
    std::string action;         // empty for pointer events
    bool down = true;
    bool has_pointer = false; // {"frame": N, "pointer": [x, y], "down": true} — virtual pixels
    bool move = false; // pointer move (drag) without changing down state: {"pointer": [x, y], "move": true}
    std::string click; // {"frame": N, "click": "#play"}: press at N, release at N+1 on a UI element
    std::string pick_file; // {"frame": N, "pick_file": "path"}: as if chosen in a file dialog / dropped
    std::string command;   // {"frame": N, "command": "text"}: a game command (game_api.h game_command)
    std::vector<std::string> speech; // {"frame": N, "speech": ["best", "alt"], "final": true}: as if heard
    bool speech_final = true;
    float mic_level = -1; // {"frame": N, "mic_level": 0.8}: the simulated microphone's loudness from N
    std::string text;     // {"frame": N, "text": "AB12"}: typed into the focused text field
    int ui_key = -1;    // {"frame": N, "key": "Backspace"}: an editing key (Delete Left Right Home End Enter)
    int pad_stick = -1; // {"frame": N, "pad_left": [x, y]} (0) / "pad_right" (1): a stick held from N
    float pad_x = 0;
    float pad_y = 0;
    // {"frame": N, "mouse": [dx, dy], "wheel": w, "right": true}: mouse motion, wheel, right and middle
    // buttons (the left button is the mouse pointer's: {"pointer": [x, y], "down": true})
    bool has_mouse = false;
    float mouse_dx = 0;
    float mouse_dy = 0;
    float wheel = 0;
    int right = -1;  // -1 unchanged, 0 released, 1 held
    int middle = -1; // the same, "middle": true
    float pointer_x = 0;
    float pointer_y = 0;
    uint32_t finger = 0; // pointer events: 0 = mouse, N > 0 = touch finger N (multi-touch)
};

// A screenshot to take after `frame` ticks, optionally compared with a golden image.
struct ScenarioScreenshot
{
    uint64_t frame = 0;
    std::string path;
    // Optional reference image: the screenshot must match it within the tolerances below.
    std::string golden;
    float max_mean_diff = 1.5f;     // mean |a-b| per channel, 0..255
    float max_changed_frac = 0.01f; // fraction of pixels with any channel differing by > 24
};

// Result of comparing two PNGs of the same size.
struct ImageDiff
{
    bool ok = false;        // both loaded and same size
    std::string error;      // why not ok
    float mean_diff = 0;    // mean |a-b| per channel, 0..255
    float changed_frac = 0; // fraction of pixels with any channel differing by > 24
};
// Compares two PNG files; when `diff_path` is non-empty, writes a visualization (changed pixels red).
ImageDiff compare_images(const std::string& a, const std::string& b, const std::string& diff_path = {});

// An assertion on the state dump: the value at `path` compared with `value` by `op`.
struct ScenarioExpect
{
    std::string path; // JSON pointer into the state dump, e.g. "/state/score" or
                      // "/entities/player/Transform/position/0"
    std::string op;   // == != < <= > >= exists
    nlohmann::json value;
    int64_t frame = -1; // evaluate after this many ticks; -1 = at the end of the run
};

// A whole scenario file.
struct Scenario
{
    std::string description;
    std::string game;  // optional: which game this scenario targets ("testbed")
    std::string scene; // optional: scene override passed to the game's init
    uint64_t frames = 60;
    uint64_t seed = 1;
    std::string locale; // optional: the device language games see (Game::language), e.g. "de"
    std::string clock;  // optional: the calendar clock at the start, "YYYY-MM-DDTHH:MM:SS" (api local_time)
    bool realtime = false; // optional: pace ticks to the wall clock (network tests: replies take real time)
    int width = 0;         // optional "resolution": [w, h] (virtual; default 1280x720)
    int height = 0;
    float safe_area[4] = {}; // optional "safe_area": [left, top, right, bottom] insets, virtual px
    nlohmann::json display;  // optional "display": keys of config/display.json that override it for this run
    // optional "services": how the simulated platform services behave (platform/services.h)
    nlohmann::json services;
    std::vector<ScenarioInput> input;
    std::vector<ScenarioScreenshot> screenshots;
    std::string dump_state; // optional output path
    std::string from_state; // optional: start from this save state (relative to the working directory)
    std::vector<ScenarioExpect> expect;
};

// Reads a scenario from parsed JSON into out. False with error set (what is wrong, and the accepted form)
// when a field is missing or malformed; error may be null.
bool parse_scenario(const nlohmann::json& doc, Scenario& out, std::string* error);

// Reads and parses the scenario file at path (see parse_scenario). False with error set when the file can't
// be opened or is not valid JSON.
bool load_scenario(const std::string& path, Scenario& out, std::string* error);

// Returns one human-readable message per failed expectation (empty = all passed).
std::vector<std::string> evaluate_expectations(const std::vector<ScenarioExpect>& expects,
                                               const nlohmann::json& state);

} // namespace gamic
