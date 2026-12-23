// RmlUi documents on the engine: setup, documents, the "game" data model, per-tick input and drawing (see
// ui_system.h). Bridges to the renderer: ui_bridges.cpp. Inspection for scenarios: ui_inspect.cpp.
#include "ui/ui_system.h"

#include "assets/assets.h"
#include "core/i18n.h"
#include "core/log.h"
#include "render/renderer.h"
#include "ui/ui_bridges.h"
#include "ui/ui_model.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace gamic {
namespace fs = std::filesystem;

namespace {

void copy_text(char* dst, size_t capacity, const std::string& text)
{
    std::strncpy(dst, text.c_str(), capacity - 1);
    dst[capacity - 1] = '\0';
}

std::filesystem::file_time_type newest_mtime(const std::string& dir)
{
    std::filesystem::file_time_type newest{};
    std::error_code ignored;
    for (auto it = fs::recursive_directory_iterator(dir, ignored);
         !ignored && it != fs::recursive_directory_iterator(); it.increment(ignored))
    {
        if (it->is_regular_file(ignored))
        {
            newest = std::max(newest, it->last_write_time(ignored));
        }
    }
    return newest;
}

Rml::ElementDocument* as_document(void* element)
{
    return static_cast<Rml::ElementDocument*>(element);
}

void press_key(Rml::Context* context, Rml::Input::KeyIdentifier key)
{
    context->ProcessKeyDown(key, 0);
    context->ProcessKeyUp(key, 0);
}

// The back swipe's indicator: an engine document above the game's, pointer-events none, drawn only.
const char* const kBackSwipeRml = R"(<rml><head><style>
    body { position: absolute; left: 0; top: 0; width: 100%; height: 100%; pointer-events: none; z-index: 10000; }
    #disc { position: absolute; width: 52dp; height: 52dp; border-radius: 26dp; background-color: #1d1822d9;
            border: 2dp #ffffff40; pointer-events: none; }
    #disc.armed { background-color: #fffffff2; border-color: #ffffff; }
    .bar { position: absolute; left: 17dp; width: 17dp; height: 4dp; border-radius: 2dp; background-color: #ffffff; }
    #disc.armed .bar { background-color: #1d1822; }
    #c1 { top: 18dp; transform: rotate(-45deg); }
    #c2 { top: 28dp; transform: rotate(45deg); }
</style></head><body><div id="disc"><div class="bar" id="c1"></div><div class="bar" id="c2"></div></div></body></rml>)";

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
    std::copy(insets, insets + 4, safe_area_);
    impl_->dirty_all = true;
}

void UiSystem::resize(int width, int height)
{
    width_ = width;
    height_ = height;
    if (context_)
    {
        static_cast<Rml::Context*>(context_)->SetDimensions(
            Rml::Vector2i(static_cast<int>(std::lround(static_cast<float>(width) * scale_)),
                          static_cast<int>(std::lround(static_cast<float>(height) * scale_))));
    }
}

void UiSystem::set_scale(float scale)
{
    if (std::fabs(scale - scale_) < 1e-3f)
    {
        return;
    }
    scale_ = scale;
    if (auto* context = static_cast<Rml::Context*>(context_))
    {
        context->SetDensityIndependentPixelRatio(scale * text_scale_);
    }
    resize(width_, height_);
}

