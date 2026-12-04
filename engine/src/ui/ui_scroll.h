#pragma once
// Drag scrolling for RmlUi scroll containers (overflow-y or overflow-x auto/scroll): a press inside one that
// moves more than kSlop px scrolls it with the pointer (touch-style; the press is cancelled so nothing is
// clicked), along the drag's main direction (a vertical list inside a horizontal strip, or the reverse, each
// takes its own drags), and it coasts on after release (iOS's deceleration). Past either end it stretches
// like iOS: the content follows the finger with rubber-band resistance, and on release (or when coasting runs
// into an end) it springs back. The stretch is shown by padding the container's start or end while it lasts.
// Runs per tick on the sampled pointer, so it is deterministic and scenarios can drive it ({"pointer": [x,
// y], "down": true} then "move": true).
#include <gamic/math.h>

namespace Rml {
class Context;
class Element;
} // namespace Rml

namespace gamic {

class DragScroll
{
public:
    DragScroll() = default;
    ~DragScroll();
    DragScroll(const DragScroll&) = delete;
    DragScroll& operator=(const DragScroll&) = delete;

    // Call after the pointer move has been sent to the context. Returns true when the pointer's button
    // events must not reach RmlUi this tick (the press became a scroll).
    bool update(Rml::Context* context, Vec2 pointer, bool down, bool was_down);
    // The container stretched past an end now (null if none) and by how much (context px; + past the top,
    // - past the bottom), for dumps.
    const Rml::Element* stretched(float* amount) const;

private:
    struct State;
    State* state_ = nullptr; // lazily created (keeps RmlUi types out of the header)
};

} // namespace gamic
