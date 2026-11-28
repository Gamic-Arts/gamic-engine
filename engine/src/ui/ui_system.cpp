#include "ui/ui_system.h"

#include "assets/assets.h"
#include "core/log.h"
#include "render/renderer.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything" // third-party headers
#include <RmlUi/Core.h>
#pragma clang diagnostic pop
#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cstring>
#include <fstream>

namespace gamic {
namespace fs = std::filesystem;

namespace {

void copy_text(char* dst, size_t cap, const std::string& s) {
    std::strncpy(dst, s.c_str(), cap - 1);
    dst[cap - 1] = '\0';
}

// Font naming for documents: one family per typeface ("Orbitron"), weight/style from the OS/2 table, so
// `font-family: Orbitron; font-weight: 900` works whatever per-weight names the files carry.
struct FontInfo {
    std::string family;
    int weight = 400;
    bool italic = false;
};
uint16_t be16(const std::vector<uint8_t>& d, size_t o) { return o + 2 <= d.size() ? uint16_t(d[o] << 8 | d[o + 1]) : 0; }
uint32_t be32(const std::vector<uint8_t>& d, size_t o) { return o + 4 <= d.size() ? uint32_t(be16(d, o)) << 16 | be16(d, o + 2) : 0; }
FontInfo font_info(const std::vector<uint8_t>& d) {
    FontInfo fi;
    std::string names[17];
    for (uint16_t t = 0, n = be16(d, 4); t < n; ++t) {
        const size_t rec = 12 + size_t(t) * 16;
        const uint32_t tag = be32(d, rec), off = be32(d, rec + 8);
        if (tag == 0x4f532f32) { // 'OS/2'
            fi.weight = be16(d, off + 4);
            fi.italic = (be16(d, off + 62) & 1) != 0;
        } else if (tag == 0x6e616d65) { // 'name'
            const uint16_t count = be16(d, off + 2), strings = be16(d, off + 4);
            for (uint16_t k = 0; k < count; ++k) {
                const size_t r = off + 6 + size_t(k) * 12;
                const uint16_t plat = be16(d, r), id = be16(d, r + 6), len = be16(d, r + 8), so = be16(d, r + 10);
                if (id > 16 || !names[id].empty()) continue;
                std::string s;
                const size_t base = off + strings + so;
                for (size_t i = 0; base + i < d.size() && i < len; i += (plat == 0 || plat == 3) ? 2 : 1)
                    s += static_cast<char>((plat == 0 || plat == 3) ? d[base + i + 1] : d[base + i]);
                names[id] = s;
            }
        }
    }
    fi.family = !names[16].empty() ? names[16] : names[1];
    for (const char* w : {" ExtraLight", " UltraLight", " SemiBold", " DemiBold", " ExtraBold", " UltraBold", " Thin", " Light",
                          " Regular", " Medium", " Bold", " Black", " Heavy"}) {
        const size_t n = std::strlen(w);
        if (fi.family.size() > n && fi.family.compare(fi.family.size() - n, n, w) == 0) fi.family.resize(fi.family.size() - n);
    }
    if (fi.weight < 100 || fi.weight > 1000) fi.weight = 400;
    return fi;
}

std::filesystem::file_time_type newest_mtime(const std::string& dir) {
    std::filesystem::file_time_type t{};
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) t = std::max(t, it->last_write_time(ec));
    return t;
}

// RmlUi draws through the engine renderer; geometry and textures live in the renderer.
class RenderBridge final : public Rml::RenderInterface {
public:
    Renderer* renderer = nullptr;
    Assets* assets = nullptr;
    bool scissor = false;
    int region[4] = {};
    bool has_transform = false;
    Mat4 transform;
    uint32_t next_texture = 0;

