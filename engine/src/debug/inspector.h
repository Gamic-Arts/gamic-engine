// Dear ImGui inspector (windowed mode, F1). Lists entities, edits any reflected component or the
// game state in place, exposes pause/step/reset/reload, and sends game commands: typed, or from the buttons a
// game lists in its assets (debug_commands.json). Drawn on the swapchain after the game
// image is blitted, so it never appears in screenshots.
#pragma once

#include "world/serialize.h"

#include <gamic/game_api.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <webgpu/webgpu_cpp.h>

union SDL_Event;
struct SDL_Window;

namespace gamic {

// What the inspector shows and edits this frame, filled in by the app.
struct InspectorContext
{
    World* world = nullptr;
    Serializer* serializer = nullptr;
    const TypeInfo* state_type = nullptr;
    void* state = nullptr;
    uint64_t tick = 0;
    bool* paused = nullptr;
    bool* step_once = nullptr;
    bool* physics_debug = nullptr;
    float fps = 0;
    std::string stats;
    std::function<void()> reset;
    std::function<void()> reload;
    // Queues a game command, as the debug server's "game" does (the game reads g.commands() next tick)
    std::function<void(const std::string&)> command;
    // The game's list of command buttons: {"groups": [{"name": "...", "buttons": [{"label": "...",
    // "command": "..."}]}]}. A button's command may hold several, separated by ";". No file: no buttons.
    std::string commands_file;
};

class Inspector
{
public:
    // Sets up ImGui for the window and its swapchain format. Returns false without a window or device.
    bool init(SDL_Window* window, const wgpu::Device& device, wgpu::TextureFormat swapchain_format);
    void shutdown();

    // Passes an input event to ImGui. Returns true when the inspector is visible and wants that input (the
    // game should not get it).
    bool process_event(const SDL_Event& event);

    // Whether keyboard input goes to an inspector text field.
    bool wants_keyboard() const;

    // Whether the pointer is over an inspector window.
    bool wants_mouse() const;

    void toggle() { visible_ = !visible_; }
    void set_visible(bool visible) { visible_ = visible; }
    bool visible() const { return visible_; }
    GamicEntity selected() const { return selected_; }
    void select(GamicEntity entity) { selected_ = entity; }

    // Builds the inspector's UI for this frame (once per frame, after the game renders).
    void build(InspectorContext& context);

    // Draws what build made, inside the window's render pass after the game image.
    void draw(const wgpu::RenderPassEncoder& pass);

private:
    // An editor for one reflected field of the struct at base. Returns true when the user changed it.
    bool edit_field(const FieldInfo& field, uint8_t* base, Serializer& serializer);
    void build_controls(InspectorContext& context);
    void build_entity_list(InspectorContext& context);
    void build_selected(InspectorContext& context);
    // The command line and the game's buttons
    void build_commands(InspectorContext& context);
    // Reads the game's button list (again when asked: the file can be edited while the game runs)
    void load_commands(const std::string& path);

    struct CommandGroup
    {
        std::string name;
        std::vector<std::pair<std::string, std::string>> buttons; // label, command
    };

    bool ready_ = false;
    bool visible_ = false;
    bool frame_built_ = false;
    GamicEntity selected_ = 0;
    char filter_[64] = {};
    char command_[256] = {};
    std::string last_command_;
    std::vector<CommandGroup> command_groups_;
    std::string commands_loaded_from_;
};

} // namespace gamic
