// gamic_view.h — part of gamic.h (include that): View, what render receives. It reads the world and draws
// the HUD, screen quads, text and debug lines; it cannot change components.
#pragma once

#include <gamic/gamic_world.h>
#include <gamic/ui.h>

#include <initializer_list>
#include <optional>
#include <span>

namespace gamic {

// Passed to render: read the world, draw HUD and debug lines. Cannot change components.
class View : public detail::WorldAccess<false>
{
public:
    View(const GamicEngineAPI* api, const GamicRenderInfo* info)
        : WorldAccess(api), alpha(info->alpha), width(info->width), height(info->height),
          safe{info->safe_left, info->safe_top, info->safe_right, info->safe_bottom}, dt(info->dt),
          tick(info->tick)
    {}

    float alpha;   // interpolation factor between the last two ticks
    int32_t width; // virtual resolution (UI space)
    int32_t height;
    Insets safe;   // see Game::safe
    double dt;     // fixed timestep, seconds
    uint64_t tick; // ticks simulated so far

    // Song position matching what this frame shows (interpolated like transforms).
    double music_time() const
    {
        const double song_time = api_->music_time();
        return api_->music_playing() ? song_time - (1.0 - alpha) * dt : song_time;
    }
    // A world point on screen (virtual px) with this frame's camera; nullopt behind the camera.
    std::optional<Vec2> world_to_screen(Vec3 point) const
    {
        GamicVec2 screen;
        if (!api_->world_to_screen({point.x, point.y, point.z}, &screen))
        {
            return std::nullopt;
        }
        return Vec2{screen.x, screen.y};
    }
    // Border box {x, y, w, h} (virtual px) of a visible UI document element, to draw aligned with it.
    std::optional<ui::Rect> ui_rect(const char* id) const
    {
        float box[4];
        if (!api_->ui_element_rect(id, box))
        {
            return std::nullopt;
        }
        return ui::Rect{box[0], box[1], box[2], box[3]};
    }
    // Read-only blob access (see Game::blob); empty if missing.
    template <class T> std::span<const T> blob(const char* name) const
    {
        uint64_t bytes = 0;
        const void* data = api_->blob_get(name, &bytes);
        if (!data)
        {
            return {};
        }
        return {static_cast<const T*>(data), static_cast<size_t>(bytes / sizeof(T))};
    }

    // The background color behind the scene.
    void clear(GamicColor color) const { api_->set_clear_color(color); }
    // Seconds this frame shows (interpolated sim time; same clock as materials' time()).
    double time() const { return (static_cast<double>(tick) - (1.0 - alpha)) * dt; }
    // Shader globals for all materials this frame: globals[i] (vec4) in WGSL. Up to 16 vec4.
    void globals(std::initializer_list<GamicColor> vec4s) const
    {
        float values[64] = {};
        uint32_t count = 0;
        for (const GamicColor& vec4 : vec4s)
        {
            if (count < 64)
            {
                values[count++] = vec4.r;
                values[count++] = vec4.g;
                values[count++] = vec4.b;
                values[count++] = vec4.a;
            }
        }
        api_->set_shader_globals(values, count);
    }
    // Screen-space quad: corners clockwise from top-left (virtual px). additive = glow.
    // nearest: sample the texture without smoothing (pixel art scaled up stays hard-edged).
    void quad(const Vec2 (&corners)[4], GamicColor color, bool additive = false, GamicTexture tex = {0},
              bool nearest = false) const
    {
        const GamicVec2 points[4] = {corners[0], corners[1], corners[2], corners[3]};
        api_->draw_quad(points, nullptr, color, tex, quad_flags(additive, nearest));
    }
    // Lit 2D (game_api.h lit_begin): quads drawn between lit_begin and lit_end are lit together; the HUD
    // goes after lit_end.
    void lit_begin() const { api_->lit_begin(); }
    // The layer of the next lit quads: plane (0 = play plane, 1 = farthest), how lit (1 = lit, 0 = as is),
    // depth in the play plane (0 = nearest; nearer surfaces shadow farther ones) and wind sway, px.
    void lit_layer(float plane, float lit = 1, float depth = 0.5f, float sway = 0) const
    {
        api_->lit_layer(plane, lit, depth, sway);
    }
    // Ends the lit quads and lights them with `light`.
    void lit_end(const GamicLight2D& light) const { api_->lit_end(&light); }
    // Text with the built-in debug font; pos: top-left in virtual px.
    void text(Vec2 pos, const char* str, float scale = 1.5f, GamicColor color = kWhite) const
    {
        api_->draw_text(pos, scale, color, str);
    }
    // A filled rectangle; pos: top-left in virtual px.
    void rect(Vec2 pos, Vec2 size, GamicColor color) const
    {
        api_->draw_rect(pos, size, color, GamicTexture{0});
    }
    // A texture (or the uv_min..uv_max part of it: a sprite-sheet frame) as a screen rectangle, tinted by
    // `color` (multiplied); additive adds it onto what is below (glows).
    void image(GamicTexture tex, Vec2 pos, Vec2 size, Vec2 uv_min = {0, 0}, Vec2 uv_max = {1, 1},
               GamicColor color = kWhite, bool additive = false, bool nearest = false) const
    {
        const GamicVec2 points[4] = {pos, {pos.x + size.x, pos.y}, pos + size, {pos.x, pos.y + size.y}};
        const GamicVec2 uv[4] = {uv_min, {uv_max.x, uv_min.y}, uv_max, {uv_min.x, uv_max.y}};
        api_->draw_quad(points, uv, color, tex, quad_flags(additive, nearest));
    }
    // A texture by path (cached after the first load).
    GamicTexture texture(const char* path) const { return api_->load_texture(path); }
    // A texture's size in pixels; {0, 0} if unknown.
    Vec2 texture_size(GamicTexture tex) const { return api_->texture_size(tex); }
    // A TrueType font, fonts/*.ttf|otf (cached).
    GamicFont font(const char* path) const { return api_->load_font(path); }
    // TrueType text: size_px = size in virtual pixels, pos = top-left of the first line.
    void text(GamicFont font, Vec2 pos, const char* str, float size_px, GamicColor color = kWhite) const
    {
        api_->draw_text_font(font, pos, size_px, color, str);
    }
    // The size TrueType text would cover.
    Vec2 measure(GamicFont font, const char* str, float size_px) const
    {
        return api_->measure_text_font(font, size_px, str);
    }
    // A debug line in world space (depth tested; this frame only).
    void line(Vec3 a, Vec3 b, GamicColor color) const { api_->debug_line(a, b, color); }

    // UI in draw mode: the same layout function as in update, now drawing.
    ui::Ui ui(ui::Style style = {}) const
    {
        return ui::Ui{api_, width, height, ui::Ui::Mode::Draw, style}.safe_area(safe.left, safe.top,
                                                                                safe.right, safe.bottom);
    }

private:
    static uint32_t quad_flags(bool additive, bool nearest)
    {
        return (additive ? GAMIC_QUAD_ADDITIVE : 0u) | (nearest ? GAMIC_QUAD_NEAREST : 0u);
    }
};

} // namespace gamic
