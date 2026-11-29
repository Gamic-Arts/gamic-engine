#pragma once
// Drag scrolling for RmlUi scroll containers (overflow-y auto/scroll): a press inside one that moves more
// than kSlop px scrolls it with the pointer (touch-style; the press is cancelled so nothing is clicked),
// and the list coasts on after release. Runs per tick on the sampled pointer, so it is deterministic and
// scenarios can drive it ({"pointer": [x, y], "down": true} then "move": true).
#include <gamic/math.h>

namespace Rml {
class Context;
}

namespace gamic {

class DragScroll {
public:
    // Call after the pointer move has been sent to the context. Returns true when the pointer's button
    // events must not reach RmlUi this tick (the press became a scroll).
    bool update(Rml::Context* ctx, Vec2 pointer, bool down, bool was_down);

private:
    struct State;
    State* s_ = nullptr; // lazily created (keeps RmlUi types out of the header)
public:
    ~DragScroll();
};

} // namespace gamic