    static constexpr Rml::CompiledGeometryHandle kNoGeometry = 0xFFFFFFFFu;

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> v, Rml::Span<const int> i) override {
        static_assert(sizeof(Rml::Vertex) == sizeof(UiVertex));
        const uint32_t h = renderer->ui_create_geometry(reinterpret_cast<const UiVertex*>(v.data()),
                                                        static_cast<uint32_t>(v.size()), i.data(),
                                                        static_cast<uint32_t>(i.size()));
        // No GPU (--no-gpu) or empty geometry: hand RmlUi a non-zero handle (0 is its error value) that draws nothing.
        return h ? h : kNoGeometry;
    }
    void RenderGeometry(Rml::CompiledGeometryHandle g, Rml::Vector2f t, Rml::TextureHandle tex) override {
        if (g == kNoGeometry) return;
        renderer->ui_draw(static_cast<uint32_t>(g), {t.x, t.y}, static_cast<uint32_t>(tex), has_transform ? &transform : nullptr,
                          scissor ? region : nullptr);
    }
    void ReleaseGeometry(Rml::CompiledGeometryHandle g) override {
        if (g != kNoGeometry) renderer->ui_release_geometry(static_cast<uint32_t>(g));
    }

    Rml::TextureHandle LoadTexture(Rml::Vector2i& dims, const Rml::String& source) override {
        int w = 0, h = 0, n = 0;
        stbi_uc* px = stbi_load(source.c_str(), &w, &h, &n, 4);
        if (!px) {
            Rml::Log::Message(Rml::Log::LT_WARNING, "cannot load image %s", source.c_str());
            return 0;
        }
        for (int k = 0; k < w * h; ++k) { // RmlUi expects premultiplied alpha
            const int a = px[k * 4 + 3];
            for (int c = 0; c < 3; ++c) px[k * 4 + c] = static_cast<stbi_uc>(px[k * 4 + c] * a / 255);
        }
        dims = {w, h};
        const Rml::TextureHandle id = make(px, w, h);
        stbi_image_free(px);
        return id;
    }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> src, Rml::Vector2i dims) override {
        return make(src.data(), dims.x, dims.y);
    }
    void ReleaseTexture(Rml::TextureHandle tex) override { renderer->release_texture(static_cast<uint32_t>(tex)); }
    void EnableScissorRegion(bool enable) override { scissor = enable; }
    void SetScissorRegion(Rml::Rectanglei r) override {
        region[0] = r.Left(), region[1] = r.Top(), region[2] = r.Width(), region[3] = r.Height();
    }
    void SetTransform(const Rml::Matrix4f* m) override {
        has_transform = m != nullptr;
        if (m) std::memcpy(transform.m, m->data(), sizeof(transform.m));
    }

private:
    Rml::TextureHandle make(const uint8_t* rgba, int w, int h) {
        const uint32_t id = assets->reserve_texture("internal:ui-texture-" + std::to_string(next_texture++));
        renderer->set_texture(id, rgba, w, h);
        return id;
    }
};

class SystemBridge final : public Rml::SystemInterface {
public:
    double time = 0;
    std::vector<std::string> messages;
    double GetElapsedTime() override { return time; }
    bool LogMessage(Rml::Log::Type type, const Rml::String& msg) override {
        if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT) {
            GAMIC_ERROR("ui", "%s", msg.c_str());
            messages.push_back("error: " + msg);
        } else if (type == Rml::Log::LT_WARNING) {
            GAMIC_WARN("ui", "%s", msg.c_str());
            messages.push_back("warning: " + msg);
        } else {
            GAMIC_DEBUG("ui", "%s", msg.c_str());
        }
        return true;
    }
};

} // namespace

struct UiSystem::Impl {
    RenderBridge render;
    SystemBridge system;
    std::vector<std::vector<uint8_t>> font_data; // RmlUi keeps pointers into these
    Rml::DataModelHandle model;
    bool initialised = false;
};

UiSystem::UiSystem() : impl_(std::make_unique<Impl>()) {}
UiSystem::~UiSystem() { shutdown(); }

