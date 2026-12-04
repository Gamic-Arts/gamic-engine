// RmlUi's render and system interfaces on the engine, and font naming: see ui_bridges.h.
#include "ui/ui_bridges.h"

#include "assets/assets.h"
#include "core/i18n.h"
#include "core/log.h"
#include "render/renderer.h"

#include <stb_image.h>

#include <cstring>

namespace gamic {
namespace {

constexpr uint32_t kOs2Tag = 0x4f532f32;  // 'OS/2': weight and style
constexpr uint32_t kNameTag = 0x6e616d65; // 'name': the family names
constexpr uint16_t kFamilyName = 1;
constexpr uint16_t kTypographicFamilyName = 16; // the family without the weight, when the file has it

// Big-endian reads (font tables), 0 past the end.
uint16_t read_u16(const std::vector<uint8_t>& font, size_t offset)
{
    return offset + 2 <= font.size() ? static_cast<uint16_t>(font[offset] << 8 | font[offset + 1]) : 0;
}

uint32_t read_u32(const std::vector<uint8_t>& font, size_t offset)
{
    return offset + 4 <= font.size() ? static_cast<uint32_t>(read_u16(font, offset)) << 16 | read_u16(font, offset + 2)
                                     : 0;
}

// The 'name' table's strings by name id (0..16); Unicode and Windows ones are UTF-16BE, of which this keeps
// the low bytes (font names are ASCII).
void read_names(const std::vector<uint8_t>& font, size_t table, std::string (&names)[17])
{
    const uint16_t count = read_u16(font, table + 2);
    const uint16_t strings = read_u16(font, table + 4);
    for (uint16_t record = 0; record < count; ++record)
    {
        const size_t entry = table + 6 + size_t(record) * 12;
        const uint16_t platform = read_u16(font, entry);
        const uint16_t name_id = read_u16(font, entry + 6);
        const uint16_t length = read_u16(font, entry + 8);
        const uint16_t offset = read_u16(font, entry + 10);
        if (name_id > 16 || !names[name_id].empty())
        {
            continue;
        }
        const bool utf16 = platform == 0 || platform == 3;
        const size_t base = table + strings + offset;
        std::string name;
        for (size_t i = 0; base + i < font.size() && i < length; i += utf16 ? 2 : 1)
        {
            name += static_cast<char>(utf16 ? font[base + i + 1] : font[base + i]);
        }
        names[name_id] = name;
    }
}

// "Orbitron Black" -> "Orbitron": files whose family name includes the weight join their typeface.
void strip_weight(std::string& family)
{
    for (const char* weight : {" ExtraLight", " UltraLight", " SemiBold", " DemiBold", " ExtraBold", " UltraBold",
                               " Thin", " Light", " Regular", " Medium", " Bold", " Black", " Heavy"})
    {
        const size_t length = std::strlen(weight);
        if (family.size() > length && family.compare(family.size() - length, length, weight) == 0)
        {
            family.resize(family.size() - length);
        }
    }
}

} // namespace

FontInfo font_info(const std::vector<uint8_t>& font)
{
    FontInfo info;
    std::string names[17];
    const uint16_t tables = read_u16(font, 4);
    for (uint16_t table = 0; table < tables; ++table)
    {
        const size_t record = 12 + size_t(table) * 16;
        const uint32_t tag = read_u32(font, record);
        const uint32_t offset = read_u32(font, record + 8);
        if (tag == kOs2Tag)
        {
            info.weight = read_u16(font, offset + 4);
            info.italic = (read_u16(font, offset + 62) & 1) != 0;
        }
        else if (tag == kNameTag)
        {
            read_names(font, offset, names);
        }
    }
    info.family = !names[kTypographicFamilyName].empty() ? names[kTypographicFamilyName] : names[kFamilyName];
    strip_weight(info.family);
    if (info.weight < 100 || info.weight > 1000)
    {
        info.weight = 400;
    }
    return info;
}

Rml::CompiledGeometryHandle RenderBridge::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                          Rml::Span<const int> indices)
{
    static_assert(sizeof(Rml::Vertex) == sizeof(UiVertex));
    const uint32_t handle = renderer->ui_create_geometry(reinterpret_cast<const UiVertex*>(vertices.data()),
                                                         static_cast<uint32_t>(vertices.size()), indices.data(),
                                                         static_cast<uint32_t>(indices.size()));
    // No GPU (--no-gpu) or empty geometry: hand RmlUi a non-zero handle that draws nothing.
    return handle ? handle : kNoGeometry;
}

