#include "ui/ui_scroll.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include <RmlUi/Core.h>
#pragma clang diagnostic pop
#include <algorithm>
#include <cmath>
#include <optional>

namespace gamic {

namespace {
constexpr float kSlop = 10; // dp (points) of movement before a press becomes a scroll
constexpr float kFriction =
    0.967f;                   // momentum kept per tick after release (UIScrollView's normal rate, 0.998/ms)
constexpr float kStop = 0.3f; // px per tick below which coasting stops
constexpr float kRubber = 0.55f; // UIScrollView's rubber-band constant: stretch = (1 - 1 / (x c / d + 1)) d
// the spring back, per tick: critically damped at 11 rad/s (60 Hz ticks), like UIScrollView's: no wobble,
// settles in about half a second; coasting into an end overshoots by about its speed over the spring's rate
constexpr float kSpring = (11.0f / 60) * (11.0f / 60), kDamp = 2 * 11.0f / 60;
constexpr float kFling = 1.6f;      // coasting into an end: its speed becomes the bounce's (scaled)
constexpr float kMaxBounce = 0.35f; // ...at most this share of the container's length

// One scroll direction of an element: 0 vertical (overflow-y, scroll-top, padding top/bottom, height),
// 1 horizontal (overflow-x, scroll-left, padding left/right, width)
struct Axis
{
    int a = 0;
    float scroll(Rml::Element* e) const { return a ? e->GetScrollLeft() : e->GetScrollTop(); }
    void set_scroll(Rml::Element* e, float v) const { a ? e->SetScrollLeft(v) : e->SetScrollTop(v); }
    float size(Rml::Element* e) const { return a ? e->GetScrollWidth() : e->GetScrollHeight(); }
    float client(Rml::Element* e) const { return a ? e->GetClientWidth() : e->GetClientHeight(); }
    float along(Vec2 p) const { return a ? p.x : p.y; }
    Rml::BoxEdge start() const { return a ? Rml::BoxEdge::Left : Rml::BoxEdge::Top; }
    Rml::BoxEdge end() const { return a ? Rml::BoxEdge::Right : Rml::BoxEdge::Bottom; }
    Rml::PropertyId pad_start() const
    {
        return a ? Rml::PropertyId::PaddingLeft : Rml::PropertyId::PaddingTop;
    }
    Rml::PropertyId pad_end() const
    {
        return a ? Rml::PropertyId::PaddingRight : Rml::PropertyId::PaddingBottom;
    }
    Rml::PropertyId length() const { return a ? Rml::PropertyId::Width : Rml::PropertyId::Height; }
};

bool scrollable(Rml::Element* e, Axis ax)
{
    const auto o = ax.a ? e->GetComputedValues().overflow_x() : e->GetComputedValues().overflow_y();
    return (o == Rml::Style::Overflow::Auto || o == Rml::Style::Overflow::Scroll) &&
           ax.size(e) > ax.client(e) + 1.0f;
}

bool is_control(Rml::Element* e)
{
    // inputs and sliders keep their own drags
    const Rml::String& tag = e->GetTagName();
    return tag == "input" || tag == "select" || tag == "textarea" || tag == "sliderbar" ||
           tag == "slidertrack";
}

float rubber(float x, float d)
{
    return d <= 1 ? 0.0f : (1.0f - 1.0f / (x * kRubber / d + 1.0f)) * d;
}

} // namespace

struct DragScroll::State
{
    Rml::ObserverPtr<Rml::Element> el; // the container being dragged, or the one coasting / springing back
    Rml::ObserverPtr<Rml::Element>
        cand[2]; // on a press: the nearest vertical and horizontal containers under it
    Axis ax;     // el's axis
    Vec2 start{};
    Vec2 last{};
    float scroll0 = 0;
    float velocity = 0;
    bool pressed = false;
    bool dragging = false;
    bool swallow = false;
    // the stretch past an end: + past the start (the content pulled down / right), - past the end; its spring
    // velocity, and the padding shown for it (added to the container's own, as an inline style)
    float over = 0;
    float over_v = 0;
    float shown_start = 0;
    float shown_end = 0;
    float base_start = 0;
    float base_end = 0;
    bool springing = false;
    // while stretched its length is pinned (a list sized by its content up to a max-height would grow with
    // the padding instead of moving its content), and its own inline values come back afterwards
    float client0 = 0;
    bool border_box = false;
    std::optional<Rml::Property> own[3]; // inline padding-start, padding-end, length before the stretch

