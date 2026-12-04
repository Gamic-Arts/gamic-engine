#include "ui/ui_system.h"
#include "core/i18n.h"
#include "world/serialize.h"

#include "assets/assets.h"
#include "core/log.h"
#include "render/renderer.h"
#include "ui/ui_model.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything" // third-party headers
#include <RmlUi/Core.h>
#pragma clang diagnostic pop
#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>

namespace gamic {
namespace fs = std::filesystem;

namespace {

void copy_text(char* dst, size_t cap, const std::string& s)
{
    std::strncpy(dst, s.c_str(), cap - 1);
    dst[cap - 1] = '\0';
}

// Font naming for documents: one family per typeface ("Orbitron"), weight/style from the OS/2 table, so
// `font-family: Orbitron; font-weight: 900` works whatever per-weight names the files carry.
struct FontInfo
{
    std::string family;
    int weight = 400;
    bool italic = false;
};
uint16_t be16(const std::vector<uint8_t>& d, size_t o)
{
    return o + 2 <= d.size() ? uint16_t(d[o] << 8 | d[o + 1]) : 0;
}
uint32_t be32(const std::vector<uint8_t>& d, size_t o)
{
    return o + 4 <= d.size() ? uint32_t(be16(d, o)) << 16 | be16(d, o + 2) : 0;
}
FontInfo font_info(const std::vector<uint8_t>& d)
{
    FontInfo fi;
    std::string names[17];
    for (uint16_t t = 0, n = be16(d, 4); t < n; ++t)
    {
        const size_t rec = 12 + size_t(t) * 16;
        const uint32_t tag = be32(d, rec), off = be32(d, rec + 8);
        if (tag == 0x4f532f32)
        {
            // 'OS/2'
            fi.weight = be16(d, off + 4);
            fi.italic = (be16(d, off + 62) & 1) != 0;
        }
        else if (tag == 0x6e616d65)
        {
            // 'name'
            const uint16_t count = be16(d, off + 2), strings = be16(d, off + 4);
            for (uint16_t k = 0; k < count; ++k)
            {
                const size_t r = off + 6 + size_t(k) * 12;
                const uint16_t plat = be16(d, r), id = be16(d, r + 6), len = be16(d, r + 8),
                               so = be16(d, r + 10);
                if (id > 16 || !names[id].empty())
                {
                    continue;
                }
                std::string s;
                const size_t base = off + strings + so;
                for (size_t i = 0; base + i < d.size() && i < len; i += (plat == 0 || plat == 3) ? 2 : 1)
                {
                    s += static_cast<char>((plat == 0 || plat == 3) ? d[base + i + 1] : d[base + i]);
                }
                names[id] = s;
            }
        }
    }
    fi.family = !names[16].empty() ? names[16] : names[1];
    for (const char* w : {" ExtraLight", " UltraLight", " SemiBold", " DemiBold", " ExtraBold", " UltraBold",
                          " Thin", " Light", " Regular", " Medium", " Bold", " Black", " Heavy"})
    {
        const size_t n = std::strlen(w);
        if (fi.family.size() > n && fi.family.compare(fi.family.size() - n, n, w) == 0)
        {
            fi.family.resize(fi.family.size() - n);
        }
    }
    if (fi.weight < 100 || fi.weight > 1000)
    {
        fi.weight = 400;
    }
    return fi;
}

std::filesystem::file_time_type newest_mtime(const std::string& dir)
{
    std::filesystem::file_time_type t{};
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec))
    {
        if (it->is_regular_file(ec))
        {
            t = std::max(t, it->last_write_time(ec));
        }
    }
    return t;
}

// RmlUi draws through the engine renderer; geometry and textures live in the renderer.
class RenderBridge final : public Rml::RenderInterface
{
public:
    Renderer* renderer = nullptr;
    Assets* assets = nullptr;
    bool scissor = false;
    int region[4] = {};
    bool has_transform = false;
    Mat4 transform;
    uint32_t next_texture = 0;

