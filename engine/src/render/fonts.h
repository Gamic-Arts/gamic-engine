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
    void draw(uint32_t font, Vec2 pos, float px, GamicColor color, const char* text);
    Vec2 measure(uint32_t font, float px, const char* text);
    bool valid(uint32_t font) const { return font >= 1 && font <= faces_.size(); }
    void flush(); // upload new glyphs (call before the frame is submitted)
    // Hard-edged glyphs (FreeType monochrome rendering): pixel fonts stay crisp ("pixel_text" in
    // display.json).
    void set_crisp(bool on) { crisp_ = on; }
    // A font for glyphs a text's own font lacks (Japanese, Korean): tried in the order added
    void add_fallback(const std::string& full_path);

  private:
    struct Glyph
    {
        float u0, v0, u1, v1; // atlas uv
        float w, h;           // bitmap size (px)
        float left, top;      // bearing (px)
        float advance;        // px
    };
    struct Face;
    const Glyph* glyph(uint32_t font, uint32_t px, uint32_t codepoint);
    template <class Fn> Vec2 layout(uint32_t font, float px, const char* text, Fn&& emit);

    static constexpr int kAtlas = 2048;
    Renderer* renderer_ = nullptr;
    uint32_t atlas_texture_ = 0;
    void* library_ = nullptr; // FT_Library
    std::vector<std::unique_ptr<Face>> faces_;
    std::map<std::string, uint32_t> by_path_;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, Glyph> glyphs_; // (font, px, codepoint)
    std::vector<uint8_t> atlas_;                                       // RGBA, white + coverage alpha
    int shelf_x_ = 1, shelf_y_ = 1, shelf_h_ = 0;
    int dirty_x0_ = kAtlas, dirty_y0_ = kAtlas, dirty_x1_ = 0, dirty_y1_ = 0;
    bool warned_full_ = false;
    bool crisp_ = false;
    std::vector<uint32_t> fallbacks_;
};

} // namespace gamic
