#include "ui/ui_scroll.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include <RmlUi/Core.h>
#pragma clang diagnostic pop
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace gamic {

namespace {
constexpr float kSlop = 10;        // px of movement before a press becomes a scroll
constexpr float kFriction = 0.92f; // momentum kept per tick after release
constexpr float kStop = 0.3f;      // px per tick below which coasting stops
constexpr float kRubber = 0.55f;   // UIScrollView's rubber-band constant: stretch = (1 - 1 / (x c / d + 1)) d
constexpr float kSpring = 0.07f, kDamp = 0.45f;   // the spring back, per tick: settles in about a third of a second
constexpr float kFling = 1.4f;     // coasting into an end: its speed becomes the bounce's (scaled)

bool scrollable(Rml::Element* e) {
    const auto o = e->GetComputedValues().overflow_y();
    return (o == Rml::Style::Overflow::Auto || o == Rml::Style::Overflow::Scroll) &&
           e->GetScrollHeight() > e->GetClientHeight() + 1.0f;
}

bool is_control(Rml::Element* e) { // inputs and sliders keep their own drags
    const Rml::String& tag = e->GetTagName();
    return tag == "input" || tag == "select" || tag == "textarea" || tag == "sliderbar" || tag == "slidertrack";
}

float rubber(float x, float d) { return d <= 1 ? 0.0f : (1.0f - 1.0f / (x * kRubber / d + 1.0f)) * d; }

std::string px(float v) { return std::to_string(v) + "px"; }
} // namespace

struct DragScroll::State {
    Rml::ObserverPtr<Rml::Element> el;    // the container under the press, or the one coasting / springing back
    float start_y = 0, scroll0 = 0, last_y = 0, velocity = 0;
    bool dragging = false, swallow = false;
    // the stretch past an end: + past the top (the content pulled down), - past the bottom; its spring velocity,
    // and the padding shown for it (added to the container's own, as an inline style)
    float over = 0, over_v = 0, shown_top = 0, shown_bottom = 0, base_top = 0, base_bottom = 0;
    bool springing = false;
    // while stretched its height is pinned (a list sized by its content up to a max-height would grow with the
    // padding instead of moving its content), and its own inline values come back afterwards
    float client0 = 0;
    bool border_box = false;
    std::optional<Rml::Property> own[3];   // inline padding-top, padding-bottom, height before the stretch

    // the scroll range without the stretch's padding
    float max_scroll(Rml::Element* e) const { return std::max(0.0f, e->GetScrollHeight() - shown_bottom - e->GetClientHeight()); }

    // shows the stretch: padding on the end it is pulled past (and, past the bottom, scrolled into it), the
    // container's height pinned so only its content moves
    void show(Rml::Element* e) {
        static const Rml::PropertyId kIds[3] = {Rml::PropertyId::PaddingTop, Rml::PropertyId::PaddingBottom, Rml::PropertyId::Height};
        const float top = over > 0.5f ? over : 0.0f, bottom = over < -0.5f ? -over : 0.0f;
        if (top == shown_top && bottom == shown_bottom) {
            if (bottom > 0) e->SetScrollTop(max_scroll(e) + bottom);
            return;
        }
        const bool was = shown_top > 0 || shown_bottom > 0, now = top > 0 || bottom > 0;
        const float max = max_scroll(e);
        if (!was && now) {   // the stretch begins: remember the container as it is
            const Rml::Box& box = e->GetBox();
            base_top = box.GetEdge(Rml::BoxArea::Padding, Rml::BoxEdge::Top);
            base_bottom = box.GetEdge(Rml::BoxArea::Padding, Rml::BoxEdge::Bottom);
            client0 = e->GetClientHeight();
            border_box = e->GetComputedValues().box_sizing() == Rml::Style::BoxSizing::BorderBox;
            for (int i = 0; i < 3; ++i) {
                const Rml::Property* p = e->GetLocalProperty(kIds[i]);
                own[i] = p ? std::optional<Rml::Property>(*p) : std::nullopt;
            }
        }
        if (now) {
            const float pt = base_top + top, pb = base_bottom + bottom;
            const float borders = e->GetBox().GetEdge(Rml::BoxArea::Border, Rml::BoxEdge::Top) + e->GetBox().GetEdge(Rml::BoxArea::Border, Rml::BoxEdge::Bottom);
            e->SetProperty("padding-top", px(pt));
            e->SetProperty("padding-bottom", px(pb));
            e->SetProperty("height", px(border_box ? client0 + borders : std::max(0.0f, client0 - pt - pb)));
        } else {   // over: its own values back
            for (int i = 0; i < 3; ++i) {
                if (own[i]) e->SetProperty(kIds[i], *own[i]);
                else e->RemoveProperty(kIds[i]);
            }
        }
        shown_top = top, shown_bottom = bottom;
        if (bottom > 0) e->SetScrollTop(max + bottom);   // (laid out this tick: a growing stretch shows a tick late)
    }
    void clear(Rml::Element* e) {
        over = over_v = 0, springing = false;
        if (e) show(e);
    }
};

DragScroll::~DragScroll() { delete s_; }

const Rml::Element* DragScroll::stretched(float* amount) const {
    if (!s_ || !s_->el || std::fabs(s_->over) < 0.5f) return nullptr;
    if (amount) *amount = s_->over;
    return s_->el.get();
}

bool DragScroll::update(Rml::Context* ctx, Vec2 pointer, bool down, bool was_down) {
    if (!s_) s_ = new State();
    State& s = *s_;
    if (down && !was_down) { // a press: find the scroll container under it (catching one still springing back)
        Rml::Element* prev = s.el.get();
        Rml::Element* found = nullptr;
        for (Rml::Element* e = ctx->GetHoverElement(); e; e = e->GetParentNode()) {
            if (is_control(e)) break;
            if (scrollable(e) || (e == prev && std::fabs(s.over) > 0.5f)) { found = e; break; }
        }
        if (prev && prev != found) s.clear(prev);
        s.el.reset();
        s.dragging = s.swallow = s.springing = false;
        s.velocity = s.over_v = 0;
        if (found) {
            s.el = found->GetObserverPtr();
            s.start_y = s.last_y = pointer.y;
            // a stretched list caught mid-bounce: the finger takes it from where it shows
            s.scroll0 = s.over > 0 ? -s.over / kRubber : s.over < 0 ? s.max_scroll(found) - s.over / kRubber : found->GetScrollTop();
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
            const float want = s.scroll0 - dy, max = s.max_scroll(el), h = el->GetClientHeight();
            if (want < 0) s.over = rubber(-want, h), el->SetScrollTop(0);
            else if (want > max) s.over = -rubber(want - max, h);
            else s.over = 0, el->SetScrollTop(want);
            s.show(el);
            s.velocity = 0.5f * s.velocity + 0.5f * (s.last_y - pointer.y); // smoothed: a one-tick pause slows, not stops
        }
        s.last_y = pointer.y;
        return s.swallow;
    }
    if (!down && was_down) { // release: spring back if stretched, else coast if it was a drag
        const bool swallowed = s.swallow;
        s.swallow = false;
        if (el && std::fabs(s.over) > 0.5f) s.springing = true, s.over_v = 0, s.velocity = 0;
        else if (!s.dragging) s.el.reset();
        s.dragging = false;
        return swallowed;
    }
    if (el && !down && !s.springing && std::fabs(s.velocity) > kStop) { // coasting
        const float max = s.max_scroll(el), next = el->GetScrollTop() + s.velocity;
        if (next < 0 || next > max) {   // ran into an end: the rest of its speed stretches it, then it springs back
            el->SetScrollTop(next < 0 ? 0 : max);
            s.springing = true;
            s.over = 0, s.over_v = -s.velocity * kFling;
            s.velocity = 0;
        } else {
            el->SetScrollTop(next);
            s.velocity *= kFriction;
            if (std::fabs(s.velocity) <= kStop) s.el.reset();
        }
    }
    if (el && !down && s.springing) {   // the spring back to the end
        s.over_v += -kSpring * s.over - kDamp * s.over_v;
        s.over += s.over_v;
        if (std::fabs(s.over) < 0.5f && std::fabs(s.over_v) < kStop) s.clear(el), s.el.reset();
        else s.show(el);
    }
    return s.swallow;
}

} // namespace gamic
