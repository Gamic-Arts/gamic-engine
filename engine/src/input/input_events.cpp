// The timestamped input event queue (see input_events.h).
#include "input/input_events.h"

#include <algorithm>

namespace gamic {

void InputEventQueue::push(const GamicInputEvent& event, uint64_t deliver_tick)
{
    pending_.push_back({event, deliver_tick});
}

void InputEventQueue::sort_current()
{
    std::stable_sort(current_.begin(), current_.end(),
                     [](const GamicInputEvent& a, const GamicInputEvent& b) { return a.time < b.time; });
}

} // namespace gamic