    static constexpr Rml::CompiledGeometryHandle kNoGeometry = 0xFFFFFFFFu;

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> v,
                                                Rml::Span<const int> i) override
    {
        static_assert(sizeof(Rml::Vertex) == sizeof(UiVertex));
        const uint32_t h = renderer->ui_create_geometry(reinterpret_cast<const UiVertex*>(v.data()),
                                                        static_cast<uint32_t>(v.size()), i.data(),
                                                        static_cast<uint32_t>(i.size()));
        // No GPU (--no-gpu) or empty geometry: hand RmlUi a non-zero handle (0 is its error value) that draws
        // nothing.
        return h ? h : kNoGeometry;
    }
    void RenderGeometry(Rml::CompiledGeometryHandle g, Rml::Vector2f t, Rml::TextureHandle tex) override
    {
        if (g == kNoGeometry)
        {
            return;
        }
        renderer->ui_draw(static_cast<uint32_t>(g), {t.x, t.y}, static_cast<uint32_t>(tex),
                          has_transform ? &transform : nullptr, scissor ? region : nullptr);
    }
    void ReleaseGeometry(Rml::CompiledGeometryHandle g) override
    {
        if (g != kNoGeometry)
        {
            renderer->ui_release_geometry(static_cast<uint32_t>(g));
        }
    }

    Rml::TextureHandle LoadTexture(Rml::Vector2i& dims, const Rml::String& source) override
    {
        int w = 0;
        int h = 0;
        int n = 0;
        stbi_uc* px = stbi_load(source.c_str(), &w, &h, &n, 4);
        if (!px)
        {
            Rml::Log::Message(Rml::Log::LT_WARNING, "cannot load image %s", source.c_str());
            return 0;
        }
        for (int k = 0; k < w * h; ++k)
        {
            // RmlUi expects premultiplied alpha
            const int a = px[k * 4 + 3];
            for (int c = 0; c < 3; ++c)
            {
                px[k * 4 + c] = static_cast<stbi_uc>(px[k * 4 + c] * a / 255);
            }
        }
        dims = {w, h};
        const Rml::TextureHandle id = make(px, w, h);
        stbi_image_free(px);
        return id;
    }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> src, Rml::Vector2i dims) override
    {
        return make(src.data(), dims.x, dims.y);
    }
    void ReleaseTexture(Rml::TextureHandle tex) override
    {
        renderer->release_texture(static_cast<uint32_t>(tex));
    }
    void EnableScissorRegion(bool enable) override { scissor = enable; }
    void SetScissorRegion(Rml::Rectanglei r) override
    {
        region[0] = r.Left(), region[1] = r.Top(), region[2] = r.Width(), region[3] = r.Height();
    }
    void SetTransform(const Rml::Matrix4f* m) override
    {
        has_transform = m != nullptr;
        if (m)
        {
            std::memcpy(transform.m, m->data(), sizeof(transform.m));
        }
    }

private:
    Rml::TextureHandle make(const uint8_t* rgba, int w, int h)
    {
        const uint32_t id = assets->reserve_texture("internal:ui-texture-" + std::to_string(next_texture++));
        renderer->set_texture(id, rgba, w, h);
        return id;
    }
};

class SystemBridge final : public Rml::SystemInterface
{
public:
    double time = 0;
    const I18n* i18n = nullptr;
    int TranslateString(Rml::String& translated, const Rml::String& input) override
    {
        if (i18n && i18n->translate(input, translated))
        {
            return 1;
        }
        translated = input;
        return 0;
    }
    std::vector<std::string> messages;
    double GetElapsedTime() override { return time; }
    bool LogMessage(Rml::Log::Type type, const Rml::String& msg) override
    {
        if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT)
        {
            GAMIC_ERROR("ui", "%s", msg.c_str());
            messages.push_back("error: " + msg);
        }
        else if (type == Rml::Log::LT_WARNING)
        {
            GAMIC_WARN("ui", "%s", msg.c_str());
            messages.push_back("warning: " + msg);
        }
        else
        {
            GAMIC_DEBUG("ui", "%s", msg.c_str());
        }
        return true;
    }
};

} // namespace

struct UiSystem::Impl
{
    RenderBridge render;
    SystemBridge system;
    std::vector<std::vector<uint8_t>> font_data; // RmlUi keeps pointers into these
    Rml::DataModelHandle model;
    std::vector<std::unique_ptr<Rml::VariableDefinition>> defs; // the model's variable definitions
    std::vector<BoundField> bound;                              // the bound fields, to diff against `last`
    std::vector<uint8_t> last;                                  // the state as the model last saw it
    bool dirty_all = true;                                      // next end_tick re-evaluates everything
    bool initialised = false;
};

