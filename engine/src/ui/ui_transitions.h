#pragma once
// Enter / leave transitions for UI documents and pop-ups, styled in RCSS (docs/UI.md "Transitions").
//
// A document shown with ui_show, or an element whose `show` attribute turns true (`data-attr-show="expr"`:
// like data-if, but animated), starts from its `.ui-enter` style: the class is applied for one style pass
// with transitions off, then removed, so the element's `transition` animates it to its normal style.
//
// Hidden (ui_show false, or the attribute false), it gets `.ui-leave` and ignores the pointer. It stays shown
// until every transition that class starts in it (its own and its descendants') has run, then the document is
// hidden or the element gets display: none. Showing it again meanwhile removes .ui-leave, so it animates
// back.
//
// Without such styles a document shows and hides at once, as before. Everything runs on the UI's clock
// (simulation time), so it is deterministic in scenarios.
#include <vector>

namespace Rml {
class Context;
class Element;
class ElementDocument;
} // namespace Rml

namespace gamic {

class UiTransitions
{
public:
    UiTransitions();
    ~UiTransitions();
    UiTransitions(const UiTransitions&) = delete;
    UiTransitions& operator=(const UiTransitions&) = delete;

    // Shows a document (starting its enter transition) or hides it (after its leave transition has run).
    // now: the UI clock in seconds.
    void show_document(Rml::Element* document, bool visible, double now);

    // Call after the context's update each tick: starts enters / leaves for `show` attributes that changed
    // and finishes leaves that have run.
    void update(Rml::Context* context, double now);

    // Whether the element is still drawn but on its way out (dumps count it as hidden).
    bool leaving(const Rml::Element* element) const;

    // Drops everything it tracks: call when documents are closed or reloaded.
    void forget();

private:
    struct Track;
    std::vector<Track>* tracks_;

    Track* find(const Rml::Element* element);
    Track& find_or_add(Rml::Element* element, bool is_document, bool shown);
    void update_popups(Rml::ElementDocument* document, double now);
    void enter(Rml::Element* element);
    void leave(Rml::Element* element, bool is_document, double now);
    void cancel_leave(Track& track);
    void finish(Track& track);
};

} // namespace gamic
