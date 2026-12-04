// Drag scrolling for RmlUi scroll containers: see ui_scroll.h.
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
// momentum kept per tick after release (UIScrollView's normal rate, 0.998/ms)
constexpr float kFriction = 0.967f;
constexpr float kStop = 0.3f;    // px per tick below which coasting stops
constexpr float kRubber = 0.55f; // UIScrollView's rubber-band constant: stretch = (1 - 1 / (x c / d + 1)) d
// the spring back, per tick: critically damped at 11 rad/s (60 Hz ticks), like UIScrollView's: no wobble,
// settles in about half a second; coasting into an end overshoots by about its speed over the spring's rate
constexpr float kSpring = (11.0f / 60) * (11.0f / 60);
constexpr float kDamping = 2 * 11.0f / 60;
constexpr float kFling = 1.6f;          // coasting into an end: its speed becomes the bounce's (scaled)
constexpr float kMaxBounce = 0.35f;     // ...at most this share of the container's length
constexpr float kVisibleStretch = 0.5f; // px: a smaller stretch counts as none

// One scroll direction of an element: index 0 is vertical (overflow-y, scroll-top, padding top/bottom,
// height), 1 horizontal (overflow-x, scroll-left, padding left/right, width).
struct Axis
{
    int index = 0;
    bool horizontal() const { return index == 1; }
    float scroll(Rml::Element* element) const
    {
        return horizontal() ? element->GetScrollLeft() : element->GetScrollTop();
    }
    void set_scroll(Rml::Element* element, float value) const
    {
        if (horizontal())
        {
            element->SetScrollLeft(value);
        }
        else
        {
            element->SetScrollTop(value);
        }
    }
    float size(Rml::Element* element) const
    {
        return horizontal() ? element->GetScrollWidth() : element->GetScrollHeight();
    }
    float client(Rml::Element* element) const
    {
        return horizontal() ? element->GetClientWidth() : element->GetClientHeight();
    }
    float along(Vec2 point) const { return horizontal() ? point.x : point.y; }
    Rml::BoxEdge start() const { return horizontal() ? Rml::BoxEdge::Left : Rml::BoxEdge::Top; }
    Rml::BoxEdge end() const { return horizontal() ? Rml::BoxEdge::Right : Rml::BoxEdge::Bottom; }
    Rml::PropertyId pad_start() const
    {
        return horizontal() ? Rml::PropertyId::PaddingLeft : Rml::PropertyId::PaddingTop;
    }
    Rml::PropertyId pad_end() const
    {
        return horizontal() ? Rml::PropertyId::PaddingRight : Rml::PropertyId::PaddingBottom;
    }
    Rml::PropertyId length() const { return horizontal() ? Rml::PropertyId::Width : Rml::PropertyId::Height; }
};

bool scrollable(Rml::Element* element, Axis axis)
{
    const Rml::ComputedValues& values = element->GetComputedValues();
    const auto overflow = axis.horizontal() ? values.overflow_x() : values.overflow_y();
    return (overflow == Rml::Style::Overflow::Auto || overflow == Rml::Style::Overflow::Scroll) &&
           axis.size(element) > axis.client(element) + 1.0f;
}

bool is_control(Rml::Element* element)
{
    // inputs and sliders keep their own drags
    const Rml::String& tag = element->GetTagName();
    return tag == "input" || tag == "select" || tag == "textarea" || tag == "sliderbar" ||
           tag == "slidertrack";
}

// How far the content shows past an end when pulled distance px past it, for a container length px long.
float rubber(float distance, float length)
{
    return length <= 1 ? 0.0f : (1.0f - 1.0f / (distance * kRubber / length + 1.0f)) * length;
}

} // namespace

struct DragScroll::State
{
    Rml::ObserverPtr<Rml::Element>
        element; // the container being dragged, or the one coasting / springing back
    Rml::ObserverPtr<Rml::Element>
        candidates[2]; // on a press: the nearest vertical and horizontal containers
    Axis axis;         // element's axis
    Vec2 start{};
    Vec2 last{};
    float start_scroll = 0;
    float velocity = 0;
    bool pressed = false;
    bool dragging = false;
    bool swallow = false;
    // the stretch past an end: + past the start (the content pulled down / right), - past the end; its spring
    // velocity, and the padding shown for it (added to the container's own, as an inline style)
    float stretch = 0;
    float stretch_velocity = 0;
    float shown_start = 0;
    float shown_end = 0;
    float base_start = 0;
    float base_end = 0;
    bool springing = false;
    // while stretched its length is pinned (a list sized by its content up to a max-height would grow with
    // the padding instead of moving its content), and its own inline values come back afterwards
    float pinned_length = 0;
    bool border_box = false;
    std::optional<Rml::Property> own[3]; // inline padding-start, padding-end, length before the stretch

    bool stretched() const { return std::fabs(stretch) > kVisibleStretch; }

    // the scroll range without the stretch's padding
    float max_scroll(Rml::Element* container) const
    {
        return std::max(0.0f, axis.size(container) - shown_end - axis.client(container));
    }