UiSystem::UiSystem() : impl_(std::make_unique<Impl>())
{}
UiSystem::~UiSystem()
{
    shutdown();
}

void UiSystem::set_safe_area(const float insets[4])
{
    std::copy(insets, insets + 4, safe_);
    impl_->dirty_all = true;
}

void UiSystem::resize(int width, int height)
{
    vw_ = width, vh_ = height;
    if (context_)
    {
        static_cast<Rml::Context*>(context_)->SetDimensions(
            Rml::Vector2i(static_cast<int>(std::lround(static_cast<float>(width) * scale_)),
                          static_cast<int>(std::lround(static_cast<float>(height) * scale_))));
    }
}

void UiSystem::set_scale(float s)
{
    if (std::fabs(s - scale_) < 1e-3f)
    {
        return;
    }
    scale_ = s;
    if (auto* ctx = static_cast<Rml::Context*>(context_))
    {
        ctx->SetDensityIndependentPixelRatio(s * text_scale_);
    }
    resize(vw_, vh_);
}

void UiSystem::set_text_scale(float k)
{
    k = std::clamp(k, 0.75f, 1.5f);
    if (std::fabs(k - text_scale_) < 1e-3f)
    {
        return;
    }
    text_scale_ = k;
    if (auto* ctx = static_cast<Rml::Context*>(context_))
    {
        ctx->SetDensityIndependentPixelRatio(scale_ * text_scale_);
    }
}

bool UiSystem::init(Renderer* renderer, Assets* assets, int width, int height, const std::string& assets_dir,
                    std::string* error)
{
    assets_dir_ = assets_dir;
    impl_->render.renderer = renderer;
    impl_->render.assets = assets;
    Rml::SetRenderInterface(&impl_->render);
    Rml::SetSystemInterface(&impl_->system);
    if (!Rml::Initialise())
    {
        if (error)
        {
            *error = "RmlUi failed to initialise";
        }
        return false;
    }
    impl_->initialised = true;
    // Every font under assets/fonts is available to documents by its family name.
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(fs::path(assets_dir) / "fonts", ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    {
        const std::string ext = it->path().extension().string();
        if (ext != ".ttf" && ext != ".otf")
        {
            continue;
        }
        std::ifstream f(it->path(), std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const FontInfo fi = font_info(bytes);
        const std::string rel = fs::relative(it->path(), assets_dir, ec).generic_string();
        const bool fallback =
            std::find(fallback_fonts_.begin(), fallback_fonts_.end(), rel) != fallback_fonts_.end();
        impl_->font_data.push_back(std::move(bytes));
        const auto& data = impl_->font_data.back();
        if (Rml::LoadFontFace(Rml::Span<const Rml::byte>(data.data(), data.size()), fi.family,
                              fi.italic ? Rml::Style::FontStyle::Italic : Rml::Style::FontStyle::Normal,
                              static_cast<Rml::Style::FontWeight>(fi.weight), fallback))
        {
            GAMIC_INFO("ui", "font %s: family \"%s\", weight %d%s", it->path().filename().string().c_str(),
                       fi.family.c_str(), fi.weight, fi.italic ? ", italic" : "");
        }
    }
    vw_ = width, vh_ = height;
    context_ = Rml::CreateContext("main", Rml::Vector2i(width, height));
    if (!context_)
    {
        if (error)
        {
            *error = "RmlUi context creation failed";
        }
        return false;
    }
    ui_mtime_ = newest_mtime((fs::path(assets_dir) / "ui").string());
    return true;
}

void UiSystem::shutdown()
{
    if (!impl_ || !impl_->initialised)
    {
        return;
    }
    docs_.clear();
    Rml::Shutdown();
    impl_->initialised = false;
    context_ = nullptr;
}

void UiSystem::bind_state(const TypeInfo* type, std::vector<uint8_t>* state)
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx)
    {
        return;
    }
    state_type_ = type;
    state_ = state;
    // Documents hold the old model: close them, rebuild the model, reload them.
    for (Doc& d : docs_)
    {
        if (d.element)
        {
            static_cast<Rml::ElementDocument*>(d.element)->Close(), d.element = nullptr;
        }
    }
    ctx->Update(); // finishes closing
    ctx->RemoveDataModel("game");
    Rml::DataModelConstructor ctor = ctx->CreateDataModel("game");
    impl_->defs.clear();
    impl_->bound.clear();
    bind_state_fields(ctor, *type, state, impl_->defs, impl_->bound);
    impl_->dirty_all = true;
    // Engine values: safe-area insets (e.g. data-style-padding-top="safe_top + 'px'"), unless the state
    // has fields of the same name.
    static const char* const kSafe[4] = {"safe_left", "safe_top", "safe_right", "safe_bottom"};
    for (int i = 0; i < 4; ++i)
    {
        bool taken = false;
        for (const FieldInfo& f : type->fields)
        {
            taken |= f.name == kSafe[i];
        }
        if (!taken)
        {
            ctor.BindFunc(kSafe[i], [this, i](Rml::Variant& v) { v = safe_[i]; });
        }
    }
    ctor.BindEventCallback("action",
                           [this](Rml::DataModelHandle, Rml::Event& ev, const Rml::VariantList& args)
    {
        GamicUiAction a{};
        if (!args.empty())
        {
            copy_text(a.name, sizeof(a.name), args[0].Get<Rml::String>());
        }
        if (Rml::Element* el = ev.GetCurrentElement())
        {
            copy_text(a.element, sizeof(a.element), el->GetId());
        }
        for (size_t i = 1; i < args.size() && i <= 3; ++i)
        {
            copy_text(a.args[i - 1], sizeof(a.args[0]), args[i].Get<Rml::String>());
        }
        a.arg_count = static_cast<uint32_t>(std::min<size_t>(args.size() > 0 ? args.size() - 1 : 0, 3));
        actions_.push_back(a);
    });
    impl_->model = ctor.GetModelHandle();
    reload_documents();
}

