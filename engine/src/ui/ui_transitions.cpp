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
constexpr const char* kEnter = "ui-enter";
constexpr const char* kLeave = "ui-leave";

void walk(Rml::Element* e, const std::function<void(Rml::Element*)>& f)
{
    f(e);
    for (int i = 0; i < e->GetNumChildren(); ++i)
    {
        walk(e->GetChild(i), f);
    }
}

bool has_transitions(Rml::Element* e)
{
    const Rml::TransitionList* t = e->GetComputedValues().transition();
    return t && !t->none;
}

void update_doc(Rml::Element* e)
{
    if (Rml::ElementDocument* doc = e->GetOwnerDocument())
    {
        doc->UpdateDocument();
    }
}

// Runs f with every transition in e's subtree switched off, so a style change inside it jumps instead of
// animating (RmlUi animates a change whenever the element has a `transition`, including the one into
// .ui-enter)
void without_transitions(Rml::Element* e, const std::function<void()>& f)
{
    struct Saved
    {
        Rml::Element* el;
        std::optional<Rml::Property> own;
    };
    std::vector<Saved> saved;
    walk(e, [&](Rml::Element* x)
    {
        if (!has_transitions(x))
        {
            return;
        }
        const Rml::Property* p = x->GetLocalProperty(Rml::PropertyId::Transition);
        saved.push_back({x, p ? std::optional<Rml::Property>(*p) : std::nullopt});
        x->SetProperty("transition", "none");
    });
    f();
    update_doc(e);
    for (const Saved& s : saved)
    {
        if (s.own)
        {
            s.el->SetProperty(Rml::PropertyId::Transition, *s.own);
        }
        else
        {
            s.el->RemoveProperty(Rml::PropertyId::Transition);
        }
    }
    update_doc(e);
}

// The transitioned properties in e's subtree and their values now
struct Snapshot
{
    struct Item
    {
        Rml::Element* el;
        Rml::PropertyId id;
        float run; // its transition: duration + delay (s)
        Rml::String value;
    };
    std::vector<Item> items;
    static Snapshot of(Rml::Element* e)
    {
        static const Rml::PropertyId kAll[] = {Rml::PropertyId::Opacity, Rml::PropertyId::Transform,
                                               Rml::PropertyId::Left,    Rml::PropertyId::Top,
                                               Rml::PropertyId::Right,   Rml::PropertyId::Bottom,
                                               Rml::PropertyId::Width,   Rml::PropertyId::Height,
                                               Rml::PropertyId::Color,   Rml::PropertyId::BackgroundColor};
        Snapshot s;
        walk(e, [&](Rml::Element* x)
        {
            if (!has_transitions(x))
            {
                return;
            }
            const Rml::TransitionList* list = x->GetComputedValues().transition();
            for (const Rml::Transition& t : list->transitions)
            {
                const float run = t.duration + t.delay;
                auto add = [&](Rml::PropertyId id)
                {
                    const Rml::Property* p = x->GetProperty(id);
                    s.items.push_back({x, id, run, p ? p->ToString() : Rml::String()});
                };
                if (list->all)
                {
                    for (Rml::PropertyId id : kAll)
                    {
                        add(id);
                    }
                }
                else
                {
                    add(t.id);
                }
            }
        });
        return s;
    }
    // the longest transition among the properties that differ in `after` (same elements, restyled)
    float longest_changed() const
    {
        float best = 0;
        for (const Item& i : items)
        {
            const Rml::Property* p = i.el->GetProperty(i.id);
            if ((p ? p->ToString() : Rml::String()) != i.value)
            {
                best = std::max(best, i.run);
            }
        }
        return best;
    }
};

bool truthy(const Rml::Variant* v)
{
    if (!v)
    {
        return false;
    }
    const Rml::String s = v->Get<Rml::String>();
    return !(s.empty() || s == "0" || s == "false");
}
} // namespace

struct UiTransitions::Track
{
    Rml::ObserverPtr<Rml::Element> el;
    bool is_doc = false;
    bool shown = false;                       // what the game wants
    bool leaving = false;                     // on its way out
    double end = 0;                           // when the leave has run
    std::optional<Rml::Property> own_pointer; // its inline pointer-events before the leave
};

UiTransitions::UiTransitions() : tracks_(new std::vector<Track>())
{}
UiTransitions::~UiTransitions()
{
    delete tracks_;
}

UiTransitions::Track* UiTransitions::find(const Rml::Element* e)
{
    for (Track& t : *tracks_)
    {
        if (t.el.get() == e)
        {
            return &t;
        }
    }
    return nullptr;
}

bool UiTransitions::leaving(const Rml::Element* e) const
{
    for (const Track& t : *tracks_)
    {
        if (t.el.get() == e)
        {
            return t.leaving;
        }
    }
    return false;
}

void UiTransitions::forget()
{
    tracks_->clear();
}