void RenderBridge::RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                                  Rml::TextureHandle texture)
{
    if (geometry == kNoGeometry)
    {
        return;
    }
    renderer->ui_draw(static_cast<uint32_t>(geometry), {translation.x, translation.y},
                      static_cast<uint32_t>(texture), has_transform_ ? &transform_ : nullptr,
                      scissor_ ? region_ : nullptr);
}

void RenderBridge::ReleaseGeometry(Rml::CompiledGeometryHandle geometry)
{
    if (geometry != kNoGeometry)
    {
        renderer->ui_release_geometry(static_cast<uint32_t>(geometry));
    }
}

Rml::TextureHandle RenderBridge::LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source)
{
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(source.c_str(), &width, &height, &channels, 4);
    if (!pixels)
    {
        Rml::Log::Message(Rml::Log::LT_WARNING, "cannot load image %s", source.c_str());
        return 0;
    }
    for (int pixel = 0; pixel < width * height; ++pixel)
    {
        // RmlUi expects premultiplied alpha
        const int alpha = pixels[pixel * 4 + 3];
        for (int channel = 0; channel < 3; ++channel)
        {
            pixels[pixel * 4 + channel] = static_cast<stbi_uc>(pixels[pixel * 4 + channel] * alpha / 255);
        }
    }
    dimensions = {width, height};
    const Rml::TextureHandle id = make_texture(pixels, width, height);
    stbi_image_free(pixels);
    return id;
}

Rml::TextureHandle RenderBridge::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i dimensions)
{
    return make_texture(source.data(), dimensions.x, dimensions.y);
}

void RenderBridge::ReleaseTexture(Rml::TextureHandle texture)
{
    renderer->release_texture(static_cast<uint32_t>(texture));
}

void RenderBridge::SetScissorRegion(Rml::Rectanglei region)
{
    region_[0] = region.Left();
    region_[1] = region.Top();
    region_[2] = region.Width();
    region_[3] = region.Height();
}

void RenderBridge::SetTransform(const Rml::Matrix4f* transform)
{
    has_transform_ = transform != nullptr;
    if (transform)
    {
        std::memcpy(transform_.m, transform->data(), sizeof(transform_.m));
    }
}

Rml::TextureHandle RenderBridge::make_texture(const uint8_t* rgba, int width, int height)
{
    const uint32_t id = assets->reserve_texture("internal:ui-texture-" + std::to_string(next_texture_++));
    renderer->set_texture(id, rgba, width, height);
    return id;
}

int SystemBridge::TranslateString(Rml::String& translated, const Rml::String& input)
{
    if (i18n && i18n->translate(input, translated))
    {
        return 1;
    }
    translated = input;
    return 0;
}

bool SystemBridge::LogMessage(Rml::Log::Type type, const Rml::String& message)
{
    if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT)
    {
        GAMIC_ERROR("ui", "%s", message.c_str());
        messages.push_back("error: " + message);
    }
    else if (type == Rml::Log::LT_WARNING)
    {
        GAMIC_WARN("ui", "%s", message.c_str());
        messages.push_back("warning: " + message);
    }
    else
    {
        GAMIC_DEBUG("ui", "%s", message.c_str());
    }
    return true;
}

} // namespace gamic
