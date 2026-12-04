// Enter / leave transitions for UI documents and pop-ups (see ui_transitions.h for the behavior).
#include "ui/ui_transitions.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include <RmlUi/Core.h>
#pragma clang diagnostic pop
#include <algorithm>
#include <functional>
#include <optional>

namespace gamic {

namespace {
constexpr const char* kEnterClass = "ui-enter";
constexpr const char* kLeaveClass = "ui-leave";

// Calls visit on element and every element below it, parents before children.
void walk(Rml::Element* element, const std::function<void(Rml::Element*)>& visit)
{
    visit(element);
    for (int i = 0; i < element->GetNumChildren(); ++i)
    {
        walk(element->GetChild(i), visit);
    }
}

bool has_transitions(Rml::Element* element)
{
    const Rml::TransitionList* list = element->GetComputedValues().transition();
    return list && !list->none;
}

// Applies pending style changes now, so the next change starts from them.
void update_document(Rml::Element* element)
{
    if (Rml::ElementDocument* document = element->GetOwnerDocument())
    {
        document->UpdateDocument();
    }
}

// The element's own inline value of a property, if it has one (not one it inherits or gets from a style
// sheet).
std::optional<Rml::Property> inline_property(Rml::Element* element, Rml::PropertyId id)
{
    const Rml::Property* property = element->GetLocalProperty(id);
    return property ? std::optional<Rml::Property>(*property) : std::nullopt;
}

// Puts back an inline value saved with inline_property, or removes the property when there was none.
void restore_property(Rml::Element* element, Rml::PropertyId id, const std::optional<Rml::Property>& saved)
{
    if (saved)
    {
        element->SetProperty(id, *saved);
    }
    else
    {
        element->RemoveProperty(id);
    }
}

// Runs change with every transition in element's subtree switched off, so the style change jumps instead of
// animating. RmlUi animates any change on an element that has a `transition`, including the one into
// .ui-enter.
void without_transitions(Rml::Element* element, const std::function<void()>& change)
{
    struct Saved
    {
        Rml::Element* element;
        std::optional<Rml::Property> transition;
    };
    std::vector<Saved> saved;
    walk(element, [&](Rml::Element* child)
    {
        if (has_transitions(child))
        {
            saved.push_back({child, inline_property(child, Rml::PropertyId::Transition)});
            child->SetProperty("transition", "none");
        }
    });
    change();
    update_document(element);
    for (const Saved& entry : saved)
    {
        restore_property(entry.element, Rml::PropertyId::Transition, entry.transition);
    }
    update_document(element);
}

// The current values of every transitioned property in an element's subtree. Comparing them after a class
// change tells which transitions that change starts.
struct Snapshot
{
    struct Item
    {
        Rml::Element* element;
        Rml::PropertyId property;
        float seconds; // how long its transition runs: duration + delay
        Rml::String value;
    };
    std::vector<Item> items;

    static Snapshot of(Rml::Element* root)
    {
        // `transition: all` covers every animatable property; these are the ones UI styles animate
        static const Rml::PropertyId kAnimatable[] = {
            Rml::PropertyId::Opacity, Rml::PropertyId::Transform,
            Rml::PropertyId::Left,    Rml::PropertyId::Top,
            Rml::PropertyId::Right,   Rml::PropertyId::Bottom,
            Rml::PropertyId::Width,   Rml::PropertyId::Height,
            Rml::PropertyId::Color,   Rml::PropertyId::BackgroundColor};
        Snapshot snapshot;
        walk(root, [&](Rml::Element* element)
        {
            if (!has_transitions(element))
            {
                return;
            }
            const Rml::TransitionList* list = element->GetComputedValues().transition();
            for (const Rml::Transition& transition : list->transitions)
            {
                const float seconds = transition.duration + transition.delay;
                auto add = [&](Rml::PropertyId property)
                {
                    snapshot.items.push_back({element, property, seconds, value_of(element, property)});
                };
                if (list->all)
                {
                    for (Rml::PropertyId property : kAnimatable)
                    {
                        add(property);
                    }
                }
                else
                {
                    add(transition.id);
                }
            }
        });
        return snapshot;
    }

    // The longest transition among the properties whose value differs from the snapshot now.
    float longest_changed() const
    {
        float longest = 0;
        for (const Item& item : items)
        {
            if (value_of(item.element, item.property) != item.value)
            {
                longest = std::max(longest, item.seconds);
            }
        }
        return longest;
    }

