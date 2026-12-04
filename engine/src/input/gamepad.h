// Gamepads (SDL3): input.json binds actions to "Pad:<control>" names next to keys (buttons, the d-pad, stick
// directions past half-way, triggers past half-way), and games read the analog sticks and triggers through
// GamicEngineAPI gamepad (g.input.gamepad()). Every connected pad counts; the first one with input wins the
// analog read. Headless runs have no pads: scenarios set the sticks ({"pad_left": [x, y]}).
#pragma once

#include <gamic/game_api.h>

#include <string>
#include <vector>

namespace gamic {

constexpr int kPadCodeBase = 1000; // action codes at or above this are pad controls, below are SDL scancodes

// The action code of a gamepad binding name ("Pad:A" -> kPadCodeBase + its index); -1 if unknown.
int pad_code(const std::string& name);

// Every valid binding name, comma-separated, for error messages.
std::string pad_names();

class Gamepads
{
public:
    ~Gamepads();

    // Opens a pad SDL reports as connected.
    void added(uint32_t joystick_id);

    // Closes a pad SDL reports as disconnected.
    void removed(uint32_t joystick_id);

    // Whether a pad control (an action code from pad_code) is held on any pad.
    bool down(int code) const;

    // The action code of an SDL gamepad button; -1 if it has none.
    int code_of_button(int sdl_button) const;

    // The analog state: sticks (+y up, dead zone applied) and triggers 0..1, from the first pad with input.
    GamicGamepad state() const;

    // Headless: holds the left or right stick at value until changed (scenario "pad_left" / "pad_right").
    void simulate(bool left, GamicVec2 value);

    // How many pads are connected.
    size_t count() const { return pads_.size(); }

private:
    std::vector<void*> pads_; // SDL_Gamepad*
    GamicVec2 simulated_left_{0, 0};
    GamicVec2 simulated_right_{0, 0};
};

} // namespace gamic
