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

namespace Rml {
class DataModelConstructor;
} // namespace Rml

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
    UiSystem();
    ~UiSystem();
    UiSystem(const UiSystem&) = delete;
    UiSystem& operator=(const UiSystem&) = delete;

    // ---- setup
    // Starts RmlUi with every font under assets/fonts and a context of width x height (virtual px). False
    // (error says why) if RmlUi can't start.
    bool init(Renderer* renderer, Assets* assets, int width, int height, const std::string& assets_dir,
              std::string* error);
    void shutdown();
    bool ready() const { return context_ != nullptr; }
    // Fonts used for characters the document's own font lacks (assets-relative paths). Call before init.
    void set_fallback_fonts(const std::vector<std::string>& paths) { fallback_fonts_ = paths; }
    // Documents' static text is translated through it (null: no translation).
    void set_i18n(const class I18n* i18n);
    // Reloads the documents so their static text is translated again (after a language change).
    void retranslate() { reload_documents(); }
    void resize(int width, int height); // the virtual resolution changed
    // Render pixels per virtual pixel (Renderer::set_render_scale): RmlUi lays out and rasterizes text at
    // this dp ratio, so documents are sharp on a Retina window; the API stays in virtual px.
    void set_scale(float scale);
    // Accessibility "text size": multiplies the dp unit (clamped to 0.75..1.5), so every dp-sized element
    // grows with its text.
    void set_text_scale(float scale);
    float text_scale() const { return text_scale_; }
    // The safe-area insets {left, top, right, bottom} (virtual px), bound as safe_left/top/right/bottom.
    void set_safe_area(const float insets[4]);

    // ---- documents
    // (Re)creates the "game" data model over the state; reloads open documents so they bind to it.
    void bind_state(const TypeInfo* type, std::vector<uint8_t>* state);
    // Loads assets/<path> (a .rml document, hidden) and returns its id (>= 1); loading the same path again
    // returns the same id. 0 when it can't be loaded (error says why).
    uint32_t load(const std::string& path, std::string* error);
    // Shows or hides a document (with its enter / leave transition). Cheap to call every tick.
    void show(uint32_t document, bool visible);
    void clear(); // closes every document (reset)

    // ---- input, per tick (scenarios script it the same way)
    // Text for the focused text field (UTF-8) and its editing keys, applied at the next begin_tick.
    void queue_text(const std::string& utf8) { text_in_ += utf8; }
    void queue_key(UiKey key) { keys_in_.push_back(static_cast<int>(key)); }
    // Whether a text <input> or <textarea> has focus: the app turns the OS keyboard on and stops reading
    // game actions from the keyboard meanwhile.
    bool text_focused() const;
    // Menu navigation: the first move focuses the first focusable element of the topmost shown document that
    // has one; then the direction moves the focus (RmlUi's nav), Accept clicks it.
    void navigate(UiNav nav) { nav_in_.push_back(static_cast<int>(nav)); }

    // ---- tick and draw
    // The back swipe's indicator (input/back_swipe.h): a disc with a chevron at the left edge by the finger    // (finger: virtual px), sliding in with the drag (progress 0..1) and turning solid once letting go would go
    // back. shown: its opacity, 0 hides it.
    void set_back_swipe(float shown, float progress, Vec2 finger);
    // Feeds this tick's pointer (virtual px) and queued input and updates the documents; clicks become
    // actions(). time: the UI clock (simulation seconds).
    void begin_tick(double time, Vec2 pointer, bool down);
    // After the game's update: re-evaluates the bindings whose state fields changed.
    void end_tick();
    void render(double time);
    // The actions clicked this tick (`data-event-click="action('play')"`).
    const std::vector<GamicUiAction>& actions() const { return actions_; }

    // ---- inspection (scenarios, agents, dumps; ui_inspect.cpp)
    // The centre of the visible element with this id (virtual px). False (error says why: no such id, hidden,
    // or covered by something a real click would hit instead).
    bool element_center(const std::string& id, Vec2& out, std::string* error);
    // The rect {x, y, width, height} (virtual px) of the visible element with this id ("pad" or "#pad").
    bool element_rect(const std::string& id, float xywh[4]);
    // Every document (visible, loaded) and every element with an id (visible, text, scroll state).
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
    void load_fonts(const std::string& assets_dir);
    void bind_engine_values(Rml::DataModelConstructor& model);
    void reload_documents();
    void apply_keys();
    void apply_nav(int nav);
    bool focus_first(); // focuses the first focusable element of the topmost shown document that has one
    std::string document_path(const Rml::Element* document) const;
    std::string known_ids() const;
    std::string covering(Rml::Element* element, Vec2 point) const;
    void add_visible(Rml::Element* element, const std::string& path, nlohmann::json& out) const;
    nlohmann::json dump_element(Rml::Element* element, const std::string& path) const;

    std::unique_ptr<Impl> impl_;
    void* context_ = nullptr; // Rml::Context*
    float safe_area_[4] = {};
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
    float scale_ = 1;
    void* back_doc_ = nullptr; // the indicator's own document (Rml::ElementDocument*), made on first use
    int width_ = 1280;         // virtual px
    int height_ = 720;
    DragScroll drag_scroll_;    // touch-style drag scrolling of overflow containers (ui_scroll.h)
    UiTransitions transitions_; // enter / leave transitions of documents and pop-ups (ui_transitions.h)
    std::filesystem::file_time_type ui_mtime_{};
};

} // namespace gamic