    static Rml::String value_of(Rml::Element* element, Rml::PropertyId property)
    {
        const Rml::Property* value = element->GetProperty(property);
        return value ? value->ToString() : Rml::String();
    }
};

// Whether a `show` attribute's value means shown: anything but empty, "0" or "false".
bool truthy(const Rml::Variant* value)
{
    if (!value)
    {
        return false;
    }
    const Rml::String text = value->Get<Rml::String>();
    return !(text.empty() || text == "0" || text == "false");
}
} // namespace

// A document or pop-up the transitions know about.
struct UiTransitions::Track
{
    Rml::ObserverPtr<Rml::Element> element;
    bool is_document = false;
    bool shown = false;                          // what the game wants
    bool leaving = false;                        // on its way out
    double leave_end = 0;                        // when the leave transition has run (UI clock, seconds)
    std::optional<Rml::Property> pointer_events; // its inline pointer-events before the leave
};

UiTransitions::UiTransitions() : tracks_(new std::vector<Track>())
{}

UiTransitions::~UiTransitions()
{
    delete tracks_;
}

UiTransitions::Track* UiTransitions::find(const Rml::Element* element)
{
    for (Track& track : *tracks_)
    {
        if (track.element.get() == element)
        {
            return &track;
        }
    }
    return nullptr;
}

UiTransitions::Track& UiTransitions::find_or_add(Rml::Element* element, bool is_document, bool shown)
{
    if (Track* track = find(element))
    {
        return *track;
    }
    tracks_->push_back({element->GetObserverPtr(), is_document, shown, false, 0, std::nullopt});
    return tracks_->back();
}

bool UiTransitions::leaving(const Rml::Element* element) const
{
    for (const Track& track : *tracks_)
    {
        if (track.element.get() == element)
        {
            return track.leaving;
        }
    }
    return false;
}

void UiTransitions::forget()
{
    tracks_->clear();
}

void UiTransitions::enter(Rml::Element* element)
{
    // jump to the .ui-enter style, then drop the class: the transitions animate from there to the normal
    // style
    without_transitions(element, [&] { element->SetClass(kEnterClass, true); });
    element->SetClass(kEnterClass, false);
}

void UiTransitions::leave(Rml::Element* element, bool is_document, double now)
{
    Track& track = find_or_add(element, is_document, false);
    track.pointer_events = inline_property(element, Rml::PropertyId::PointerEvents);
    element->SetProperty("pointer-events", "none"); // something on its way out takes no taps

    // How long the leave takes. Only transitions of properties that .ui-leave changes count: a button's hover
    // fade must not hold up a document that has no leave style. Try the class without animating and compare.
    const Snapshot before = Snapshot::of(element);
    without_transitions(element, [&] { element->SetClass(kLeaveClass, true); });
    const float seconds = before.longest_changed();
    without_transitions(element, [&] { element->SetClass(kLeaveClass, false); });

    element->SetClass(kLeaveClass, true); // now for real, animated
    update_document(element);
    track.leaving = true;
    track.leave_end = now + seconds;
    if (seconds <= 0)
    {
        finish(track);
    }
}

void UiTransitions::cancel_leave(Track& track)
{
    Rml::Element* element = track.element.get();
    track.leaving = false;
    element->SetClass(kLeaveClass, false); // it animates back from wherever the leave got to
    restore_property(element, Rml::PropertyId::PointerEvents, track.pointer_events);
}

void UiTransitions::finish(Track& track)
{
    Rml::Element* element = track.element.get();
    track.leaving = false;
    if (!element)
    {
        return;
    }
    without_transitions(element, [&]
    {
        element->SetClass(kLeaveClass, false);
        restore_property(element, Rml::PropertyId::PointerEvents, track.pointer_events);
        if (track.is_document)
        {
            static_cast<Rml::ElementDocument*>(element)->Hide();
        }
        else
        {
            element->SetProperty("display", "none");
        }
    });
}

void UiTransitions::show_document(Rml::Element* element, bool visible, double now)
{
    auto* document = static_cast<Rml::ElementDocument*>(element);
    Track& track = find_or_add(document, true, false);
    track.shown = visible;
    if (visible)
    {
        if (track.leaving)
        {
            cancel_leave(track);
        }
        else if (!document->IsVisible())
        {
            document->Show();
            enter(document);
        }
    }
    else if (document->IsVisible() && !track.leaving)
    {
        leave(document, true, now);
    }
}

void UiTransitions::update(Rml::Context* context, double now)
{
    for (Track& track : *tracks_)
    {
        if (track.leaving && now >= track.leave_end)
        {
            finish(track);
        }
    }
    for (int i = 0; i < context->GetNumDocuments(); ++i)
    {
        Rml::ElementDocument* document = context->GetDocument(i);
        if (document && document->IsVisible())
        {
            update_popups(document, now);
        }
    }
    std::erase_if(*tracks_, [](const Track& track) { return !track.element; });
}

void UiTransitions::update_popups(Rml::ElementDocument* document, double now)
{
    // pop-ups: elements with a `show` attribute (data-attr-show="expr")
    std::vector<Rml::Element*> popups;
    walk(document, [&](Rml::Element* element)
    {
        if (element != document && element->GetAttribute("show"))
        {
            popups.push_back(element);
        }
    });
    for (Rml::Element* popup : popups)
    {
        const bool want = truthy(popup->GetAttribute("show"));
        Track* track = find(popup);
        if (!track)
        {
            // first seen: take it as it is now, without animating
            find_or_add(popup, false, want);
            if (!want)
            {
                popup->SetProperty("display", "none");
            }
            continue;
        }
        if (want == track->shown)
        {
            continue;
        }
        track->shown = want;
        if (want && track->leaving)
        {
            cancel_leave(*track);
        }
        else if (want)
        {
            popup->RemoveProperty(Rml::PropertyId::Display);
            enter(popup);
        }
        else
        {
            leave(popup, false, now);
        }
    }
}

} // namespace gamic