void UiSystem::set_i18n(const I18n* i18n)
{
    impl_->system.i18n = i18n;
}

void UiSystem::reload_documents()
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    for (Doc& d : docs_)
    {
        if (d.element)
        {
            static_cast<Rml::ElementDocument*>(d.element)->Close();
        }
        d.element = nullptr;
    }
    transitions_.forget();
    ctx->Update();
    for (Doc& d : docs_)
    {
        Rml::ElementDocument* doc = ctx->LoadDocument((fs::path(assets_dir_) / d.path).string());
        d.element = doc;
        if (doc && d.visible)
        {
            doc->Show();
        }
    }
}

uint32_t UiSystem::load(const std::string& path, std::string* error)
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx)
    {
        if (error)
        {
            *error = "UI not initialised";
        }
        return 0;
    }
    for (size_t i = 0; i < docs_.size(); ++i)
    {
        if (docs_[i].path == path)
        {
            return static_cast<uint32_t>(i + 1);
        }
    }
    const std::string full = (fs::path(assets_dir_) / path).string();
    if (!fs::exists(full))
    {
        if (error)
        {
            *error = "UI document \"" + path + "\" not found (looked at " + full + ")";
        }
        return 0;
    }
    Rml::ElementDocument* doc = ctx->LoadDocument(full);
    if (!doc)
    {
        if (error)
        {
            *error = "UI document \"" + path + "\" failed to load (see the ui errors above)";
        }
        return 0;
    }
    docs_.push_back({path, doc, false});
    return static_cast<uint32_t>(docs_.size());
}

void UiSystem::show(uint32_t id, bool visible)
{
    if (id == 0 || id > docs_.size())
    {
        return;
    }
    Doc& d = docs_[id - 1];
    auto* doc = static_cast<Rml::ElementDocument*>(d.element);
    // Games call this every tick for every document; Show()/Hide() re-apply the visibility property (RmlUi
    // then re-resolves the document's styles), so only call them when it changes
    if (doc && d.visible == visible &&
        (visible ? doc->IsVisible() && !transitions_.leaving(doc)
                 : !doc->IsVisible() || transitions_.leaving(doc)))
    {
        return;
    }
    d.visible = visible;
    if (doc)
    {
        transitions_.show_document(doc, visible, impl_->system.time); // (with its enter / leave transition)
    }
}

