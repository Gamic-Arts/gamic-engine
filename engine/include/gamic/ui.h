// ui.h — immediate-mode in-game UI (HUDs, menus) built on draw_rect/draw_text + the pointer.
// Rendered into the game image, so it appears in screenshots and scenario tests.
//
// Write the layout ONCE as a function and call it from both phases:
//   update(): Ui ui{api, frame->width, frame->height, Ui::Mode::Input};   // buttons report clicks
//   render(): Ui ui{api, info->width, info->height, Ui::Mode::Draw};      // draws, never mutates
// Clicks are taken from the per-tick pointer state, so they're deterministic and scriptable
// (scenario {"frame": N, "pointer": [x, y], "down": true}).
#pragma once

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <algorithm>
#include <cstdio>

namespace gamic::ui {

struct Rect
{
    float x = 0;
    float y = 0;
    float w = 0;
    float h = 0;
    bool contains(Vec2 p) const { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
    Vec2 pos() const { return {x, y}; }
    Vec2 size() const { return {w, h}; }
    Vec2 center() const { return {x + w * 0.5f, y + h * 0.5f}; }
    Rect inset(float d) const { return {x + d, y + d, std::max(0.0f, w - 2 * d), std::max(0.0f, h - 2 * d)}; }
};

enum class Anchor
{
    TopLeft,
    TopCenter,
    TopRight,
    Left,
    Center,
    Right,
    BottomLeft,
    BottomCenter,
    BottomRight
};
enum class Align
{
    Left,
    Center,
    Right
};

struct Style
{
    GamicColor panel{0.02f, 0.03f, 0.06f, 0.55f};
    GamicColor border{1, 1, 1, 0.12f};
    GamicColor text{1, 1, 1, 1};
    GamicColor muted{0.75f, 0.8f, 0.9f, 1};
    GamicColor accent{0.3f, 0.8f, 1.0f, 1};
    GamicColor track{1, 1, 1, 0.12f};
    GamicColor button{0.16f, 0.2f, 0.28f, 0.92f};
    GamicColor button_hover{0.24f, 0.32f, 0.45f, 0.95f};
    GamicColor button_down{0.1f, 0.13f, 0.18f, 1};
    float text_scale = 1.6f;
    GamicFont font{0};            // TrueType font (load_font); {0} = built-in debug font
    float font_px_per_scale = 10; // with a font: size in px = text scale * this
    float padding = 10;
    float border_width = 1;
};

class Ui
{
public:
    enum class Mode
    {
        Input,
        Draw
    };

    Ui(const GamicEngineAPI* api, int32_t width, int32_t height, Mode mode, Style style = {})
        : api_(api), w_(static_cast<float>(width)), h_(static_cast<float>(height)), mode_(mode), style_(style)
    {
        api_->pointer(&pointer_);
    }

    // Safe-area insets (notch, home indicator): anchor() keeps its margins from these edges.
    Ui& safe_area(float left, float top, float right, float bottom)
    {
        safe_[0] = left, safe_[1] = top, safe_[2] = right, safe_[3] = bottom;
        return *this;
    }

    const Style& style() const { return style_; }
    bool drawing() const { return mode_ == Mode::Draw; }
    Rect screen() const { return {0, 0, w_, h_}; }
    const GamicPointer& pointer() const { return pointer_; }
    bool hovered(Rect r) const { return r.contains(pointer_.position); }

    // A rect of `size` placed at an anchor of the screen with `margin` from the edges.
    Rect anchor(Anchor a, Vec2 size, Vec2 margin = {16, 16}) const
    {
        int col = static_cast<int>(a) % 3;
        int row = static_cast<int>(a) / 3;
        float x = col == 0   ? safe_[0] + margin.x
                  : col == 1 ? (w_ - size.x) * 0.5f
                             : w_ - safe_[2] - size.x - margin.x;
        float y = row == 0   ? safe_[1] + margin.y
                  : row == 1 ? (h_ - size.y) * 0.5f
                             : h_ - safe_[3] - size.y - margin.y;
        return {x, y, size.x, size.y};
    }

    Vec2 measure(const char* text, float scale = 0) const
    {
        const float s = scale > 0 ? scale : style_.text_scale;
        if (style_.font.id)
        {
            return api_->measure_text_font(style_.font, s * style_.font_px_per_scale, text);
        }
        return api_->measure_text(text, s);
    }

    // ---- widgets (no-ops for drawing in Input mode)
    void rect(Rect r, GamicColor c) const
    {
        if (drawing())
        {
            api_->draw_rect(r.pos(), r.size(), c, GamicTexture{0});
        }
    }
    void panel(Rect r) const
    {
        if (!drawing())
        {
            return;
        }
        float b = style_.border_width;
        rect(r, style_.panel);
        rect({r.x, r.y, r.w, b}, style_.border);
        rect({r.x, r.y + r.h - b, r.w, b}, style_.border);
        rect({r.x, r.y, b, r.h}, style_.border);
        rect({r.x + r.w - b, r.y, b, r.h}, style_.border);
    }
    void label(Vec2 pos, const char* text, float scale = 0, const GamicColor* color = nullptr) const
    {
        if (!drawing())
        {
            return;
        }
        const float s = scale > 0 ? scale : style_.text_scale;
        const GamicColor c = color ? *color : style_.text;
        if (style_.font.id)
        {
            api_->draw_text_font(style_.font, pos, s * style_.font_px_per_scale, c, text);
        }
        else
        {
            api_->draw_text(pos, s, c, text);
        }
    }
    // Text vertically centered in r, aligned horizontally.
    void label_in(Rect r, const char* text, Align align = Align::Left, float scale = 0,
                  const GamicColor* color = nullptr) const
    {
        Vec2 sz = measure(text, scale);
        float x = align == Align::Left     ? r.x
                  : align == Align::Center ? r.x + (r.w - sz.x) * 0.5f
                                           : r.x + r.w - sz.x;
        label({x, r.y + (r.h - sz.y) * 0.5f + 1}, text, scale, color);
    }
    void progress(Rect r, float t, const GamicColor* fill = nullptr) const
    {
        rect(r, style_.track);
        rect({r.x, r.y, r.w * clampf(t, 0.0f, 1.0f), r.h}, fill ? *fill : style_.accent);
    }
    // Returns true (Input mode only) on the tick the pointer is pressed inside r.
    bool button(Rect r, const char* text) const
    {
        bool over = hovered(r);
        if (drawing())
        {
            rect(r, over ? (pointer_.down ? style_.button_down : style_.button_hover) : style_.button);
            rect({r.x, r.y + r.h - 2, r.w, 2}, over ? style_.accent : style_.border);
            label_in(r, text, Align::Center);
            return false;
        }
        return over && pointer_.pressed;
    }

    // Simple vertical layout inside an area: `next(h)` returns the next row.
    struct Column
    {
        Rect area;
        float spacing;
        float y;
        Rect next(float height)
        {
            Rect r{area.x, y, area.w, height};
            y += height + spacing;
            return r;
        }
    };
    Column column(Rect area, float spacing = 6) const
    {
        Rect inner = area.inset(style_.padding);
        return {inner, spacing, inner.y};
    }

private:
    const GamicEngineAPI* api_;
    float w_;
    float h_;
    Mode mode_;
    Style style_;
    float safe_[4] = {};
    GamicPointer pointer_{};
};

} // namespace gamic::ui