    // where the content shows now as a scroll position (a stretch past the start is negative), so a finger
    // catching a stretched list mid-bounce takes it from there
    float shown_scroll(Rml::Element* container) const
    {
        if (stretch > 0)
        {
            return -stretch / kRubber;
        }
        if (stretch < 0)
        {
            return max_scroll(container) - stretch / kRubber;
        }
        return axis.scroll(container);
    }

    void remember_container(Rml::Element* container, const Rml::PropertyId (&ids)[3])
    {
        const Rml::Box& box = container->GetBox();
        base_start = box.GetEdge(Rml::BoxArea::Padding, axis.start());
        base_end = box.GetEdge(Rml::BoxArea::Padding, axis.end());
        pinned_length = axis.client(container);
        border_box = container->GetComputedValues().box_sizing() == Rml::Style::BoxSizing::BorderBox;
        for (int i = 0; i < 3; ++i)
        {
            const Rml::Property* property = container->GetLocalProperty(ids[i]);
            own[i] = property ? std::optional<Rml::Property>(*property) : std::nullopt;
        }
    }

    void restore_container(Rml::Element* container, const Rml::PropertyId (&ids)[3])
    {
        for (int i = 0; i < 3; ++i)
        {
            if (own[i])
            {
                container->SetProperty(ids[i], *own[i]);
            }
            else
            {
                container->RemoveProperty(ids[i]);
            }
        }
    }

    // shows the stretch: padding on the end it is pulled past (and, past the far end, scrolled into it), the
    // container's length pinned so only its content moves
    void show(Rml::Element* container)
    {
        const Rml::PropertyId ids[3] = {axis.pad_start(), axis.pad_end(), axis.length()};
        const float past_start = stretch > kVisibleStretch ? stretch : 0.0f;
        const float past_end = stretch < -kVisibleStretch ? -stretch : 0.0f;
        if (past_start == shown_start && past_end == shown_end)
        {
            if (past_end > 0)
            {
                axis.set_scroll(container, max_scroll(container) + past_end);
            }
            return;
        }
        const bool was_shown = shown_start > 0 || shown_end > 0;
        const bool now_shown = past_start > 0 || past_end > 0;
        const float max = max_scroll(container);
        if (!was_shown && now_shown)
        {
            remember_container(container, ids); // the stretch begins
        }
        if (now_shown)
        {
            const float padding_start = base_start + past_start;
            const float padding_end = base_end + past_end;
            const float borders = container->GetBox().GetEdge(Rml::BoxArea::Border, axis.start()) +
                                  container->GetBox().GetEdge(Rml::BoxArea::Border, axis.end());
            const float length = border_box ? pinned_length + borders
                                            : std::max(0.0f, pinned_length - padding_start - padding_end);
            container->SetProperty(ids[0], Rml::Property(padding_start, Rml::Unit::PX));
            container->SetProperty(ids[1], Rml::Property(padding_end, Rml::Unit::PX));
            container->SetProperty(ids[2], Rml::Property(length, Rml::Unit::PX));
        }
        else
        {
            restore_container(container, ids); // the stretch is over
        }
        shown_start = past_start;
        shown_end = past_end;
        if (past_end > 0)
        {
            axis.set_scroll(container,
                            max + past_end); // (laid out this tick: a growing stretch shows a tick late)
        }
    }

    void clear(Rml::Element* container)
    {
        stretch = 0;
        stretch_velocity = 0;
        springing = false;
        if (container)
        {
            show(container);
        }
    }

    // A press: finds the scroll containers under it (catching one still springing back).
    void press(Rml::Context* context, Vec2 pointer)
    {
        Rml::Element* previous = element.get();
        Rml::Element* found[2] = {nullptr, nullptr};
        for (Rml::Element* node = context->GetHoverElement(); node; node = node->GetParentNode())
        {
            if (is_control(node))
            {
                break;
            }
            for (int index = 0; index < 2; ++index)
            {
                const bool bouncing = node == previous && axis.index == index && stretched();
                if (!found[index] && (scrollable(node, Axis{index}) || bouncing))
                {
                    found[index] = node;
                }
            }
        }
        const bool held =
            previous && previous == found[axis.index] && stretched(); // caught mid-bounce: it waits
        if (previous && !held)
        {
            clear(previous);
        }
        if (!held)
        {
            element.reset();
        }
        for (int index = 0; index < 2; ++index)
        {
            candidates[index] =
                found[index] ? found[index]->GetObserverPtr() : Rml::ObserverPtr<Rml::Element>();
        }
        pressed = found[0] || found[1];
        dragging = false;
        swallow = false;
        springing = false;
        velocity = 0;
        stretch_velocity = 0;
        start = pointer;
        last = pointer;
    }

