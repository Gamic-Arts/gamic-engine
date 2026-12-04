// RmlUi documents (HTML/CSS-like screens and menus) on the engine's renderer.
//
// Determinism: the UI is driven inside the tick from the per-tick pointer, and RmlUi's clock is the
// simulation time, so clicks, transitions and animations replay exactly. Clicks reach the game as
// actions queued during the tick (`data-event-click="action('play')"` -> ui_actions()).
//
// Data binding: the game's reflected state is the data model "game" (`data-model="game"` on an
// element; `{{ score }}`, `data-if="lives > 0"`, `data-value="volume"`). Scalars only: i32/u32/u64,
// f32, bool, char[N] strings; enum fields bind as their names.
#pragma once

#include "world/types.h"

#include "ui/ui_scroll.h"
#include "ui/ui_transitions.h"
#include <gamic/game_api.h>
#include <gamic/math.h>

#include <nlohmann/json_fwd.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace gamic {

class Renderer;
class Assets;

// Editing keys a focused text field takes (queued by the app or a scenario, applied at the next tick).
enum class UiKey
{
    Backspace,
    Delete,
    Left,
    Right,
    Home,
    End,
    Enter,
    Up,
    Down
};
// Menu navigation (a gamepad's d-pad / stick and A): moves the focus between focusable elements (RCSS
// `tab-index: auto; nav: auto`) and clicks the focused one.
enum class UiNav
{
    Up,
    Down,
    Left,
    Right,
    Accept
};

class UiSystem
{
public:
    // Typing (per tick like the pointer, so scenarios can script it): text for the focused text field, and
    // its editing keys. text_focused: a text <input> or <textarea> has focus (the app turns the OS keyboard
    // on and stops reading game actions from the keyboard meanwhile).
    void queue_text(const std::string& utf8) { text_in_ += utf8; }
    void queue_key(UiKey k) { keys_in_.push_back(static_cast<int>(k)); }
    bool text_focused() const;
    // Menu navigation: the first move focuses the first focusable element of the topmost shown document that
    // has one; then the direction moves the focus (RmlUi's nav), Accept clicks it.
    void navigate(UiNav n) { nav_in_.push_back(static_cast<int>(n)); }
    // Accessibility "text size": multiplies the dp unit (0.75..1.5), so every dp-sized element grows with its
    // text.
    void set_text_scale(float k);
    float text_scale() const { return text_scale_; }
    UiSystem();
    ~UiSystem();
    bool init(Renderer* renderer, Assets* assets, int width, int height, const std::string& assets_dir,
              std::string* error);
    void shutdown();
    void resize(int width, int height); // virtual resolution changed
    // Render pixels per virtual pixel (Renderer::set_render_scale): RmlUi lays out and rasterizes text at
    // this dp ratio, so documents are sharp on a Retina window; the API stays in virtual px.
    void set_scale(float s);
    void set_safe_area(const float insets[4]); // data model: safe_left/top/right/bottom (virtual px)
    void set_fallback_fonts(const std::vector<std::string>& paths) { fallback_fonts_ = paths; } // before init
    void set_i18n(const class I18n* i18n); // documents' static text is translated through it
    void retranslate() { reload_documents(); }
    bool ready() const { return context_ != nullptr; }

    // (Re)creates the "game" data model over the state; reloads open documents so they bind to it.
    void bind_state(const TypeInfo* type, std::vector<uint8_t>* state);
    uint32_t load(const std::string& path, std::string* error); // assets/ui/*.rml -> document id (>= 1)
    void show(uint32_t doc, bool visible);
    void clear(); // closes every document (reset)

    // Tick: feed this tick's pointer, update (clicks -> actions), then after the game's update refresh
    // bindings. The back swipe's indicator (input/back_swipe.h): a disc with a chevron at the left edge by
    // the finger, sliding in with the drag and turning solid once letting go would go back. shown 0 hides it.
    void set_back_swipe(float shown, float progress, Vec2 at);
    void begin_tick(double time, Vec2 pointer, bool down);
    void end_tick();
    void render(double time);
    const std::vector<GamicUiAction>& actions() const { return actions_; }

    // Scenario helpers.
    bool element_center(const std::string& id, Vec2& out, std::string* error);
    bool element_rect(const std::string& id, float xywh[4]);
    nlohmann::json dump();
    // The visible elements an agent can read or click: those with an id, buttons, inputs, and text
    // leaves, with their rect (virtual px) and short text; topmost document first.
    nlohmann::json visible_elements();
    void poll_reload();                       // windowed: reload documents when ui/ files change
    std::vector<std::string> take_messages(); // RmlUi warnings/errors since the last call (validate)

    struct Impl;

private:
    struct Doc
    {
        std::string path;
        void* element = nullptr; // Rml::ElementDocument*
        bool visible = false;
    };
    void reload_documents();

    std::unique_ptr<Impl> impl_;
    void* context_ = nullptr; // Rml::Context*
    float safe_[4] = {};
    std::vector<std::string> fallback_fonts_;
    std::string assets_dir_;
    std::vector<Doc> docs_;
    std::vector<GamicUiAction> actions_;
    const TypeInfo* state_type_ = nullptr;
    std::vector<uint8_t>* state_ = nullptr;
    bool pointer_was_down_ = false;
    float text_scale_ = 1;
    std::string text_in_;      // typed this tick (UTF-8), for the focused text field
    std::vector<int> keys_in_; // editing keys this tick (UiKey)
    std::vector<int> nav_in_;  // menu navigation this tick (UiNav)
    void apply_nav(int n);
    float scale_ = 1;
    void* back_doc_ = nullptr; // the indicator's own document (Rml::ElementDocument*), made on first use
    int vw_ = 1280;
    int vh_ = 720;
    DragScroll drag_scroll_;    // touch-style drag scrolling of overflow containers (ui_scroll.h)
    UiTransitions transitions_; // enter / leave transitions of documents and pop-ups (ui_transitions.h)
    std::filesystem::file_time_type ui_mtime_{};
};

} // namespace gamic
