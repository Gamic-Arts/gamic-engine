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
    static constexpr uint64_t kByTime = std::numeric_limits<uint64_t>::max();

    void push(const GamicInputEvent& ev, uint64_t deliver_tick = kByTime);
    // Moves the events due for `tick` into current() (time-ordered). `music_time_at(t)` fills music_time.
    template <class MusicTimeAt> void begin_tick(uint64_t tick, double dt, MusicTimeAt music_time_at)
    {
        current_.clear();
        const double end = static_cast<double>(tick + 1) * dt;
        for (size_t i = 0; i < pending_.size();)
        {
            const Pending& p = pending_[i];
            if (p.ev.time < end || (p.deliver != kByTime && p.deliver <= tick))
            {
                current_.push_back(p.ev);
                current_.back().music_time = music_time_at(p.ev.time);
                pending_.erase(pending_.begin() + static_cast<long>(i));
            }
            else
            {
                ++i;
            }
        }
        sort_current();
    }
    const std::vector<GamicInputEvent>& current() const { return current_; }
    size_t pending() const { return pending_.size(); }
    void clear()
    {
        pending_.clear();
        current_.clear();
    }

  private:
    struct Pending
    {
        GamicInputEvent ev;
        uint64_t deliver;
    };
    void sort_current();
    std::vector<Pending> pending_;
    std::vector<GamicInputEvent> current_;
};

} // namespace gamic