void UiSystem::clear()
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx)
    {
        return;
    }
    for (Doc& d : docs_)
    {
        if (d.element)
        {
            static_cast<Rml::ElementDocument*>(d.element)->Close();
        }
    }
    docs_.clear();
    transitions_.forget();
    actions_.clear();
    ctx->Update();
}

void UiSystem::set_back_swipe(float shown, float progress, Vec2 at)
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx || (shown <= 0 && !back_doc_))
    {
        return;
    }
    auto* doc = static_cast<Rml::ElementDocument*>(back_doc_);
    if (!doc)
    {
        // an engine document above the game's: pointer-events none, drawn only
        static const char* kRml = R"(<rml><head><style>
            body { position: absolute; left: 0; top: 0; width: 100%; height: 100%; pointer-events: none; z-index: 10000; }
            #disc { position: absolute; width: 52dp; height: 52dp; border-radius: 26dp; background-color: #1d1822d9;
                    border: 2dp #ffffff40; pointer-events: none; }
            #disc.armed { background-color: #fffffff2; border-color: #ffffff; }
            .bar { position: absolute; left: 17dp; width: 17dp; height: 4dp; border-radius: 2dp; background-color: #ffffff; }
            #disc.armed .bar { background-color: #1d1822; }
            #c1 { top: 18dp; transform: rotate(-45deg); }
            #c2 { top: 28dp; transform: rotate(45deg); }
        </style></head><body><div id="disc"><div class="bar" id="c1"></div><div class="bar" id="c2"></div></div></body></rml>)";
        doc = ctx->LoadDocumentFromMemory(kRml, "[gamic back swipe]");
        if (!doc)
        {
            return;
        }
        back_doc_ = doc;
    }
    if (shown <= 0)
    {
        if (doc->IsVisible())
        {
            doc->Hide();
        }
        return;
    }
    if (!doc->IsVisible())
    {
        doc->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    }
    doc->PullToFront();
    Rml::Element* disc = doc->GetElementById("disc");
    if (!disc)
    {
        return;
    }
    const float dp = ctx->GetDensityIndependentPixelRatio();
    const float size = 52 * dp;
    const float py = at.y * scale_;
    // it slides out of the edge with the drag (fully out at a third of the way), then creeps along
    const float x =
        safe_[0] * scale_ - size + std::min(1.0f, progress * 3.0f) * (size + 14 * dp) + progress * 36 * dp;
    disc->SetProperty("left", std::to_string(x) + "px");
    disc->SetProperty("top", std::to_string(py - size * 0.5f) + "px");
    disc->SetProperty("opacity", std::to_string(std::clamp(shown, 0.0f, 1.0f)));
    disc->SetClass("armed", progress >= 1.0f);
}

void UiSystem::begin_tick(double time, Vec2 pointer, bool down)
{
    actions_.clear();
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx)
    {
        return;
    }
    impl_->system.time = time;
    pointer = pointer * scale_; // virtual px -> the context's render pixels
    ctx->ProcessMouseMove(static_cast<int>(pointer.x), static_cast<int>(pointer.y), 0);
    if (down && !pointer_was_down_)
    {
        ctx->ProcessMouseButtonDown(0, 0);
    }
    const bool swallow = drag_scroll_.update(ctx, pointer, down, pointer_was_down_);
    if (!down && pointer_was_down_ && !swallow)
    {
        ctx->ProcessMouseButtonUp(0, 0);
    }
    pointer_was_down_ = down;
    for (int k : keys_in_)
    {
        using KI = Rml::Input::KeyIdentifier;
        static constexpr KI kMap[] = {KI::KI_BACK, KI::KI_DELETE, KI::KI_LEFT, KI::KI_RIGHT, KI::KI_HOME,
                                      KI::KI_END,  KI::KI_RETURN, KI::KI_UP,   KI::KI_DOWN};
        ctx->ProcessKeyDown(kMap[k], 0);
        ctx->ProcessKeyUp(kMap[k], 0);
    }
    if (!text_in_.empty())
    {
        ctx->ProcessTextInput(Rml::String(text_in_));
    }
    for (int n : nav_in_)
    {
        apply_nav(n);
    }
    keys_in_.clear(), text_in_.clear(), nav_in_.clear();
    ctx->Update();
    transitions_.update(ctx, time); // pop-ups (data-attr-show) that changed; leaves that have run
}