    // Past the slop, the press scrolls the container along the drag's main direction (in points: on a 3x
    // phone 10 px is a finger's wobble as it lands, which would pick the axis at random).
    void try_start_drag(Rml::Context* context, Vec2 pointer)
    {
        const Vec2 moved = pointer - start;
        if (std::max(std::fabs(moved.x), std::fabs(moved.y)) <=
            kSlop * std::max(1.0f, context->GetDensityIndependentPixelRatio()))
        {
            return;
        }
        // the drag's main direction, or the only one that scrolls here (a strip takes a slightly slanted
        // drag)
        int index = std::fabs(moved.x) > std::fabs(moved.y) ? 1 : 0;
        if (!candidates[index] && candidates[1 - index])
        {
            index = 1 - index;
        }
        Rml::Element* container = candidates[index].get();
        if (!container)
        {
            pressed = false; // across a list that only scrolls the other way: leave the press alone
            if (element)
            {
                springing = true; // (and let a held bounce go)
                stretch_velocity = 0;
            }
            return;
        }
        if (Rml::Element* held = element.get(); held && (held != container || axis.index != index))
        {
            clear(held);
            element.reset();
        }
        element = container->GetObserverPtr();
        axis = Axis{index};
        start_scroll = shown_scroll(container);
        start_scroll += axis.along(moved); // the slop already travelled: no jump when it starts following
        dragging = true;
        swallow = true;
        // cancel the press: release it away from every element, then come back for hover
        context->ProcessMouseMove(-100000, -100000, 0);
        context->ProcessMouseButtonUp(0, 0);
        context->ProcessMouseMove(static_cast<int>(pointer.x), static_cast<int>(pointer.y), 0);
    }

    // The content follows the finger, rubber-banding past either end.
    void follow(Rml::Element* container, Vec2 pointer)
    {
        const float travelled = axis.along(pointer) - axis.along(start);
        const float wanted = start_scroll - travelled;
        const float max = max_scroll(container);
        const float length = axis.client(container);
        if (wanted < 0)
        {
            stretch = rubber(-wanted, length);
            axis.set_scroll(container, 0);
        }
        else if (wanted > max)
        {
            stretch = -rubber(wanted - max, length);
        }
        else
        {
            stretch = 0;
            axis.set_scroll(container, wanted);
        }
        show(container);
        // smoothed: a one-tick pause slows it, not stops it
        velocity = 0.5f * velocity + 0.5f * (axis.along(last) - axis.along(pointer));
    }

    // A release: springs back if stretched, else coasts if it was a drag. Returns whether the release must
    // not reach RmlUi.
    bool release(Rml::Element* container)
    {
        const bool swallowed = swallow;
        swallow = false;
        pressed = false;
        if (container && stretched())
        {
            springing = true;
            stretch_velocity = 0;
            velocity = 0;
        }
        else if (!dragging)
        {
            element.reset();
        }
        dragging = false;
        return swallowed;
    }

    // After a drag, the content keeps moving and slows down; running into an end bounces.
    void coast(Rml::Element* container)
    {
        const float max = max_scroll(container);
        const float next = axis.scroll(container) + velocity;
        if (next < 0 || next > max)
        {
            // ran into an end: the rest of its speed stretches it, then it springs back
            axis.set_scroll(container, next < 0 ? 0 : max);
            springing = true;
            stretch = 0;
            stretch_velocity = -velocity * kFling;
            velocity = 0;
            return;
        }
        axis.set_scroll(container, next);
        velocity *= kFriction;
        if (std::fabs(velocity) <= kStop)
        {
            element.reset();
        }
    }

    // The stretch springs back to the end.
    void spring_back(Rml::Element* container)
    {
        stretch_velocity += -kSpring * stretch - kDamping * stretch_velocity;
        stretch += stretch_velocity;
        const float cap = kMaxBounce * axis.client(container);
        if (std::fabs(stretch) > cap)
        {
            stretch = std::copysign(cap, stretch);
            stretch_velocity = 0;
        }
        if (!stretched() && std::fabs(stretch_velocity) < kStop)
        {
            clear(container);
            element.reset();
        }
        else
        {
            show(container);
        }
    }
};

DragScroll::~DragScroll()
{
    delete state_;
}

const Rml::Element* DragScroll::stretched(float* amount) const
{
    if (!state_ || !state_->element || !state_->stretched())
    {
        return nullptr;
    }
    if (amount)
    {
        *amount = state_->stretch;
    }
    return state_->element.get();
}

bool DragScroll::update(Rml::Context* context, Vec2 pointer, bool down, bool was_down)
{
    if (!state_)
    {
        state_ = new State();
    }
    State& state = *state_;
    if (down && !was_down)
    {
        state.press(context, pointer);
        return false;
    }
    if (down && state.pressed && !state.dragging)
    {
        state.try_start_drag(context, pointer);
    }
    Rml::Element* container = state.element.get();
    if (down && container && state.dragging)
    {
        state.follow(container, pointer);
    }
    if (down)
    {
        state.last = pointer;
        return state.swallow;
    }
    if (was_down)
    {
        return state.release(container);
    }
    if (container && !state.springing && std::fabs(state.velocity) > kStop)
    {
        state.coast(container);
    }
    if (container && state.springing)
    {
        state.spring_back(container);
    }
    return state.swallow;
}

} // namespace gamic