bool UiSystem::init(Renderer* renderer, Assets* assets, int width, int height, const std::string& assets_dir, std::string* error) {
    assets_dir_ = assets_dir;
    impl_->render.renderer = renderer;
    impl_->render.assets = assets;
    Rml::SetRenderInterface(&impl_->render);
    Rml::SetSystemInterface(&impl_->system);
    if (!Rml::Initialise()) {
        if (error) *error = "RmlUi failed to initialise";
        return false;
    }
    impl_->initialised = true;
    // Every font under assets/fonts is available to documents by its family name.
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(fs::path(assets_dir) / "fonts", ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const std::string ext = it->path().extension().string();
        if (ext != ".ttf" && ext != ".otf") continue;
        std::ifstream f(it->path(), std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const FontInfo fi = font_info(bytes);
        impl_->font_data.push_back(std::move(bytes));
        const auto& data = impl_->font_data.back();
        if (Rml::LoadFontFace(Rml::Span<const Rml::byte>(data.data(), data.size()), fi.family,
                              fi.italic ? Rml::Style::FontStyle::Italic : Rml::Style::FontStyle::Normal,
                              static_cast<Rml::Style::FontWeight>(fi.weight)))
            GAMIC_INFO("ui", "font %s: family \"%s\", weight %d%s", it->path().filename().string().c_str(), fi.family.c_str(),
                       fi.weight, fi.italic ? ", italic" : "");
    }
    context_ = Rml::CreateContext("main", Rml::Vector2i(width, height));
    if (!context_) {
        if (error) *error = "RmlUi context creation failed";
        return false;
    }
    ui_mtime_ = newest_mtime((fs::path(assets_dir) / "ui").string());
    return true;
}

void UiSystem::shutdown() {
    if (!impl_ || !impl_->initialised) return;
    docs_.clear();
    Rml::Shutdown();
    impl_->initialised = false;
    context_ = nullptr;
}

void UiSystem::bind_state(const TypeInfo* type, std::vector<uint8_t>* state) {
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx) return;
    state_type_ = type;
    state_ = state;
    // Documents hold the old model: close them, rebuild the model, reload them.
    for (Doc& d : docs_)
        if (d.element) static_cast<Rml::ElementDocument*>(d.element)->Close(), d.element = nullptr;
    ctx->Update(); // finishes closing
    ctx->RemoveDataModel("game");
    Rml::DataModelConstructor ctor = ctx->CreateDataModel("game");
    for (const FieldInfo& f : type->fields) {
        if (f.count != 1 && f.type != GAMIC_FIELD_STRING) continue;
        const FieldInfo field = f;
        auto ptr = [this, field]() { return state_->data() + field.offset; };
        switch (f.type) {
        case GAMIC_FIELD_I32:
        case GAMIC_FIELD_U32:
        case GAMIC_FIELD_U64:
        case GAMIC_FIELD_F32:
        case GAMIC_FIELD_BOOL:
        case GAMIC_FIELD_STRING:
            ctor.BindFunc(
                f.name,
                [ptr, field](Rml::Variant& v) {
                    const uint8_t* p = ptr();
                    switch (field.type) {
                    case GAMIC_FIELD_I32: {
                        int32_t x;
                        std::memcpy(&x, p, 4);
                        if (!field.enum_names.empty() && x >= 0 && size_t(x) < field.enum_names.size()) v = field.enum_names[size_t(x)];
                        else v = x;
                        break;
                    }
                    case GAMIC_FIELD_U32: {
                        uint32_t x;
                        std::memcpy(&x, p, 4);
                        if (x < field.enum_names.size()) v = field.enum_names[x];
                        else v = static_cast<int64_t>(x);
                        break;
                    }
                    case GAMIC_FIELD_U64: {
                        uint64_t x;
                        std::memcpy(&x, p, 8);
                        v = static_cast<int64_t>(x);
                        break;
                    }
                    case GAMIC_FIELD_F32: {
                        float x;
                        std::memcpy(&x, p, 4);
                        v = x;
                        break;
                    }
                    case GAMIC_FIELD_BOOL: v = *p != 0; break;
                    default: v = Rml::String(reinterpret_cast<const char*>(p), strnlen(reinterpret_cast<const char*>(p), field.size));
                    }
                },
                [ptr, field](const Rml::Variant& v) { // two-way bindings (data-value) write the state
                    uint8_t* p = ptr();
                    switch (field.type) {
                    case GAMIC_FIELD_I32: {
                        const auto x = v.Get<int32_t>();
                        std::memcpy(p, &x, 4);
                        break;
                    }
                    case GAMIC_FIELD_U32: {
                        const auto x = v.Get<uint32_t>();
                        std::memcpy(p, &x, 4);
                        break;
                    }
                    case GAMIC_FIELD_U64: {
                        const auto x = static_cast<uint64_t>(v.Get<int64_t>());
                        std::memcpy(p, &x, 8);
                        break;
                    }
                    case GAMIC_FIELD_F32: {
                        const auto x = v.Get<float>();
                        std::memcpy(p, &x, 4);
                        break;
                    }
                    case GAMIC_FIELD_BOOL: *p = v.Get<bool>() ? 1 : 0; break;
                    default: {
                        const auto s = v.Get<Rml::String>();
                        std::memset(p, 0, field.size);
                        std::memcpy(p, s.data(), std::min<size_t>(s.size(), field.size - 1));
                    }
                    }
                });
            break;
        default: break; // vectors, colors, handles, entities: not bound
        }
    }
    ctor.BindEventCallback("action", [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args) {
        GamicUiAction a{};
        if (!args.empty()) copy_text(a.name, sizeof(a.name), args[0].Get<Rml::String>());
        if (Rml::Element* el = ev.GetCurrentElement()) copy_text(a.element, sizeof(a.element), el->GetId());
        for (size_t i = 1; i < args.size() && i <= 3; ++i) copy_text(a.args[i - 1], sizeof(a.args[0]), args[i].Get<Rml::String>());
        a.arg_count = static_cast<uint32_t>(std::min<size_t>(args.size() > 0 ? args.size() - 1 : 0, 3));
        actions_.push_back(a);
    });
    impl_->model = ctor.GetModelHandle();
    reload_documents();
}