void UiSystem::apply_nav(int n)
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx)
    {
        return;
    }
    Rml::Element* focus = ctx->GetFocusElement();
    // a focused element inside a shown document: navigate from it; else focus the first focusable element of
    // the topmost shown document that has one (later documents draw on top)
    const bool usable = focus && focus->GetOwnerDocument() && focus->GetOwnerDocument()->IsVisible() &&
                        focus != focus->GetOwnerDocument() &&
                        focus->GetComputedValues().tab_index() == Rml::Style::TabIndex::Auto &&
                        focus->IsVisible(true);
    if (!usable)
    {
        for (auto it = docs_.rbegin(); it != docs_.rend(); ++it)
        {
            auto* doc = static_cast<Rml::ElementDocument*>(it->element);
            if (!doc || !it->visible || !doc->IsVisible())
            {
                continue;
            }
            Rml::Element* first = doc->FindNextTabElement(doc, true, false);
            while (first && !first->IsVisible(true))
            {
                first = doc->FindNextTabElement(first, true, false);
            }
            if (first && first != doc)
            {
                first->Focus(true);
                first->ScrollIntoView(Rml::ScrollAlignment::Adaptive);
                return;
            }
        }
        return;
    }
    if (n == static_cast<int>(UiNav::Accept))
    {
        focus->Click();
        return;
    }
    using KI = Rml::Input::KeyIdentifier;
    static constexpr KI kMap[] = {KI::KI_UP, KI::KI_DOWN, KI::KI_LEFT, KI::KI_RIGHT};
    ctx->ProcessKeyDown(kMap[n], 0);
    ctx->ProcessKeyUp(kMap[n], 0);
    if (ctx->GetFocusElement() != focus)
    {
        return;
    }
    // no nav rule (or nothing that way): the next / previous focusable element in document order
    auto* doc = focus->GetOwnerDocument();
    const bool forward = n == static_cast<int>(UiNav::Down) || n == static_cast<int>(UiNav::Right);
    Rml::Element* next = doc->FindNextTabElement(focus, forward, true);
    while (next && next != focus && !next->IsVisible(true))
    {
        next = doc->FindNextTabElement(next, forward, true);
    }
    if (next && next != focus && next != doc)
    {
        next->Focus(true);
        next->ScrollIntoView(Rml::ScrollAlignment::Adaptive);
    }
}

bool UiSystem::text_focused() const
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    Rml::Element* e = ctx ? ctx->GetFocusElement() : nullptr;
    if (!e)
    {
        return false;
    }
    if (e->GetTagName() == "textarea")
    {
        return true;
    }
    if (e->GetTagName() != "input")
    {
        return false;
    }
    const Rml::String type = e->GetAttribute<Rml::String>("type", "text");
    return type == "text" || type == "password";
}

// Only the fields whose bytes changed this tick are re-evaluated: dirtying every variable made RmlUi rebuild
// every bound view and re-layout every document each tick (most of a frame's CPU in UI-heavy games).
void UiSystem::end_tick()
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx)
    {
        return;
    }
    Impl& m = *impl_;
    if (m.model && state_)
    {
        const std::vector<uint8_t>& now = *state_;
        if (m.dirty_all || m.last.size() != now.size())
        {
            m.model.DirtyAllVariables();
            m.dirty_all = false;
        }
        else
        {
            for (const BoundField& f : m.bound)
            {
                if (f.offset + f.size <= now.size() &&
                    std::memcmp(now.data() + f.offset, m.last.data() + f.offset, f.size) != 0)
                {
                    m.model.DirtyVariable(f.name);
                }
            }
        }
        m.last = now;
    }
    ctx->Update();
}

void UiSystem::render(double time)
{
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx || docs_.empty())
    {
        return;
    }
    impl_->system.time = time;
    ctx->Render();
}

