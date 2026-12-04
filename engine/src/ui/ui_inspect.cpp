// UiSystem's inspection side, for scenarios and agents: where an element is, what is visible, and a dump of
// every document and identified element (see ui_system.h).
#include "ui/ui_system.h"

#include "world/serialize.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything" // third-party headers
#include <RmlUi/Core.h>
#pragma clang diagnostic pop
#include <nlohmann/json.hpp>

#include <cmath>
#include <unordered_map>

namespace gamic {
namespace {

constexpr size_t kMaxText = 80; // characters of an element's text in dumps

std::string shorten(const std::string& text)
{
    return text.size() > kMaxText ? utf8_clean(text.substr(0, kMaxText - 3)) + "..."
                                  : text; // never mid-character
}

// The visible text under an element, in document order, separated by spaces.
void gather_text(Rml::Element* element, std::string& text)
{
    if (!element->IsVisible(true))
    {
        return;
    }
    if (auto* text_element = rmlui_dynamic_cast<Rml::ElementText*>(element))
    {
        text += (text.empty() ? "" : " ") + text_element->GetText();
    }
    for (int i = 0; i < element->GetNumChildren(); ++i)
    {
        gather_text(element->GetChild(i), text);
    }
}

bool scrolls(const Rml::Style::Overflow overflow)
{
    return overflow == Rml::Style::Overflow::Auto || overflow == Rml::Style::Overflow::Scroll;
}

} // namespace

std::string UiSystem::document_path(const Rml::Element* document) const
{
    for (const Doc& doc : docs_)
    {
        if (doc.element == document)
        {
            return doc.path;
        }
    }
    return {};
}

std::string UiSystem::known_ids() const
{
    std::string ids;
    for (const Doc& doc : docs_)
    {
        auto* document = static_cast<Rml::ElementDocument*>(doc.element);
        if (!document)
        {
            continue;
        }
        Rml::ElementList all;
        document->QuerySelectorAll(all, "[id]");
        for (Rml::Element* element : all)
        {
            ids += (ids.empty() ? "#" : ", #") + element->GetId();
        }
    }
    return ids;
}

bool UiSystem::element_center(const std::string& id, Vec2& out, std::string* error)
{
    auto fail = [&](const std::string& message)
    {
        if (error)
        {
            *error = message;
        }
        return false;
    };
    for (const Doc& doc : docs_)
    {
        auto* document = static_cast<Rml::ElementDocument*>(doc.element);
        Rml::Element* element = document ? document->GetElementById(id) : nullptr;
        if (!element)
        {
            continue;
        }
        if (!element->IsVisible(true))
        {
            return fail("element #" + id + " in " + doc.path + " is not visible");
        }
        const Rml::Vector2f offset = element->GetAbsoluteOffset(Rml::BoxArea::Border);
        const Rml::Vector2f size = element->GetBox().GetSize(Rml::BoxArea::Border);
        const Vec2 center{offset.x + size.x * 0.5f,
                          offset.y + size.y * 0.5f}; // render pixels; out is virtual px
        out = {center.x / scale_, center.y / scale_};
        const std::string cover = covering(element, center);
        if (!cover.empty())
        {
            return fail("element #" + id + " in " + doc.path + " is covered at its centre by " + cover +
                        ": a real click would not reach it (give purely visual layers pointer-events: none)");
        }
        return true;
    }
    const std::string ids = known_ids();
    return fail("no element #" + id + " in any loaded UI document (ids: " + (ids.empty() ? "none" : ids) +
                ")");
}

// What a real pointer would hit at point (render px) instead of element: another document's full-screen body
// or an overlay on top swallows the click (pointer-events: none on purely visual layers). Empty when the
// element (or one inside it) is hit.
std::string UiSystem::covering(Rml::Element* element, Vec2 point) const
{
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context)
    {
        return {};
    }
    Rml::Element* hit = context->GetElementAtPoint({point.x, point.y});
    for (Rml::Element* node = hit; node; node = node->GetParentNode())
    {
        if (node == element)
        {
            return {};
        }
    }
    if (!hit)
    {
        return "nothing";
    }
    const std::string where = document_path(hit->GetOwnerDocument());
    return hit->GetAddress() + (where.empty() ? "" : " in " + where);
}

