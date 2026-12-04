// Timestamped input events (pointer/touch + actions) delivered to the tick they belong to.
//
// Each event carries the simulation time it happened at (`time`, sub-tick precision). Tick k receives
// the events with time < (k + 1) * dt, plus any whose delivery was forced to tick <= k (scenarios use
// that to emulate hitches: the event arrives late but keeps its true timestamp). Games that judge
// timing (rhythm games) use the timestamp, not the tick that delivered it.
#pragma once

#include <gamic/game_api.h>

#include <cstdint>
#include <limits>
#include <vector>

namespace gamic {

class InputEventQueue
{
public:
    // deliver_tick value meaning "the tick its timestamp falls in"
    static constexpr uint64_t kByTime = std::numeric_limits<uint64_t>::max();

    // Queues an event. deliver_tick forces a later delivery (scenarios emulating a hitch); the event keeps
    // its own time either way.
    void push(const GamicInputEvent& event, uint64_t deliver_tick = kByTime);

    // Moves the events due for tick into current(), ordered by time. music_time_at(time) fills each event's
    // music_time (the song position when it happened).
    template <class MusicTimeAt> void begin_tick(uint64_t tick, double dt, MusicTimeAt music_time_at)
    {
        current_.clear();
        const double end = static_cast<double>(tick + 1) * dt;
        for (size_t i = 0; i < pending_.size();)
        {
            const Pending& pending = pending_[i];
            if (pending.event.time < end || (pending.deliver != kByTime && pending.deliver <= tick))
            {
                current_.push_back(pending.event);
                current_.back().music_time = music_time_at(pending.event.time);
                pending_.erase(pending_.begin() + static_cast<long>(i));
            }
            else
            {
                ++i;
            }
        }
        sort_current();
    }
    // This tick's events, oldest first.
    const std::vector<GamicInputEvent>& current() const { return current_; }

    // How many events wait for a later tick.
    size_t pending() const { return pending_.size(); }
    void clear()
    {
        pending_.clear();
        current_.clear();
    }

private:
    struct Pending
    {
        GamicInputEvent event;
        uint64_t deliver; // a forced delivery tick, or kByTime
    };
    void sort_current();
    std::vector<Pending> pending_;
    std::vector<GamicInputEvent> current_;
};

} // namespace gamic
