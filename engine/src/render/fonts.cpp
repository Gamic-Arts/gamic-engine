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
uint32_t next_codepoint(const char*& s)
{
    const auto c = static_cast<unsigned char>(*s++);
    if (c < 0x80)
    {
        return c;
    }
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (!extra)
    {
        return 0xFFFD;
    }
    uint32_t cp = c & (0x3F >> extra);
    for (int i = 0; i < extra; ++i)
    {
        const auto d = static_cast<unsigned char>(*s);
        if ((d & 0xC0) != 0x80)
        {
            return 0xFFFD;
        }
        cp = (cp << 6) | (d & 0x3F);
        ++s;
    }
    return cp;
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
    for (auto& f : faces_)
    {
        if (f->face)
        {
            FT_Done_Face(f->face);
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
    auto f = std::make_unique<Face>();
    f->face = face;
    f->path = full_path;
    faces_.push_back(std::move(f));
    const auto id = static_cast<uint32_t>(faces_.size());
    by_path_[full_path] = id;
    GAMIC_INFO("fonts", "font %u: %s (%s %s)", id, full_path.c_str(),
               face->family_name ? face->family_name : "?", face->style_name ? face->style_name : "");
    return id;
}

void Fonts::add_fallback(const std::string& full_path)
{
    std::string error;
    const uint32_t f = load(full_path, &error);
    if (f)
    {
        fallbacks_.push_back(f);
    }
    else
    {
        GAMIC_WARN("fonts", "fallback font: %s", error.c_str());
    }
}

const Fonts::Glyph* Fonts::glyph(uint32_t font, uint32_t px, uint32_t codepoint)
{
    const auto key = std::make_tuple(font, px, codepoint);
    if (auto it = glyphs_.find(key); it != glyphs_.end())
    {
        return &it->second;
    }
    FT_Face face = faces_[font - 1]->face;
    FT_Set_Pixel_Sizes(face, 0, px);
    if (FT_Load_Char(face, codepoint, crisp_ ? FT_LOAD_RENDER | FT_LOAD_TARGET_MONO : FT_LOAD_RENDER) != 0)
    {
        return nullptr;
    }
    const FT_GlyphSlot g = face->glyph;
    const int w = static_cast<int>(g->bitmap.width), h = static_cast<int>(g->bitmap.rows);
    if (shelf_x_ + w + 1 > kAtlas)
    {
        shelf_x_ = 1, shelf_y_ += shelf_h_ + 1, shelf_h_ = 0;
    }
    if (shelf_y_ + h + 1 > kAtlas)
    {
        if (!warned_full_)
        {
            GAMIC_WARN("fonts", "glyph atlas full (%dx%d); new glyphs are dropped", kAtlas, kAtlas);
        }
        warned_full_ = true;
        return nullptr;
    }
    const int x0 = shelf_x_, y0 = shelf_y_;
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            atlas_[(size_t(y0 + y) * kAtlas + size_t(x0 + x)) * 4 + 3] =
                g->bitmap.pixel_mode == FT_PIXEL_MODE_MONO
                    ? ((g->bitmap.buffer[y * g->bitmap.pitch + x / 8] >> (7 - x % 8)) & 1 ? 255 : 0)
                    : g->bitmap.buffer[y * g->bitmap.pitch + x];
        }
    }
    shelf_x_ += w + 1;
    shelf_h_ = std::max(shelf_h_, h);
    dirty_x0_ = std::min(dirty_x0_, x0), dirty_y0_ = std::min(dirty_y0_, y0);
    dirty_x1_ = std::max(dirty_x1_, x0 + w), dirty_y1_ = std::max(dirty_y1_, y0 + h);
    const float inv = 1.0f / kAtlas;
    Glyph gl{static_cast<float>(x0) * inv,
             static_cast<float>(y0) * inv,
             static_cast<float>(x0 + w) * inv,
             static_cast<float>(y0 + h) * inv,
             static_cast<float>(w),
             static_cast<float>(h),
             static_cast<float>(g->bitmap_left),
             static_cast<float>(g->bitmap_top),
             static_cast<float>(g->advance.x) / 64.0f};
    return &glyphs_.emplace(key, gl).first->second;
}

template <class Fn> Vec2 Fonts::layout(uint32_t font, float px, const char* text, Fn&& emit)
{
    if (!valid(font) || !text || px <= 0)
    {
        return {0, 0};
    }
    const auto ipx = static_cast<uint32_t>(std::lround(px));
    FT_Face face = faces_[font - 1]->face;
    FT_Set_Pixel_Sizes(face, 0, ipx);
    const float ascender = static_cast<float>(face->size->metrics.ascender) / 64.0f;
    const float line_h = static_cast<float>(face->size->metrics.height) / 64.0f;
    float x = 0, width = 0, y = ascender;
    uint32_t prev = 0;
    for (const char* s = text; *s;)
    {
        const uint32_t cp = next_codepoint(s);
        if (cp == '\n')
        {
            width = std::max(width, x), x = 0, y += line_h, prev = 0;
            continue;
        }
        FT_UInt index = FT_Get_Char_Index(face, cp);
        uint32_t from = font;
        if (index == 0 &&
            cp > 0x7F) // not in this font: the first fallback that has it (no kerning across fonts)
        {
            for (uint32_t f : fallbacks_)
            {
                if (valid(f) && FT_Get_Char_Index(faces_[f - 1]->face, cp) != 0)
                {
                    from = f;
                    break;
                }
            }
        }
        if (from == font && prev && FT_HAS_KERNING(face))
        {
            FT_Vector k;
            if (FT_Get_Kerning(face, prev, index, FT_KERNING_DEFAULT, &k) == 0)
            {
                x += static_cast<float>(k.x) / 64.0f;
            }
        }
        prev = from == font ? index : 0;
        const Glyph* g = glyph(from, ipx, cp);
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

void Fonts::draw(uint32_t font, Vec2 pos, float px, GamicColor color, const char* text)
{
    if (!renderer_ || !atlas_texture_)
    {
        return;
    }
    layout(font, px, text, [&](const Glyph& g, float x, float baseline)
    {
        if (g.w <= 0 || g.h <= 0)
        {
            return;
        }
        const float gx = std::round(pos.x + x + g.left), gy = std::round(pos.y + baseline - g.top);
        const Vec2 p[4] = {{gx, gy}, {gx + g.w, gy}, {gx + g.w, gy + g.h}, {gx, gy + g.h}};
        const Vec2 uv[4] = {{g.u0, g.v0}, {g.u1, g.v0}, {g.u1, g.v1}, {g.u0, g.v1}};
        renderer_->draw_screen_quad(p, uv, color, atlas_texture_, BlendMode::Alpha);
    });
}

Vec2 Fonts::measure(uint32_t font, float px, const char* text)
{
    return layout(font, px, text, [](const Glyph&, float, float) {});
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