void UiSystem::set_text_scale(float scale)
{
    scale = std::clamp(scale, 0.75f, 1.5f);
    if (std::fabs(scale - text_scale_) < 1e-3f)
    {
        return;
    }
    text_scale_ = scale;
    if (auto* context = static_cast<Rml::Context*>(context_))
    {
        context->SetDensityIndependentPixelRatio(scale_ * text_scale_);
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
    load_fonts(assets_dir);
    width_ = width;
    height_ = height;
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

// Every font under assets/fonts is available to documents by its family name.
void UiSystem::load_fonts(const std::string& assets_dir)
{
    std::error_code ignored;
    for (auto it = fs::recursive_directory_iterator(fs::path(assets_dir) / "fonts", ignored);
         !ignored && it != fs::recursive_directory_iterator(); it.increment(ignored))
    {
        const std::string extension = it->path().extension().string();
        if (extension != ".ttf" && extension != ".otf")
        {
            continue;
        }
        std::ifstream file(it->path(), std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const FontInfo info = font_info(bytes);
        const std::string relative = fs::relative(it->path(), assets_dir, ignored).generic_string();
        const bool fallback =
            std::find(fallback_fonts_.begin(), fallback_fonts_.end(), relative) != fallback_fonts_.end();
        impl_->font_data.push_back(std::move(bytes));
        const auto& data = impl_->font_data.back();
        if (Rml::LoadFontFace(Rml::Span<const Rml::byte>(data.data(), data.size()), info.family,
                              info.italic ? Rml::Style::FontStyle::Italic : Rml::Style::FontStyle::Normal,
                              static_cast<Rml::Style::FontWeight>(info.weight), fallback))
        {
            GAMIC_INFO("ui", "font %s: family \"%s\", weight %d%s", it->path().filename().string().c_str(),
                       info.family.c_str(), info.weight, info.italic ? ", italic" : "");
        }
    }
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
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context)
    {
        return;
    }
    state_type_ = type;
    state_ = state;
    // Documents hold the old model: close them, rebuild the model, reload them.
    for (Doc& doc : docs_)
    {
        if (doc.element)
        {
            as_document(doc.element)->Close();
            doc.element = nullptr;
        }
    }
    context->Update(); // finishes closing
    context->RemoveDataModel("game");
    Rml::DataModelConstructor model = context->CreateDataModel("game");
    impl_->defs.clear();
    impl_->bound.clear();
    bind_state_fields(model, *type, state, impl_->defs, impl_->bound);
    impl_->dirty_all = true;
    bind_engine_values(model);
    impl_->model = model.GetModelHandle();
    reload_documents();
}

// What the engine adds to the "game" model: the safe-area insets (e.g. data-style-padding-top="safe_top +
// 'px'") unless the state has fields of the same name, and action(name, args...) for clicks.
void UiSystem::bind_engine_values(Rml::DataModelConstructor& model)
{
    static const char* const kSafe[4] = {"safe_left", "safe_top", "safe_right", "safe_bottom"};
    for (int i = 0; i < 4; ++i)
    {
        const bool taken = std::any_of(state_type_->fields.begin(), state_type_->fields.end(),
                                       [&](const FieldInfo& field) { return field.name == kSafe[i]; });
        if (!taken)
        {
            model.BindFunc(kSafe[i], [this, i](Rml::Variant& value) { value = safe_area_[i]; });
        }
    }
    model.BindEventCallback("action",
                            [this](Rml::DataModelHandle, Rml::Event& event, const Rml::VariantList& args)
    {
        GamicUiAction action{};
        if (!args.empty())
        {
            copy_text(action.name, sizeof(action.name), args[0].Get<Rml::String>());
        }
        if (Rml::Element* element = event.GetCurrentElement())
        {
            copy_text(action.element, sizeof(action.element), element->GetId());
        }
        for (size_t i = 1; i < args.size() && i <= 3; ++i)
        {
            copy_text(action.args[i - 1], sizeof(action.args[0]), args[i].Get<Rml::String>());
        }
        action.arg_count = static_cast<uint32_t>(std::min<size_t>(args.empty() ? 0 : args.size() - 1, 3));
        actions_.push_back(action);
    });
}

void UiSystem::set_i18n(const I18n* i18n)
{
    impl_->system.i18n = i18n;
}

void UiSystem::reload_documents()
{
    auto* context = static_cast<Rml::Context*>(context_);
    for (Doc& doc : docs_)
    {
        if (doc.element)
        {
            as_document(doc.element)->Close();
        }
        doc.element = nullptr;
    }
    transitions_.forget();
    context->Update();
    for (Doc& doc : docs_)
    {
        Rml::ElementDocument* document = context->LoadDocument((fs::path(assets_dir_) / doc.path).string());
        doc.element = document;
        if (document && doc.visible)
        {
            document->Show();
        }
    }
}

uint32_t UiSystem::load(const std::string& path, std::string* error)
{
    auto fail = [&](const std::string& message)
    {
        if (error)
        {
            *error = message;
        }
        return 0u;
    };
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context)
    {
        return fail("UI not initialised");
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
        return fail("UI document \"" + path + "\" not found (looked at " + full + ")");
    }
    Rml::ElementDocument* document = context->LoadDocument(full);
    if (!document)
    {
        return fail("UI document \"" + path + "\" failed to load (see the ui errors above)");
    }
    docs_.push_back({path, document, false});
    return static_cast<uint32_t>(docs_.size());
}

void UiSystem::show(uint32_t document, bool visible)
{
    if (document == 0 || document > docs_.size())
    {
        return;
    }
    Doc& doc = docs_[document - 1];
    Rml::ElementDocument* element = as_document(doc.element);
    // Games call this every tick for every document; Show()/Hide() re-apply the visibility property (RmlUi
    // then re-resolves the document's styles), so only call them when it changes
    if (element && doc.visible == visible)
    {
        const bool shown = element->IsVisible() && !transitions_.leaving(element);
        if (shown == visible)
        {
            return;
        }
    }
    doc.visible = visible;
    if (element)
    {
        transitions_.show_document(element, visible,
                                   impl_->system.time); // (with its enter / leave transition)
    }
    // A hidden document keeps no focus: a text field left focused would go on taking every key as typing
    // (text_focused), so the game's actions would never see the keyboard again
    auto* context = static_cast<Rml::Context*>(context_);
    Rml::Element* focus = context ? context->GetFocusElement() : nullptr;
    if (!visible && element && focus && focus != element && focus->GetOwnerDocument() == element)
    {
        focus->Blur();
    }
}

void UiSystem::clear()
{
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context)
    {
        return;
    }
    for (Doc& doc : docs_)
    {
        if (doc.element)
        {
            as_document(doc.element)->Close();
        }
    }
    docs_.clear();
    transitions_.forget();
    actions_.clear();
    context->Update();
}

