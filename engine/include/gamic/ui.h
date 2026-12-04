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

// A rectangle in virtual px: top-left corner (x, y), width w, height h.
struct Rect
{
    float x = 0;
    float y = 0;
    float w = 0;
    float h = 0;
    // Whether a point is inside (the right and bottom edges are outside).
    bool contains(Vec2 point) const
    {
        return point.x >= x && point.y >= y && point.x < x + w && point.y < y + h;
    }
    Vec2 pos() const { return {x, y}; }
    Vec2 size() const { return {w, h}; }
    Vec2 center() const { return {x + w * 0.5f, y + h * 0.5f}; }
    // The rect shrunk by `margin` on every side (never below zero size).
    Rect inset(float margin) const
    {
        return {x + margin, y + margin, std::max(0.0f, w - 2 * margin), std::max(0.0f, h - 2 * margin)};
    }
};

// A point of the screen to place a rect at (anchor()).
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

// Horizontal text alignment in a rect (label_in()).
enum class Align
{
    Left,
    Center,
    Right
};

// Colors and sizes of the widgets.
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
    // Input (in update): widgets report clicks and draw nothing. Draw (in render): they draw and report none.
    enum class Mode
    {
        Input,
        Draw
    };

    // A UI over a screen of width x height virtual px (the tick's or the frame's).
    Ui(const GamicEngineAPI* api, int32_t width, int32_t height, Mode mode, Style style = {})
        : api_(api), width_(static_cast<float>(width)), height_(static_cast<float>(height)), mode_(mode),
          style_(style)
    {
        api_->pointer(&pointer_);
    }

    // Safe-area insets (notch, home indicator): anchor() keeps its margins from these edges.
    Ui& safe_area(float left, float top, float right, float bottom)
    {
        safe_[0] = left;
        safe_[1] = top;
        safe_[2] = right;
        safe_[3] = bottom;
        return *this;
    }

    const Style& style() const { return style_; }
    bool drawing() const { return mode_ == Mode::Draw; }
    Rect screen() const { return {0, 0, width_, height_}; }
    const GamicPointer& pointer() const { return pointer_; }
    // Whether the pointer is over the rect.
    bool hovered(Rect area) const { return area.contains(pointer_.position); }

    // A rect of `size` placed at an anchor of the screen with `margin` from the edges.
    Rect anchor(Anchor anchor_point, Vec2 size, Vec2 margin = {16, 16}) const
    {
        const int col = static_cast<int>(anchor_point) % 3;
        const int row = static_cast<int>(anchor_point) / 3;
        const float x =
            place(col, safe_[0] + margin.x, (width_ - size.x) * 0.5f, width_ - safe_[2] - size.x - margin.x);
        const float y = place(row, safe_[1] + margin.y, (height_ - size.y) * 0.5f,
                              height_ - safe_[3] - size.y - margin.y);
        return {x, y, size.x, size.y};
    }

    // The size of text at a scale (0: the style's).
    Vec2 measure(const char* text, float scale = 0) const
    {
        const float text_scale = scale > 0 ? scale : style_.text_scale;
        if (style_.font.id)
        {
            return api_->measure_text_font(style_.font, text_scale * style_.font_px_per_scale, text);
        }
        return api_->measure_text(text, text_scale);
    }

    // ---- widgets (no-ops for drawing in Input mode)
    // A filled rect.
    void rect(Rect area, GamicColor color) const
    {
        if (drawing())
        {
            api_->draw_rect(area.pos(), area.size(), color, GamicTexture{0});
        }
    }
    // A panel: the style's background with a border.
    void panel(Rect area) const
    {
        if (!drawing())
        {
            return;
        }
        const float border = style_.border_width;
        rect(area, style_.panel);
        rect({area.x, area.y, area.w, border}, style_.border);
        rect({area.x, area.y + area.h - border, area.w, border}, style_.border);
        rect({area.x, area.y, border, area.h}, style_.border);
        rect({area.x + area.w - border, area.y, border, area.h}, style_.border);
    }
    // Text with its top-left at pos (scale 0: the style's; color nullptr: the style's text color).
    void label(Vec2 pos, const char* text, float scale = 0, const GamicColor* color = nullptr) const
    {
        if (!drawing())
        {
            return;
        }
        const float text_scale = scale > 0 ? scale : style_.text_scale;
        const GamicColor text_color = color ? *color : style_.text;
        if (style_.font.id)
        {
            api_->draw_text_font(style_.font, pos, text_scale * style_.font_px_per_scale, text_color, text);
        }
        else
        {
            api_->draw_text(pos, text_scale, text_color, text);
        }
    }
    // Text vertically centered in the rect, aligned horizontally.
    void label_in(Rect area, const char* text, Align align = Align::Left, float scale = 0,
                  const GamicColor* color = nullptr) const
    {
        const Vec2 size = measure(text, scale);
        const float x = place(static_cast<int>(align), area.x, area.x + (area.w - size.x) * 0.5f,
                              area.x + area.w - size.x);
        label({x, area.y + (area.h - size.y) * 0.5f + 1}, text, scale, color);
    }
    // A bar filled a fraction t (0..1) of the way (fill nullptr: the style's accent).
    void progress(Rect area, float t, const GamicColor* fill = nullptr) const
    {
        rect(area, style_.track);
        rect({area.x, area.y, area.w * clampf(t, 0.0f, 1.0f), area.h}, fill ? *fill : style_.accent);
    }
    // Returns true (Input mode only) on the tick the pointer is pressed inside the rect.
    bool button(Rect area, const char* text) const
    {
        const bool over = hovered(area);
        if (drawing())
        {
            GamicColor background = style_.button;
            if (over)
            {
                background = pointer_.down ? style_.button_down : style_.button_hover;
            }
            rect(area, background);
            rect({area.x, area.y + area.h - 2, area.w, 2}, over ? style_.accent : style_.border);
            label_in(area, text, Align::Center);
            return false;
        }
        return over && pointer_.pressed;
    }

    // Simple vertical layout inside an area: `next(height)` returns the next row.
    struct Column
    {
        Rect area;
        float spacing;
        float y;
        Rect next(float height)
        {
            const Rect row{area.x, y, area.w, height};
            y += height + spacing;
            return row;
        }
    };
    // A column inside the area, inset by the style's padding.
    Column column(Rect area, float spacing = 6) const
    {
        const Rect inner = area.inset(style_.padding);
        return {inner, spacing, inner.y};
    }

private:
    // One of three positions by index: 0 start, 1 middle, 2 end (columns, rows, alignments).
    static float place(int index, float start, float middle, float end)
    {
        if (index == 0)
        {
            return start;
        }
        return index == 1 ? middle : end;
    }

    const GamicEngineAPI* api_;
    float width_;
    float height_;
    Mode mode_;
    Style style_;
    float safe_[4] = {};
    GamicPointer pointer_{};
};

} // namespace gamic::ui
