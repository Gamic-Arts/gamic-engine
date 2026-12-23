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

    // The action code of an SDL gamepad button pressed on a pad (its joystick id); -1 if it has none.
    int code_of_button(uint32_t joystick_id, int sdl_button) const;

    // The analog state: sticks (+y up, dead zone applied) and triggers 0..1, from the first pad with input.
    GamicGamepad state() const;

    // Headless: holds the left or right stick at value until changed (scenario "pad_left" / "pad_right").
    void simulate(bool left, GamicVec2 value);

    // Records which kind of device was pressed last: a pad (true) or a key, mouse button or touch (false).
    void set_last_used(bool pad) { last_used_ = pad; }

    // How many pads are connected.
    size_t count() const { return pads_.size(); }

private:
    // One connected pad
    struct Pad
    {
        void* handle;       // SDL_Gamepad*
        bool swapped_faces; // it calls itself a Switch pad but is labelled like an Xbox one (gamepad.cpp)
    };

    std::vector<Pad> pads_;
    GamicVec2 simulated_left_{0, 0};
    GamicVec2 simulated_right_{0, 0};
    mutable bool last_used_ = false; // a pad was pressed (or its stick moved) after the last key or touch
};

} // namespace gamic