void UiSystem::reload_documents() {
    auto* ctx = static_cast<Rml::Context*>(context_);
    for (Doc& d : docs_) {
        if (d.element) static_cast<Rml::ElementDocument*>(d.element)->Close();
        d.element = nullptr;
    }
    ctx->Update();
    for (Doc& d : docs_) {
        Rml::ElementDocument* doc = ctx->LoadDocument((fs::path(assets_dir_) / d.path).string());
        d.element = doc;
        if (doc && d.visible) doc->Show();
    }
}

uint32_t UiSystem::load(const std::string& path, std::string* error) {
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx) {
        if (error) *error = "UI not initialised";
        return 0;
    }
    for (size_t i = 0; i < docs_.size(); ++i)
        if (docs_[i].path == path) return static_cast<uint32_t>(i + 1);
    const std::string full = (fs::path(assets_dir_) / path).string();
    if (!fs::exists(full)) {
        if (error) *error = "UI document \"" + path + "\" not found (looked at " + full + ")";
        return 0;
    }
    Rml::ElementDocument* doc = ctx->LoadDocument(full);
    if (!doc) {
        if (error) *error = "UI document \"" + path + "\" failed to load (see the ui errors above)";
        return 0;
    }
    docs_.push_back({path, doc, false});
    return static_cast<uint32_t>(docs_.size());
}

void UiSystem::show(uint32_t id, bool visible) {
    if (id == 0 || id > docs_.size()) return;
    Doc& d = docs_[id - 1];
    d.visible = visible;
    if (auto* doc = static_cast<Rml::ElementDocument*>(d.element)) visible ? doc->Show() : doc->Hide();
}

void UiSystem::clear() {
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx) return;
    for (Doc& d : docs_)
        if (d.element) static_cast<Rml::ElementDocument*>(d.element)->Close();
    docs_.clear();
    actions_.clear();
    ctx->Update();
}