void UiSystem::set_back_swipe(float shown, float progress, Vec2 finger)
{
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context || (shown <= 0 && !back_doc_))
    {
        return;
    }
    Rml::ElementDocument* document = as_document(back_doc_);
    if (!document)
    {
        document = context->LoadDocumentFromMemory(kBackSwipeRml, "[gamic back swipe]");
        if (!document)
        {
            return;
        }
        back_doc_ = document;
    }
    if (shown <= 0)
    {
        if (document->IsVisible())
        {
            document->Hide();
        }
        return;
    }
    if (!document->IsVisible())
    {
        document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    }
    document->PullToFront();
    Rml::Element* disc = document->GetElementById("disc");
    if (!disc)
    {
        return;
    }
    const float dp_px = context->GetDensityIndependentPixelRatio();
    const float size = 52 * dp_px;
    const float finger_y = finger.y * scale_;
    // it slides out of the edge with the drag (fully out at a third of the way), then creeps along
    const float x = safe_area_[0] * scale_ - size + std::min(1.0f, progress * 3.0f) * (size + 14 * dp_px) +
                    progress * 36 * dp_px;
    disc->SetProperty("left", std::to_string(x) + "px");
    disc->SetProperty("top", std::to_string(finger_y - size * 0.5f) + "px");
    disc->SetProperty("opacity", std::to_string(std::clamp(shown, 0.0f, 1.0f)));
    disc->SetClass("armed", progress >= 1.0f);
}

void UiSystem::begin_tick(double time, Vec2 pointer, bool down)
{
    actions_.clear();
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context)
    {
        return;
    }
    impl_->system.time = time;
    pointer = pointer * scale_; // virtual px -> the context's render pixels
    context->ProcessMouseMove(static_cast<int>(pointer.x), static_cast<int>(pointer.y), 0);
    if (down && !pointer_was_down_)
    {
        context->ProcessMouseButtonDown(0, 0);
    }
    const bool swallow = drag_scroll_.update(context, pointer, down, pointer_was_down_);
    if (!down && pointer_was_down_ && !swallow)
    {
        context->ProcessMouseButtonUp(0, 0);
    }
    pointer_was_down_ = down;
    apply_keys();
    for (int nav : nav_in_)
    {
        apply_nav(nav);
    }
    nav_in_.clear();
    context->Update();
    transitions_.update(context, time); // pop-ups (data-attr-show) that changed; leaves that have run
}

// The editing keys and text queued since the last tick, to the focused element.
void UiSystem::apply_keys()
{
    auto* context = static_cast<Rml::Context*>(context_);
    using Key = Rml::Input::KeyIdentifier;
    static constexpr Key kKeys[] = {Key::KI_BACK, Key::KI_DELETE, Key::KI_LEFT, Key::KI_RIGHT, Key::KI_HOME,
                                    Key::KI_END,  Key::KI_RETURN, Key::KI_UP,   Key::KI_DOWN}; // by UiKey
    for (int key : keys_in_)
    {
        press_key(context, kKeys[key]);
    }
    if (!text_in_.empty())
    {
        context->ProcessTextInput(Rml::String(text_in_));
    }
    keys_in_.clear();
    text_in_.clear();
}

