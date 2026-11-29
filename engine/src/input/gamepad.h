// Gamepads (SDL3): input.json binds actions to "Pad:<control>" names next to keys (buttons, the d-pad, stick
// directions past half-way, triggers past half-way), and games read the analog sticks and triggers through
// GamicEngineAPI gamepad (g.input.gamepad()). Every connected pad counts; the first one with input wins the
// analog read. Headless runs have no pads: scenarios set the sticks ({"pad_left": [x, y]}).
#pragma once

#include <gamic/game_api.h>

#include <string>
#include <vector>

namespace gamic {

constexpr int kPadCodeBase = 1000;   // action codes at or above this are pad controls, below are SDL scancodes

// "Pad:A" -> its code (kPadCodeBase + n), -1 if unknown; the valid names for error messages.
int pad_code(const std::string& name);
std::string pad_names();

class Gamepads {
public:
    ~Gamepads();
    void added(uint32_t joystick_id);
    void removed(uint32_t joystick_id);
    bool down(int code) const;                 // a pad control held on any pad
    int code_of_button(int sdl_button) const;  // the code an SDL button event is, -1 if none
    GamicGamepad state() const;                // sticks (+y up, dead zone applied) and triggers 0..1
    void simulate(bool left, GamicVec2 v);     // headless: a stick held at v until changed
    size_t count() const { return pads_.size(); }

private:
    std::vector<void*> pads_;                  // SDL_Gamepad*
    GamicVec2 sim_left_{0, 0}, sim_right_{0, 0};
};

} // namespace gamic