    // the scroll range without the stretch's padding
    float max_scroll(Rml::Element* e) const { return std::max(0.0f, ax.size(e) - shown_end - ax.client(e)); }

    // shows the stretch: padding on the end it is pulled past (and, past the far end, scrolled into it), the
    // container's length pinned so only its content moves
    void show(Rml::Element* e)
    {
        const Rml::PropertyId ids[3] = {ax.pad_start(), ax.pad_end(), ax.length()};
        const float lo = over > 0.5f ? over : 0.0f, hi = over < -0.5f ? -over : 0.0f;
        if (lo == shown_start && hi == shown_end)
        {
            if (hi > 0)
            {
                ax.set_scroll(e, max_scroll(e) + hi);
            }
            return;
        }
        const bool was = shown_start > 0 || shown_end > 0, now = lo > 0 || hi > 0;
        const float max = max_scroll(e);
        if (!was && now)
        {
            // the stretch begins: remember the container as it is
            const Rml::Box& box = e->GetBox();
            base_start = box.GetEdge(Rml::BoxArea::Padding, ax.start());
            base_end = box.GetEdge(Rml::BoxArea::Padding, ax.end());
            client0 = ax.client(e);
            border_box = e->GetComputedValues().box_sizing() == Rml::Style::BoxSizing::BorderBox;
            for (int i = 0; i < 3; ++i)
            {
                const Rml::Property* p = e->GetLocalProperty(ids[i]);
                own[i] = p ? std::optional<Rml::Property>(*p) : std::nullopt;
            }
        }
        if (now)
        {
            const float ps = base_start + lo;
            const float pe = base_end + hi;
            const float borders = e->GetBox().GetEdge(Rml::BoxArea::Border, ax.start()) +
                                  e->GetBox().GetEdge(Rml::BoxArea::Border, ax.end());
            e->SetProperty(ids[0], Rml::Property(ps, Rml::Unit::PX));
            e->SetProperty(ids[1], Rml::Property(pe, Rml::Unit::PX));
            e->SetProperty(ids[2],
                           Rml::Property(border_box ? client0 + borders : std::max(0.0f, client0 - ps - pe),
                                         Rml::Unit::PX));
        }
        else
        {
            // over: its own values back
            for (int i = 0; i < 3; ++i)
            {
                if (own[i])
                {
                    e->SetProperty(ids[i], *own[i]);
                }
                else
                {
                    e->RemoveProperty(ids[i]);
                }
            }
        }
        shown_start = lo, shown_end = hi;
        if (hi > 0)
        {
            ax.set_scroll(e, max + hi); // (laid out this tick: a growing stretch shows a tick late)
        }
    }
    void clear(Rml::Element* e)
    {
        over = over_v = 0, springing = false;
        if (e)
        {
            show(e);
        }
    }
};

DragScroll::~DragScroll()
{
    delete s_;
}

const Rml::Element* DragScroll::stretched(float* amount) const
{
    if (!s_ || !s_->el || std::fabs(s_->over) < 0.5f)
    {
        return nullptr;
    }
    if (amount)
    {
        *amount = s_->over;
    }
    return s_->el.get();
}

bool DragScroll::update(Rml::Context* ctx, Vec2 pointer, bool down, bool was_down)
{
    if (!s_)
    {
        s_ = new State();
    }
    State& s = *s_;
    if (down && !was_down)
    {
        // a press: find the scroll containers under it (catching one still springing back)
        Rml::Element* prev = s.el.get();
        Rml::Element* found[2] = {nullptr, nullptr};
        for (Rml::Element* e = ctx->GetHoverElement(); e; e = e->GetParentNode())
        {
            if (is_control(e))
            {
                break;
            }
            for (int a = 0; a < 2; ++a)
            {
                if (!found[a] &&
                    (scrollable(e, Axis{a}) || (e == prev && s.ax.a == a && std::fabs(s.over) > 0.5f)))
                {
                    found[a] = e;
                }
            }
        }
        const bool held =
            prev && prev == found[s.ax.a] && std::fabs(s.over) > 0.5f; // caught mid-bounce: it waits
        if (prev && !held)
        {
            s.clear(prev);
        }
        if (!held)
        {
            s.el.reset();
        }
        for (int a = 0; a < 2; ++a)
        {
            s.cand[a] = found[a] ? found[a]->GetObserverPtr() : Rml::ObserverPtr<Rml::Element>();
        }
        s.pressed = found[0] || found[1];
        s.dragging = s.swallow = s.springing = false;
        s.velocity = s.over_v = 0;
        s.start = s.last = pointer;
        return false;
    }
    if (down && s.pressed && !s.dragging)
    {
        // past the slop: scroll the container along the drag's main direction
        // (in points: on a 3x phone 10 px is a finger's wobble as it lands, which would pick the axis at
        // random)
        const Vec2 d = pointer - s.start;
        if (std::max(std::fabs(d.x), std::fabs(d.y)) >
            kSlop * std::max(1.0f, ctx->GetDensityIndependentPixelRatio()))
        {
            // the drag's main direction, or the only one that scrolls here (a strip takes a slightly slanted
            // drag)
            int a = std::fabs(d.x) > std::fabs(d.y) ? 1 : 0;
            if (!s.cand[a] && s.cand[1 - a])
            {
                a = 1 - a;
            }
            Rml::Element* e = s.cand[a].get();
            if (e)
            {
                if (Rml::Element* held = s.el.get(); held && (held != e || s.ax.a != a))
                {
                    s.clear(held), s.el.reset();
                }
                s.el = e->GetObserverPtr(), s.ax = Axis{a};
                // a stretched list caught mid-bounce: the finger takes it from where it shows
                s.scroll0 = s.over > 0   ? -s.over / kRubber
                            : s.over < 0 ? s.max_scroll(e) - s.over / kRubber
                                         : s.ax.scroll(e);
                s.scroll0 += s.ax.along(d); // the slop already travelled: no jump when it starts following
                s.dragging = s.swallow = true;
                // cancel the press: release it away from every element, then come back for hover
                ctx->ProcessMouseMove(-100000, -100000, 0);
                ctx->ProcessMouseButtonUp(0, 0);
                ctx->ProcessMouseMove(static_cast<int>(pointer.x), static_cast<int>(pointer.y), 0);
            }
            else
            {
                s.pressed = false; // across a list that only scrolls the other way: leave the press alone
                if (s.el)
                {
                    s.springing = true, s.over_v = 0; // (and let a held bounce go)
                }
            }
        }
    }
    Rml::Element* el = s.el.get();
    if (down && el && s.dragging)
    {
        const float dd = s.ax.along(pointer) - s.ax.along(s.start);
        const float want = s.scroll0 - dd;
        const float max = s.max_scroll(el);
        const float len = s.ax.client(el);
        if (want < 0)
        {
            s.over = rubber(-want, len), s.ax.set_scroll(el, 0);
        }
        else if (want > max)
        {
            s.over = -rubber(want - max, len);
        }
        else
        {
            s.over = 0, s.ax.set_scroll(el, want);
        }
        s.show(el);
        s.velocity =
            0.5f * s.velocity +
            0.5f * (s.ax.along(s.last) - s.ax.along(pointer)); // smoothed: a one-tick pause slows, not stops
    }
    if (down)
    {
        s.last = pointer;
        return s.swallow;
    }
    if (was_down)
    {
        // release: spring back if stretched, else coast if it was a drag
        const bool swallowed = s.swallow;
        s.swallow = s.pressed = false;
        if (el && std::fabs(s.over) > 0.5f)
        {
            s.springing = true, s.over_v = 0, s.velocity = 0;
        }
        else if (!s.dragging)
        {
            s.el.reset();
        }
        s.dragging = false;
        return swallowed;
    }
    if (el && !s.springing && std::fabs(s.velocity) > kStop)
    {
        // coasting
        const float max = s.max_scroll(el);
        const float next = s.ax.scroll(el) + s.velocity;
        if (next < 0 || next > max)
        {
            // ran into an end: the rest of its speed stretches it, then it springs back
            s.ax.set_scroll(el, next < 0 ? 0 : max);
            s.springing = true;
            s.over = 0, s.over_v = -s.velocity * kFling;
            s.velocity = 0;
        }
        else
        {
            s.ax.set_scroll(el, next);
            s.velocity *= kFriction;
            if (std::fabs(s.velocity) <= kStop)
            {
                s.el.reset();
            }
        }
    }
    if (el && s.springing)
    {
        // the spring back to the end
        s.over_v += -kSpring * s.over - kDamp * s.over_v;
        s.over += s.over_v;
        const float cap = kMaxBounce * s.ax.client(el);
        if (std::fabs(s.over) > cap)
        {
            s.over = std::copysign(cap, s.over), s.over_v = 0;
        }
        if (std::fabs(s.over) < 0.5f && std::fabs(s.over_v) < kStop)
        {
            s.clear(el), s.el.reset();
        }
        else
        {
            s.show(el);
        }
    }
    return s.swallow;
}

} // namespace gamic