bool UiSystem::focus_first()
{
    for (auto it = docs_.rbegin(); it != docs_.rend(); ++it) // later documents draw on top
    {
        Rml::ElementDocument* document = as_document(it->element);
        if (!document || !it->visible || !document->IsVisible())
        {
            continue;
        }
        Rml::Element* first = document->FindNextTabElement(document, true, false);
        while (first && !first->IsVisible(true))
        {
            first = document->FindNextTabElement(first, true, false);
        }
        if (first && first != document)
        {
            first->Focus(true);
            first->ScrollIntoView(Rml::ScrollAlignment::Adaptive);
            return true;
        }
    }
    return false;
}

void UiSystem::apply_nav(int nav)
{
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context)
    {
        return;
    }
    Rml::Element* focus = context->GetFocusElement();
    // a focused element inside a shown document: navigate from it; else focus the first focusable element
    Rml::ElementDocument* owner = focus ? focus->GetOwnerDocument() : nullptr;
    const bool usable = owner && owner->IsVisible() && focus != owner &&
                        focus->GetComputedValues().tab_index() == Rml::Style::TabIndex::Auto &&
                        focus->IsVisible(true);
    if (!usable)
    {
        focus_first();
        return;
    }
    if (nav == static_cast<int>(UiNav::Accept))
    {
        focus->Click();
        return;
    }
    using Key = Rml::Input::KeyIdentifier;
    static constexpr Key kKeys[] = {Key::KI_UP, Key::KI_DOWN, Key::KI_LEFT, Key::KI_RIGHT}; // by UiNav
    press_key(context, kKeys[nav]);
    if (context->GetFocusElement() != focus)
    {
        return;
    }
    // no nav rule (or nothing that way): the next / previous focusable element in document order
    const bool forward = nav == static_cast<int>(UiNav::Down) || nav == static_cast<int>(UiNav::Right);
    Rml::Element* next = owner->FindNextTabElement(focus, forward, true);
    while (next && next != focus && !next->IsVisible(true))
    {
        next = owner->FindNextTabElement(next, forward, true);
    }
    if (next && next != focus && next != owner)
    {
        next->Focus(true);
        next->ScrollIntoView(Rml::ScrollAlignment::Adaptive);
    }
}

bool UiSystem::text_focused() const
{
    auto* context = static_cast<Rml::Context*>(context_);
    Rml::Element* focus = context ? context->GetFocusElement() : nullptr;
    if (!focus)
    {
        return false;
    }
    if (focus->GetTagName() == "textarea")
    {
        return true;
    }
    if (focus->GetTagName() != "input")
    {
        return false;
    }
    const Rml::String type = focus->GetAttribute<Rml::String>("type", "text");
    return type == "text" || type == "password";
}

// Only the fields whose bytes changed this tick are re-evaluated: dirtying every variable made RmlUi rebuild
// every bound view and re-layout every document each tick (most of a frame's CPU in UI-heavy games).
void UiSystem::end_tick()
{
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context)
    {
        return;
    }
    Impl& impl = *impl_;
    if (impl.model && state_)
    {
        const std::vector<uint8_t>& now = *state_;
        if (impl.dirty_all || impl.last.size() != now.size())
        {
            impl.model.DirtyAllVariables();
            impl.dirty_all = false;
        }
        else
        {
            for (const BoundField& field : impl.bound)
            {
                if (field.offset + field.size <= now.size() &&
                    std::memcmp(now.data() + field.offset, impl.last.data() + field.offset, field.size) != 0)
                {
                    impl.model.DirtyVariable(field.name);
                }
            }
        }
        impl.last = now;
    }
    context->Update();
}

void UiSystem::render(double time)
{
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context || docs_.empty())
    {
        return;
    }
    impl_->system.time = time;
    context->Render();
}

void UiSystem::poll_reload()
{
    if (!context_ || docs_.empty())
    {
        return;
    }
    const auto newest = newest_mtime((fs::path(assets_dir_) / "ui").string());
    if (newest == ui_mtime_)
    {
        return;
    }
    ui_mtime_ = newest;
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