void UiTransitions::enter(Rml::Element* e)
{
    // the .ui-enter style without animating into it, then its normal style with: the transitions run from
    // there
    without_transitions(e, [&] { e->SetClass(kEnter, true); });
    e->SetClass(kEnter, false);
}

void UiTransitions::leave(Rml::Element* e, bool is_doc, double now)
{
    Track* t = find(e);
    if (!t)
    {
        tracks_->push_back({e->GetObserverPtr(), is_doc, false, false, 0, std::nullopt});
        t = &tracks_->back();
    }
    const Rml::Property* p = e->GetLocalProperty(Rml::PropertyId::PointerEvents);
    t->own_pointer = p ? std::optional<Rml::Property>(*p) : std::nullopt;
    e->SetProperty("pointer-events", "none"); // a pop-up on its way out takes no taps
    // how long the leave takes: only transitions whose property .ui-leave changes count (a button's hover
    // fade in a document without leave styles must not hold the document up): try the class without
    // animating, compare
    const Snapshot before = Snapshot::of(e);
    float run = 0;
    without_transitions(e, [&] { e->SetClass(kLeave, true); });
    run = before.longest_changed();
    without_transitions(e, [&] { e->SetClass(kLeave, false); });
    e->SetClass(kLeave, true); // now with its transitions
    update_doc(e);
    t->leaving = true;
    t->end = now + run;
    if (run <= 0)
    {
        finish(*t);
    }
}

void UiTransitions::finish(Track& t)
{
    Rml::Element* e = t.el.get();
    t.leaving = false;
    if (!e)
    {
        return;
    }
    without_transitions(e, [&]
    {
        e->SetClass(kLeave, false);
        if (t.own_pointer)
        {
            e->SetProperty(Rml::PropertyId::PointerEvents, *t.own_pointer);
        }
        else
        {
            e->RemoveProperty(Rml::PropertyId::PointerEvents);
        }
        if (t.is_doc)
        {
            static_cast<Rml::ElementDocument*>(e)->Hide();
        }
        else
        {
            e->SetProperty("display", "none");
        }
    });
}

void UiTransitions::show_document(Rml::Element* el, bool visible, double now)
{
    auto* doc = static_cast<Rml::ElementDocument*>(el);
    Track* t = find(doc);
    if (!t)
    {
        tracks_->push_back({doc->GetObserverPtr(), true, false, false, 0, std::nullopt});
        t = &tracks_->back();
    }
    t->shown = visible;
    if (visible)
    {
        if (t->leaving)
        { // back before it was gone: it animates back from where it is
            t->leaving = false;
            doc->SetClass(kLeave, false);
            if (t->own_pointer)
            {
                doc->SetProperty(Rml::PropertyId::PointerEvents, *t->own_pointer);
            }
            else
            {
                doc->RemoveProperty(Rml::PropertyId::PointerEvents);
            }
        }
        else if (!doc->IsVisible())
        {
            doc->Show();
            enter(doc);
        }
    }
    else if (doc->IsVisible() && !t->leaving)
    {
        leave(doc, true, now);
    }
}

void UiTransitions::update(Rml::Context* ctx, double now)
{
    for (Track& t : *tracks_)
    {
        if (t.leaving && now >= t.end)
        {
            finish(t);
        }
    }
    // pop-ups: elements with a `show` attribute (data-attr-show) in the shown documents
    for (int i = 0; i < ctx->GetNumDocuments(); ++i)
    {
        Rml::ElementDocument* doc = ctx->GetDocument(i);
        if (!doc || !doc->IsVisible())
        {
            continue;
        }
        std::vector<Rml::Element*> found;
        walk(doc, [&](Rml::Element* x)
        {
            if (x != doc && x->GetAttribute("show"))
            {
                found.push_back(x);
            }
        });
        for (Rml::Element* x : found)
        {
            const bool want = truthy(x->GetAttribute("show"));
            Track* t = find(x);
            if (!t)
            { // first seen: as it is now, no animation
                tracks_->push_back({x->GetObserverPtr(), false, want, false, 0, std::nullopt});
                if (!want)
                {
                    x->SetProperty("display", "none");
                }
                continue;
            }
            if (want == t->shown)
            {
                continue;
            }
            t->shown = want;
            if (want && t->leaving)
            {
                t->leaving = false;
                x->SetClass(kLeave, false);
                if (t->own_pointer)
                {
                    x->SetProperty(Rml::PropertyId::PointerEvents, *t->own_pointer);
                }
                else
                {
                    x->RemoveProperty(Rml::PropertyId::PointerEvents);
                }
            }
            else if (want)
            {
                x->RemoveProperty(Rml::PropertyId::Display);
                enter(x);
            }
            else
            {
                leave(x, false, now);
            }
        }
    }
    std::erase_if(*tracks_, [](const Track& t) { return !t.el; });
}

} // namespace gamic
