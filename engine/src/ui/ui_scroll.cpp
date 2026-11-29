#include "ui/ui_scroll.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include <RmlUi/Core.h>
#pragma clang diagnostic pop
#include <cmath>

namespace gamic {

namespace {
constexpr float kSlop = 10;       // px of movement before a press becomes a scroll
constexpr float kFriction = 0.92f; // momentum kept per tick after release
constexpr float kStop = 0.3f;     // px per tick below which coasting stops

bool scrollable(Rml::Element* e) {
    const auto o = e->GetComputedValues().overflow_y();
    return (o == Rml::Style::Overflow::Auto || o == Rml::Style::Overflow::Scroll) &&
           e->GetScrollHeight() > e->GetClientHeight() + 1.0f;
}

bool is_control(Rml::Element* e) { // inputs and sliders keep their own drags
    const Rml::String& tag = e->GetTagName();
    return tag == "input" || tag == "select" || tag == "textarea" || tag == "sliderbar" || tag == "slidertrack";
}
} // namespace

struct DragScroll::State {
    Rml::ObserverPtr<Rml::Element> el;    // the container under the press, or the one coasting
    float start_y = 0, scroll0 = 0, last_y = 0, velocity = 0;
    bool dragging = false, swallow = false;
};

DragScroll::~DragScroll() { delete s_; }

bool DragScroll::update(Rml::Context* ctx, Vec2 pointer, bool down, bool was_down) {
    if (!s_) s_ = new State();
    State& s = *s_;
    if (down && !was_down) { // a press: find the scroll container under it
        s.el.reset();
        s.dragging = s.swallow = false;
        s.velocity = 0;
        for (Rml::Element* e = ctx->GetHoverElement(); e; e = e->GetParentNode()) {
            if (is_control(e)) break;
            if (scrollable(e)) {
                s.el = e->GetObserverPtr();
                s.start_y = s.last_y = pointer.y;
                s.scroll0 = e->GetScrollTop();
                break;
            }
        }
        return false;
    }
    Rml::Element* el = s.el.get();
    if (down && el) {
        const float dy = pointer.y - s.start_y;
        if (!s.dragging && std::fabs(dy) > kSlop) {
            s.dragging = s.swallow = true;
            // cancel the press: release it away from every element, then come back for hover
            ctx->ProcessMouseMove(-100000, -100000, 0);
            ctx->ProcessMouseButtonUp(0, 0);
            ctx->ProcessMouseMove(static_cast<int>(pointer.x), static_cast<int>(pointer.y), 0);
        }
        if (s.dragging) {
            el->SetScrollTop(s.scroll0 - dy);
            s.velocity = 0.5f * s.velocity + 0.5f * (s.last_y - pointer.y); // smoothed: a one-tick pause slows, not stops
        }
        s.last_y = pointer.y;
        return s.swallow;
    }
    if (!down && was_down) { // release: coast if it was a drag
        const bool swallowed = s.swallow;
        s.swallow = false;
        if (!s.dragging) s.el.reset();
        s.dragging = false;
        return swallowed;
    }
    if (el && !down && std::fabs(s.velocity) > kStop) { // coasting
        el->SetScrollTop(el->GetScrollTop() + s.velocity);
        s.velocity *= kFriction;
        if (std::fabs(s.velocity) <= kStop) s.el.reset();
    }
    return s.swallow;
}

} // namespace gamic
