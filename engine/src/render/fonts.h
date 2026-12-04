// TrueType/OpenType text (FreeType). Glyphs are rasterized on demand into one shared atlas texture
// (only changed rectangles are uploaded) and drawn as screen-space quads.
//
// Text is positioned like draw_text: `pos` is the top-left of the first line; `px` is the font size
// in virtual pixels (the em height). Newlines start a new line.
#pragma once

#include <gamic/game_api.h>
#include <gamic/math.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

// FreeType's bitmap type, declared the way FreeType names it (its header is only needed in fonts.cpp).
struct FT_Bitmap_;            // NOLINT(readability-identifier-naming)
using FT_Bitmap = FT_Bitmap_; // NOLINT(readability-identifier-naming)

namespace gamic {

class Renderer;

class Fonts
{
public:
    Fonts();
    ~Fonts();
    // `atlas_texture` is a texture id reserved for the atlas (Assets::reserve_texture).
    void attach(Renderer* renderer, uint32_t atlas_texture);
    // Loads (once) a font file; returns its id (>= 1) or 0 with an error.
    uint32_t load(const std::string& full_path, std::string* error);
    // Queues text drawn with its first line's top-left at pos (virtual px), size_px tall (the em height).
    void draw(uint32_t font, Vec2 pos, float size_px, GamicColor color, const char* text);
    // The size text would take: its widest line and its total height.
    Vec2 measure(uint32_t font, float size_px, const char* text);
    bool valid(uint32_t font) const { return font >= 1 && font <= faces_.size(); }
    void flush(); // upload new glyphs (call before the frame is submitted)
    // Hard-edged glyphs (FreeType monochrome rendering): pixel fonts stay crisp ("pixel_text" in
    // display.json).
    void set_crisp(bool enabled) { crisp_ = enabled; }
    // A font for glyphs a text's own font lacks (Japanese, Korean): fallbacks are tried in the order added.
    void add_fallback(const std::string& full_path);

private:
    struct Glyph
    {
        float u0; // atlas uv rectangle
        float v0;
        float u1;
        float v1;
        float w; // bitmap size (px)
        float h;
        float left; // bearing (px)
        float top;
        float advance; // px
    };
    struct Face;
    // The glyph for a codepoint at a size, rasterized into the atlas on first use; null if the font lacks it
    // or the atlas is full.
    const Glyph* glyph(uint32_t font, uint32_t size_px, uint32_t codepoint);
    // Finds room for a width x height bitmap in the atlas (its top-left in left, top); false when full.
    bool reserve(int width, int height, int& left, int& top);
    void copy_bitmap(const FT_Bitmap& bitmap, int left, int top);
    // Walks the text's glyphs, calling emit(glyph, x, baseline) for each; returns the text's size.
    template <class Fn> Vec2 layout(uint32_t font, float size_px, const char* text, Fn&& emit);

    static constexpr int kAtlas = 2048;
    Renderer* renderer_ = nullptr;
    uint32_t atlas_texture_ = 0;
    void* library_ = nullptr; // FT_Library
    std::vector<std::unique_ptr<Face>> faces_;
    std::map<std::string, uint32_t> by_path_;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, Glyph> glyphs_; // (font, px, codepoint)
    std::vector<uint8_t> atlas_;                                       // RGBA, white + coverage alpha
    int shelf_x_ = 1; // where the next glyph goes in the current row
    int shelf_y_ = 1;
    int shelf_h_ = 0;       // the current row's height
    int dirty_x0_ = kAtlas; // the atlas rectangle changed since the last flush
    int dirty_y0_ = kAtlas;
    int dirty_x1_ = 0;
    int dirty_y1_ = 0;
    bool warned_full_ = false;
    bool crisp_ = false;
    std::vector<uint32_t> fallbacks_;
};

} // namespace gamic
