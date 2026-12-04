// TrueType text through FreeType: glyphs rasterized on demand into a shared atlas (see fonts.h).
#include "render/fonts.h"

#include "core/log.h"
#include "render/renderer.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>

namespace gamic {

struct Fonts::Face
{
    FT_Face face = nullptr;
    std::string path;
};

namespace {
// Decodes one UTF-8 code point (invalid bytes -> U+FFFD) and advances `s`.
uint32_t next_codepoint(const char*& cursor)
{
    const auto lead = static_cast<unsigned char>(*cursor++);
    if (lead < 0x80)
    {
        return lead;
    }
    int extra = 0; // continuation bytes the lead byte announces
    if (lead >= 0xF0)
    {
        extra = 3;
    }
    else if (lead >= 0xE0)
    {
        extra = 2;
    }
    else if (lead >= 0xC0)
    {
        extra = 1;
    }
    if (!extra)
    {
        return 0xFFFD;
    }
    uint32_t codepoint = lead & (0x3F >> extra);
    for (int i = 0; i < extra; ++i)
    {
        const auto byte = static_cast<unsigned char>(*cursor);
        if ((byte & 0xC0) != 0x80)
        {
            return 0xFFFD;
        }
        codepoint = (codepoint << 6) | (byte & 0x3F);
        ++cursor;
    }
    return codepoint;
}
} // namespace

Fonts::Fonts()
{
    FT_Library lib = nullptr;
    if (FT_Init_FreeType(&lib) == 0)
    {
        library_ = lib;
    }
    else
    {
        GAMIC_ERROR("fonts", "FreeType init failed; TrueType text disabled");
    }
    atlas_.assign(size_t(kAtlas) * kAtlas * 4, 0);
    for (size_t i = 0; i < atlas_.size(); i += 4)
    {
        atlas_[i] = atlas_[i + 1] = atlas_[i + 2] = 255;
    }
    // A solid texel at (0,0) is not needed: glyphs never sample outside their rects.
}

Fonts::~Fonts()
{
    for (auto& entry : faces_)
    {
        if (entry->face)
        {
            FT_Done_Face(entry->face);
        }
    }
    if (library_)
    {
        FT_Done_FreeType(static_cast<FT_Library>(library_));
    }
}

void Fonts::attach(Renderer* renderer, uint32_t atlas_texture)
{
    renderer_ = renderer;
    atlas_texture_ = atlas_texture;
    if (renderer_ && atlas_texture_)
    {
        renderer_->set_texture(atlas_texture_, atlas_.data(), kAtlas, kAtlas);
    }
}

uint32_t Fonts::load(const std::string& full_path, std::string* error)
{
    if (auto it = by_path_.find(full_path); it != by_path_.end())
    {
        return it->second;
    }
    if (!library_)
    {
        if (error)
        {
            *error = "FreeType unavailable";
        }
        return 0;
    }
    FT_Face face = nullptr;
    if (FT_New_Face(static_cast<FT_Library>(library_), full_path.c_str(), 0, &face) != 0)
    {
        if (error)
        {
            *error =
                "cannot load font \"" + full_path + "\" (TTF/OTF; convert WOFF with tools/woff_to_ttf.py)";
        }
        return 0;
    }
    auto loaded = std::make_unique<Face>();
    loaded->face = face;
    loaded->path = full_path;
    faces_.push_back(std::move(loaded));
    const auto id = static_cast<uint32_t>(faces_.size());
    by_path_[full_path] = id;
    GAMIC_INFO("fonts", "font %u: %s (%s %s)", id, full_path.c_str(),
               face->family_name ? face->family_name : "?", face->style_name ? face->style_name : "");
    return id;
}

void Fonts::add_fallback(const std::string& full_path)
{
    std::string error;
    const uint32_t fallback = load(full_path, &error);
    if (fallback)
    {
        fallbacks_.push_back(fallback);
    }
    else
    {
        GAMIC_WARN("fonts", "fallback font: %s", error.c_str());
    }
}

const Fonts::Glyph* Fonts::glyph(uint32_t font, uint32_t size_px, uint32_t codepoint)
{
    const auto key = std::make_tuple(font, size_px, codepoint);
    if (auto it = glyphs_.find(key); it != glyphs_.end())
    {
        return &it->second;
    }
    FT_Face face = faces_[font - 1]->face;
    FT_Set_Pixel_Sizes(face, 0, size_px);
    if (FT_Load_Char(face, codepoint, crisp_ ? FT_LOAD_RENDER | FT_LOAD_TARGET_MONO : FT_LOAD_RENDER) != 0)
    {
        return nullptr;
    }
    const FT_GlyphSlot slot = face->glyph;
    const int width = static_cast<int>(slot->bitmap.width);
    const int height = static_cast<int>(slot->bitmap.rows);
    int left = 0;
    int top = 0;
    if (!reserve(width, height, left, top))
    {
        return nullptr;
    }
    copy_bitmap(slot->bitmap, left, top);
    const float inv = 1.0f / kAtlas;
    Glyph entry{static_cast<float>(left) * inv,
                static_cast<float>(top) * inv,
                static_cast<float>(left + width) * inv,
                static_cast<float>(top + height) * inv,
                static_cast<float>(width),
                static_cast<float>(height),
                static_cast<float>(slot->bitmap_left),
                static_cast<float>(slot->bitmap_top),
                static_cast<float>(slot->advance.x) / 64.0f};
    return &glyphs_.emplace(key, entry).first->second;
}

bool Fonts::reserve(int width, int height, int& left, int& top)
{
    // shelf packing: glyphs fill a row left to right; a new row starts below the tallest one so far
    if (shelf_x_ + width + 1 > kAtlas)
    {
        shelf_x_ = 1;
        shelf_y_ += shelf_h_ + 1;
        shelf_h_ = 0;
    }
    if (shelf_y_ + height + 1 > kAtlas)
    {
        if (!warned_full_)
        {
            GAMIC_WARN("fonts", "glyph atlas full (%dx%d); new glyphs are dropped", kAtlas, kAtlas);
        }
        warned_full_ = true;
        return false;
    }
    left = shelf_x_;
    top = shelf_y_;
    shelf_x_ += width + 1;
    shelf_h_ = std::max(shelf_h_, height);
    dirty_x0_ = std::min(dirty_x0_, left);
    dirty_y0_ = std::min(dirty_y0_, top);
    dirty_x1_ = std::max(dirty_x1_, left + width);
    dirty_y1_ = std::max(dirty_y1_, top + height);
    return true;
}

void Fonts::copy_bitmap(const FT_Bitmap& bitmap, int left, int top)
{
    const bool mono = bitmap.pixel_mode == FT_PIXEL_MODE_MONO; // one bit per pixel, most significant first
    for (int y = 0; y < static_cast<int>(bitmap.rows); ++y)
    {
        for (int x = 0; x < static_cast<int>(bitmap.width); ++x)
        {
            uint8_t coverage = 0;
            if (mono)
            {
                coverage = (bitmap.buffer[y * bitmap.pitch + x / 8] >> (7 - x % 8)) & 1 ? 255 : 0;
            }
            else
            {
                coverage = bitmap.buffer[y * bitmap.pitch + x];
            }
            atlas_[(size_t(top + y) * kAtlas + size_t(left + x)) * 4 + 3] = coverage;
        }
    }
}

template <class Fn> Vec2 Fonts::layout(uint32_t font, float size_px, const char* text, Fn&& emit)
{
    if (!valid(font) || !text || size_px <= 0)
    {
        return {0, 0};
    }
    const auto ipx = static_cast<uint32_t>(std::lround(size_px));
    FT_Face face = faces_[font - 1]->face;
    FT_Set_Pixel_Sizes(face, 0, ipx);
    const float ascender = static_cast<float>(face->size->metrics.ascender) / 64.0f;
    const float line_h = static_cast<float>(face->size->metrics.height) / 64.0f;
    float x = 0;
    float width = 0;
    float y = ascender;
    uint32_t prev = 0;
    for (const char* s = text; *s;)
    {
        const uint32_t codepoint = next_codepoint(s);
        if (codepoint == '\n')
        {
            width = std::max(width, x);
            x = 0;
            y += line_h;
            prev = 0;
            continue;
        }
        FT_UInt index = FT_Get_Char_Index(face, codepoint);
        uint32_t from = font;
        if (index == 0 &&
            codepoint > 0x7F) // not in this font: the first fallback that has it (no kerning across fonts)
        {
            for (uint32_t fallback : fallbacks_)
            {
                if (valid(fallback) && FT_Get_Char_Index(faces_[fallback - 1]->face, codepoint) != 0)
                {
                    from = fallback;
                    break;
                }
            }
        }
        if (from == font && prev && FT_HAS_KERNING(face))
        {
            FT_Vector kerning;
            if (FT_Get_Kerning(face, prev, index, FT_KERNING_DEFAULT, &kerning) == 0)
            {
                x += static_cast<float>(kerning.x) / 64.0f;
            }
        }
        prev = from == font ? index : 0;
        const Glyph* g = glyph(from, ipx, codepoint);
        if (!g)
        {
            continue;
        }
        emit(*g, x, y);
        x += g->advance;
    }
    width = std::max(width, x);
    return {width, y - ascender + line_h};
}

void Fonts::draw(uint32_t font, Vec2 pos, float size_px, GamicColor color, const char* text)
{
    if (!renderer_ || !atlas_texture_)
    {
        return;
    }
    layout(font, size_px, text, [&](const Glyph& g, float x, float baseline)
    {
        if (g.w <= 0 || g.h <= 0)
        {
            return;
        }
        const float left = std::round(pos.x + x + g.left);
        const float top = std::round(pos.y + baseline - g.top);
        const Vec2 corners[4] = {{left, top}, {left + g.w, top}, {left + g.w, top + g.h}, {left, top + g.h}};
        const Vec2 uv[4] = {{g.u0, g.v0}, {g.u1, g.v0}, {g.u1, g.v1}, {g.u0, g.v1}};
        renderer_->draw_screen_quad(corners, uv, color, atlas_texture_, BlendMode::Alpha);
    });
}

Vec2 Fonts::measure(uint32_t font, float size_px, const char* text)
{
    return layout(font, size_px, text, [](const Glyph&, float, float) {});
}

void Fonts::flush()
{
    if (!renderer_ || !atlas_texture_ || dirty_x1_ <= dirty_x0_ || dirty_y1_ <= dirty_y0_)
    {
        return;
    }
    renderer_->update_texture(
        atlas_texture_, dirty_x0_, dirty_y0_, dirty_x1_ - dirty_x0_, dirty_y1_ - dirty_y0_,
        atlas_.data() + (size_t(dirty_y0_) * kAtlas + size_t(dirty_x0_)) * 4, kAtlas * 4);
    dirty_x0_ = dirty_y0_ = kAtlas;
    dirty_x1_ = dirty_y1_ = 0;
}

} // namespace gamic