bool UiSystem::element_center(const std::string& id, Vec2& out, std::string* error)
{
    std::string ids;
    for (const Doc& d : docs_)
    {
        auto* doc = static_cast<Rml::ElementDocument*>(d.element);
        if (!doc)
        {
            continue;
        }
        if (Rml::Element* el = doc->GetElementById(id))
        {
            if (!el->IsVisible(true))
            {
                if (error)
                {
                    *error = "element #" + id + " in " + d.path + " is not visible";
                }
                return false;
            }
            const Rml::Vector2f o = el->GetAbsoluteOffset(Rml::BoxArea::Border);
            const Rml::Vector2f s = el->GetBox().GetSize(Rml::BoxArea::Border);
            const Vec2 px{o.x + s.x * 0.5f, o.y + s.y * 0.5f}; // render pixels; out is virtual px
            out = {px.x / scale_, px.y / scale_};
            // what a real pointer would hit there: another document's full-screen body or an overlay on top
            // swallows the click (pointer-events: none on purely visual layers)
            if (auto* ctx = static_cast<Rml::Context*>(context_))
            {
                Rml::Element* hit = ctx->GetElementAtPoint({px.x, px.y});
                bool ok = false;
                for (Rml::Element* h = hit; h; h = h->GetParentNode())
                {
                    ok = ok || h == el;
                }
                if (!ok)
                {
                    std::string where;
                    for (const Doc& o2 : docs_)
                    {
                        if (hit && o2.element == hit->GetOwnerDocument())
                        {
                            where = o2.path;
                        }
                    }
                    if (error)
                    {
                        *error = "element #" + id + " in " + d.path + " is covered at its centre by " +
                                 (hit ? hit->GetAddress() + (where.empty() ? "" : " in " + where)
                                      : std::string("nothing")) +
                                 ": a real click would not reach it (give purely visual layers "
                                 "pointer-events: none)";
                    }
                    return false;
                }
            }
            return true;
        }
    }
    for (const Doc& d : docs_)
    {
        auto* doc = static_cast<Rml::ElementDocument*>(d.element);
        if (!doc)
        {
            continue;
        }
        Rml::ElementList all;
        doc->QuerySelectorAll(all, "[id]");
        for (Rml::Element* el : all)
        {
            ids += (ids.empty() ? "#" : ", #") + el->GetId();
        }
    }
    if (error)
    {
        *error =
            "no element #" + id + " in any loaded UI document (ids: " + (ids.empty() ? "none" : ids) + ")";
    }
    return false;
}

bool UiSystem::element_rect(const std::string& id_or_selector, float xywh[4])
{
    const std::string id = !id_or_selector.empty() && id_or_selector[0] == '#'
                               ? id_or_selector.substr(1)
                               : id_or_selector; // "#pad" or "pad"
    for (const Doc& d : docs_)
    {
        auto* doc = static_cast<Rml::ElementDocument*>(d.element);
        Rml::Element* el = doc ? doc->GetElementById(id) : nullptr;
        if (!el || !el->IsVisible(true))
        {
            continue;
        }
        const Rml::Vector2f o = el->GetAbsoluteOffset(Rml::BoxArea::Border);
        const Rml::Vector2f s = el->GetBox().GetSize(Rml::BoxArea::Border);
        xywh[0] = o.x / scale_, xywh[1] = o.y / scale_, xywh[2] = s.x / scale_,
        xywh[3] = s.y / scale_; // virtual px
        return true;
    }
    return false;
}