void UiSystem::begin_tick(double time, Vec2 pointer, bool down) {
    actions_.clear();
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx) return;
    impl_->system.time = time;
    ctx->ProcessMouseMove(static_cast<int>(pointer.x), static_cast<int>(pointer.y), 0);
    if (down && !pointer_was_down_) ctx->ProcessMouseButtonDown(0, 0);
    if (!down && pointer_was_down_) ctx->ProcessMouseButtonUp(0, 0);
    pointer_was_down_ = down;
    ctx->Update();
}

void UiSystem::end_tick() {
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx) return;
    if (impl_->model) impl_->model.DirtyAllVariables();
    ctx->Update();
}

void UiSystem::render(double time) {
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx || docs_.empty()) return;
    impl_->system.time = time;
    ctx->Render();
}

bool UiSystem::element_center(const std::string& id, Vec2& out, std::string* error) {
    std::string ids;
    for (const Doc& d : docs_) {
        auto* doc = static_cast<Rml::ElementDocument*>(d.element);
        if (!doc) continue;
        if (Rml::Element* el = doc->GetElementById(id)) {
            if (!el->IsVisible(true)) {
                if (error) *error = "element #" + id + " in " + d.path + " is not visible";
                return false;
            }
            const Rml::Vector2f o = el->GetAbsoluteOffset(Rml::BoxArea::Border);
            const Rml::Vector2f s = el->GetBox().GetSize(Rml::BoxArea::Border);
            out = {o.x + s.x * 0.5f, o.y + s.y * 0.5f};
            return true;
        }
    }
    for (const Doc& d : docs_) {
        auto* doc = static_cast<Rml::ElementDocument*>(d.element);
        if (!doc) continue;
        Rml::ElementList all;
        doc->QuerySelectorAll(all, "[id]");
        for (Rml::Element* el : all) ids += (ids.empty() ? "#" : ", #") + el->GetId();
    }
    if (error) *error = "no element #" + id + " in any loaded UI document (ids: " + (ids.empty() ? "none" : ids) + ")";
    return false;
}

bool UiSystem::element_rect(const std::string& id, float xywh[4]) {
    for (const Doc& d : docs_) {
        auto* doc = static_cast<Rml::ElementDocument*>(d.element);
        Rml::Element* el = doc ? doc->GetElementById(id) : nullptr;
        if (!el || !el->IsVisible(true)) continue;
        const Rml::Vector2f o = el->GetAbsoluteOffset(Rml::BoxArea::Border);
        const Rml::Vector2f s = el->GetBox().GetSize(Rml::BoxArea::Border);
        xywh[0] = o.x, xywh[1] = o.y, xywh[2] = s.x, xywh[3] = s.y;
        return true;
    }
    return false;
}

nlohmann::json UiSystem::dump() {
    nlohmann::json docs = nlohmann::json::object(), elements = nlohmann::json::object();
    for (const Doc& d : docs_) {
        auto* doc = static_cast<Rml::ElementDocument*>(d.element);
        docs[d.path] = {{"visible", doc && doc->IsVisible()}, {"loaded", doc != nullptr}};
        if (!doc) continue;
        Rml::ElementList all;
        doc->QuerySelectorAll(all, "[id]");
        for (Rml::Element* el : all) {
            std::string text = el->GetInnerRML();
            if (text.size() > 80) text = text.substr(0, 77) + "...";
            elements[el->GetId()] = {{"visible", el->IsVisible(true)}, {"text", text}, {"document", d.path}};
        }
    }
    return {{"documents", docs}, {"elements", elements}};
}

void UiSystem::poll_reload() {
    if (!context_ || docs_.empty()) return;
    const auto t = newest_mtime((fs::path(assets_dir_) / "ui").string());
    if (t == ui_mtime_) return;
    ui_mtime_ = t;
    Rml::Factory::ClearStyleSheetCache();
    Rml::Factory::ClearTemplateCache();
    reload_documents();
    GAMIC_INFO("ui", "UI documents reloaded");
}

std::vector<std::string> UiSystem::take_messages() {
    std::vector<std::string> out;
    out.swap(impl_->system.messages);
    return out;
}

} // namespace gamic
