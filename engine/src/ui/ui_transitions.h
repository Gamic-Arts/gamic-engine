#pragma once
// Enter / leave transitions for UI documents and pop-ups, styled in RCSS (docs/UI.md "Transitions").
//
// A document shown with ui_show, or an element whose `show` attribute turns true (`data-attr-show="expr"`:
// like data-if, but animated), starts from its `.ui-enter` style: the class is on for one style pass (with
// transitions off), then removed, so the element's `transition` animates it to its normal style. Hidden
// (ui_show false, or the attribute false), it gets `.ui-leave` and ignores the pointer; it stays shown until
// every transition in it (its own and its descendants', under .ui-leave) has run, then it is hidden (the
// document) or gets display: none (the element). Showing it again meanwhile removes .ui-leave, so it animates
// back. Without such styles a document shows and hides at once, as before. Runs on the UI's clock (simulation
// time): deterministic in scenarios.
#include <vector>

namespace Rml {
class Context;
class Element;
} // namespace Rml

namespace gamic {

class UiTransitions
{
  public:
    UiTransitions();
    ~UiTransitions();
    // a document: shown (with its enter transition) or hidden (after its leave transition)
    void show_document(Rml::Element* doc, bool visible, double now);
    // after the context's update: `show` attributes that changed start enters / leaves; leaves that have run
    // end
    void update(Rml::Context* ctx, double now);
    bool leaving(const Rml::Element* e) const; // shown, on its way out
    void forget();                             // documents closed or reloaded

  private:
    struct Track;
    std::vector<Track>* tracks_;
    Track* find(const Rml::Element* e);
    void enter(Rml::Element* e);
    void leave(Rml::Element* e, bool is_doc, double now);
    void finish(Track& t);
};

} // namespace gamic