nlohmann::json UiSystem::visible_elements()
{
    nlohmann::json out = nlohmann::json::array();
    auto* ctx = static_cast<Rml::Context*>(context_);
    if (!ctx)
    {
        return out;
    }
    for (int di = ctx->GetNumDocuments() - 1; di >= 0; --di)
    {
        // topmost first
        Rml::ElementDocument* doc = ctx->GetDocument(di);
        if (!doc || !doc->IsVisible())
        {
            continue;
        }
        std::string path;
        for (const Doc& d : docs_)
        {
            if (d.element == doc)
            {
                path = d.path;
            }
        }
        Rml::ElementList all;
        doc->QuerySelectorAll(all, "[id], button, input");
        for (Rml::Element* el : all)
        {
            if (!el->IsVisible(true))
            {
                continue;
            }
            const Rml::Vector2f o = el->GetAbsoluteOffset(Rml::BoxArea::Border),
                                s = el->GetBox().GetSize(Rml::BoxArea::Border);
            if (s.x <= 0 || s.y <= 0)
            {
                continue;
            }
            std::string text;
            std::function<void(Rml::Element*)> gather = [&](Rml::Element* x) {   // the visible text, in order
                if (!x->IsVisible(true)){ return;
}
                if (auto* tx = rmlui_dynamic_cast<Rml::ElementText*>(x)){ text += (text.empty() ? "" : " ") + tx->GetText();
}
                for (int k = 0; k < x->GetNumChildren(); ++k){ gather(x->GetChild(k));
}
            };
            gather(el);
            if (text.size() > 80)
            {
                text = utf8_clean(text.substr(0, 77)) + "..."; // never mid-character
            }
            nlohmann::json e = {{"tag", el->GetTagName()},
                                {"rect",
                                 {std::lround(o.x / scale_), std::lround(o.y / scale_),
                                  std::lround(s.x / scale_), std::lround(s.y / scale_)}},
                                {"document", path}};
            if (!el->GetId().empty())
            {
                e["id"] = el->GetId();
            }
            if (!text.empty())
            {
                e["text"] = text;
            }
            out.push_back(std::move(e));
        }
    }
    return out;
}

nlohmann::json UiSystem::dump()
{
    nlohmann::json docs = nlohmann::json::object();
    nlohmann::json elements = nlohmann::json::object();
    std::unordered_map<std::string, bool> from_shown; // id -> its entry came from a shown document
    for (const Doc& d : docs_)
    {
        auto* doc = static_cast<Rml::ElementDocument*>(d.element);
        docs[d.path] = {{"visible", doc && doc->IsVisible() && !transitions_.leaving(doc)},
                        {"loaded", doc != nullptr}};
        if (!doc)
        {
            continue;
        }
        Rml::ElementList all;
        doc->QuerySelectorAll(all, "[id]");
        for (Rml::Element* el : all)
        {
            // an id used in several documents: the shown document's element wins over hidden ones
            if (auto it = from_shown.find(el->GetId());
                it != from_shown.end() && (!doc->IsVisible() || it->second))
            {
                continue;
            }
            from_shown[el->GetId()] = doc->IsVisible();
            std::string text = el->GetInnerRML();
            if (text.size() > 80)
            {
                text = utf8_clean(text.substr(0, 77)) + "..."; // never mid-character
            }
            bool shown = el->IsVisible(true); // (on its way out: already counts as hidden)
            for (Rml::Element* x = el; x && shown; x = x->GetParentNode())
            {
                shown = !transitions_.leaving(x);
            }
            auto& e = elements[el->GetId()] = {{"visible", shown}, {"text", text}, {"document", d.path}};
            float over = 0;
            const bool stretched = drag_scroll_.stretched(&over) == el;
            const bool across = el->GetScrollWidth() > el->GetClientWidth() + 1.0f &&
                                (el->GetComputedValues().overflow_x() == Rml::Style::Overflow::Auto ||
                                 el->GetComputedValues().overflow_x() == Rml::Style::Overflow::Scroll);
            if (across)
            {
                e["scroll_left"] = el->GetScrollLeft(); // horizontal scroll containers
            }
            if (el->GetScrollHeight() > el->GetClientHeight() + 1.0f || (stretched && !across))
            {
                // vertical ones
                e["scroll_top"] = el->GetScrollTop();
                e["overscroll"] =
                    stretched ? over : 0.0f; // pulled past an end (+ the top, - the bottom), context px
            }
            else if (across)
            {
                e["overscroll"] = stretched ? over : 0.0f; // (+ past the left, - past the right)
            }
        }
    }
    return {{"documents", docs}, {"elements", elements}};
}

void UiSystem::poll_reload()
{
    if (!context_ || docs_.empty())
    {
        return;
    }
    const auto t = newest_mtime((fs::path(assets_dir_) / "ui").string());
    if (t == ui_mtime_)
    {
        return;
    }
    ui_mtime_ = t;
    Rml::Factory::ClearStyleSheetCache();
    Rml::Factory::ClearTemplateCache();
    reload_documents();
    GAMIC_INFO("ui", "UI documents reloaded");
}

std::vector<std::string> UiSystem::take_messages()
{
    std::vector<std::string> out;
    out.swap(impl_->system.messages);
    return out;
}

} // namespace gamic
