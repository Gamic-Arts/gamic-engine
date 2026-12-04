#pragma once
// The interfaces RmlUi calls into: drawing through the engine renderer (RenderBridge) and the clock, logging
// and translation (SystemBridge). Also reads a font file's family and weight, so documents name fonts by
// family whatever the files are called.
#include <gamic/math.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything" // third-party headers
#include <RmlUi/Core.h>
#pragma clang diagnostic pop

#include <string>
#include <vector>

namespace gamic {

class Renderer;
class Assets;
class I18n;

// How documents name a font: one family per typeface ("Orbitron"), weight and style from the OS/2 table, so
// `font-family: Orbitron; font-weight: 900` works whatever per-weight names the files carry.
struct FontInfo
{
    std::string family;
    int weight = 400;
    bool italic = false;
};

// Reads the family, weight and style from a TrueType / OpenType file's bytes.
FontInfo font_info(const std::vector<uint8_t>& font);

// RmlUi draws through the engine renderer; geometry and textures live in the renderer.
class RenderBridge final : public Rml::RenderInterface
{
public:
    Renderer* renderer = nullptr;
    Assets* assets = nullptr;

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override { scissor_ = enable; }
    void SetScissorRegion(Rml::Rectanglei region) override;
    void SetTransform(const Rml::Matrix4f* transform) override;

private:
    // A handle for geometry that draws nothing (0 is RmlUi's error value).
    static constexpr Rml::CompiledGeometryHandle kNoGeometry = 0xFFFFFFFFu;

    Rml::TextureHandle make_texture(const uint8_t* rgba, int width, int height);

    bool scissor_ = false;
    int region_[4] = {}; // x, y, width, height
    bool has_transform_ = false;
    Mat4 transform_;
    uint32_t next_texture_ = 0;
};

// RmlUi's clock (simulation time, for deterministic animations), its log, and document translation.
class SystemBridge final : public Rml::SystemInterface
{
public:
    double time = 0;
    const I18n* i18n = nullptr;
    std::vector<std::string> messages; // warnings and errors since UiSystem::take_messages

    int TranslateString(Rml::String& translated, const Rml::String& input) override;
    double GetElapsedTime() override { return time; }
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;
};

} // namespace gamic
