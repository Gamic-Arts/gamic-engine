// Dear ImGui inspector (windowed mode, F1). Lists entities, edits any reflected component or the
// game state in place, and exposes pause/step/reset/reload. Drawn on the swapchain after the game
// image is blitted, so it never appears in screenshots.
#pragma once

#include "world/serialize.h"

#include <gamic/game_api.h>

#include <functional>
#include <string>

#include <webgpu/webgpu_cpp.h>

union SDL_Event;
struct SDL_Window;

namespace gamic {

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
};

class Inspector
{
  public:
    bool init(SDL_Window* window, const wgpu::Device& device, wgpu::TextureFormat swapchain_format);
    void shutdown();
    bool process_event(const SDL_Event& e); // true if ImGui wants the input
    bool wants_keyboard() const;
    bool wants_mouse() const; // the pointer is over an inspector window
    void toggle() { visible_ = !visible_; }
    void set_visible(bool v) { visible_ = v; }
    bool visible() const { return visible_; }
    GamicEntity selected() const { return selected_; }
    void select(GamicEntity e) { selected_ = e; }

    void build(InspectorContext& ctx);              // call once per frame (between game render and end_frame)
    void draw(const wgpu::RenderPassEncoder& pass); // inside the window pass, after the game image

  private:
    bool edit_field(const FieldInfo& f, uint8_t* base, Serializer& s);
    bool ready_ = false;
    bool visible_ = false;
    bool frame_built_ = false;
    GamicEntity selected_ = 0;
    char filter_[64] = {};
};

} // namespace gamic