bool UiSystem::element_rect(const std::string& id_or_selector, float xywh[4])
{
    const bool selector = !id_or_selector.empty() && id_or_selector[0] == '#'; // "#pad" or "pad"
    const std::string id = selector ? id_or_selector.substr(1) : id_or_selector;
    for (const Doc& doc : docs_)
    {
        auto* document = static_cast<Rml::ElementDocument*>(doc.element);
        Rml::Element* element = document ? document->GetElementById(id) : nullptr;
        if (!element || !element->IsVisible(true))
        {
            continue;
        }
        const Rml::Vector2f offset = element->GetAbsoluteOffset(Rml::BoxArea::Border);
        const Rml::Vector2f size = element->GetBox().GetSize(Rml::BoxArea::Border);
        xywh[0] = offset.x / scale_; // virtual px
        xywh[1] = offset.y / scale_;
        xywh[2] = size.x / scale_;
        xywh[3] = size.y / scale_;
        return true;
    }
    return false;
}

nlohmann::json UiSystem::visible_elements()
{
    nlohmann::json out = nlohmann::json::array();
    auto* context = static_cast<Rml::Context*>(context_);
    if (!context)
    {
        return out;
    }
    for (int index = context->GetNumDocuments() - 1; index >= 0; --index) // topmost first
    {
        Rml::ElementDocument* document = context->GetDocument(index);
        if (!document || !document->IsVisible())
        {
            continue;
        }
        const std::string path = document_path(document);
        Rml::ElementList all;
        document->QuerySelectorAll(all, "[id], button, input");
        for (Rml::Element* element : all)
        {
            if (element->IsVisible(true))
            {
                add_visible(element, path, out);
            }
        }
    }
    return out;
}

// One entry of visible_elements: tag, rect (virtual px), document, and id and text when it has them.
void UiSystem::add_visible(Rml::Element* element, const std::string& path, nlohmann::json& out) const
{
    const Rml::Vector2f offset = element->GetAbsoluteOffset(Rml::BoxArea::Border);
    const Rml::Vector2f size = element->GetBox().GetSize(Rml::BoxArea::Border);
    if (size.x <= 0 || size.y <= 0)
    {
        return;
    }
    std::string text;
    gather_text(element, text);
    nlohmann::json entry = {{"tag", element->GetTagName()},
                            {"rect",
                             {std::lround(offset.x / scale_), std::lround(offset.y / scale_),
                              std::lround(size.x / scale_), std::lround(size.y / scale_)}},
                            {"document", path}};
    if (!element->GetId().empty())
    {
        entry["id"] = element->GetId();
    }
    if (!text.empty())
    {
        entry["text"] = shorten(text);
    }
    out.push_back(std::move(entry));
}

nlohmann::json UiSystem::dump()
{
    nlohmann::json documents = nlohmann::json::object();
    nlohmann::json elements = nlohmann::json::object();
    std::unordered_map<std::string, bool> from_shown; // id -> its entry came from a shown document
    for (const Doc& doc : docs_)
    {
        auto* document = static_cast<Rml::ElementDocument*>(doc.element);
        documents[doc.path] = {
            {"visible", document && document->IsVisible() && !transitions_.leaving(document)},
            {"loaded", document != nullptr}};
        if (!document)
        {
            continue;
        }
        Rml::ElementList all;
        document->QuerySelectorAll(all, "[id]");
        for (Rml::Element* element : all)
        {
            // an id used in several documents: the shown document's element wins over hidden ones
            if (auto it = from_shown.find(element->GetId());
                it != from_shown.end() && (!document->IsVisible() || it->second))
            {
                continue;
            }
            from_shown[element->GetId()] = document->IsVisible();
            elements[element->GetId()] = dump_element(element, doc.path);
        }
    }
    return {{"documents", documents}, {"elements", elements}};
}

// An element's entry in dump(): whether it shows, its text, and for scroll containers where they are scrolled
// to and how far they are pulled past an end (context px: + past the top / left, - past the bottom / right).
nlohmann::json UiSystem::dump_element(Rml::Element* element, const std::string& path) const
{
    bool shown = element->IsVisible(true); // (on its way out: already counts as hidden)
    for (Rml::Element* node = element; node && shown; node = node->GetParentNode())
    {
        shown = !transitions_.leaving(node);
    }
    nlohmann::json entry = {
        {"visible", shown}, {"text", shorten(element->GetInnerRML())}, {"document", path}};
    float pulled = 0;
    const bool stretched = drag_scroll_.stretched(&pulled) == element;
    const float overscroll = stretched ? pulled : 0.0f;
    const bool across = element->GetScrollWidth() > element->GetClientWidth() + 1.0f &&
                        scrolls(element->GetComputedValues().overflow_x());
    if (across)
    {
        entry["scroll_left"] = element->GetScrollLeft();
    }
    if (element->GetScrollHeight() > element->GetClientHeight() + 1.0f || (stretched && !across))
    {
        entry["scroll_top"] = element->GetScrollTop();
        entry["overscroll"] = overscroll;
    }
    else if (across)
    {
        entry["overscroll"] = overscroll;
    }
    return entry;
}

} // namespace gamic
