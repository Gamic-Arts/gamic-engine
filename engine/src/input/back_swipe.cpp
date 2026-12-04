#include "input/back_swipe.h"

#include <algorithm>
#include <cmath>

namespace gamic {

namespace {
constexpr float kEdge =
    0.03f; // the edge zone: this share of the width (at least kEdgeMin px) past the safe inset
constexpr float kEdgeMin = 18;
constexpr float kSlop = 12;       // px of movement before the drag reads as horizontal (or not)
constexpr float kDistance = 0.3f; // dragged this share of the width (at most kDistanceMax px): armed
constexpr float kDistanceMax = 360;
constexpr float kFlick = 0.018f;  // a release moving right faster than this share of the width per tick...
constexpr float kFlickMin = 0.3f; // ...after at least this share of the distance also goes back
} // namespace

bool BackSwipe::update(Vec2 p, bool down, bool was_down, float width, float safe_left)
{
    const float dist = std::min(kDistanceMax, kDistance * std::max(1.0f, width));
    bool fired = false;
    if (down && !was_down)
    { // a press: in the edge zone it may be a swipe
        const float edge = safe_left + std::max(kEdgeMin, kEdge * width);
        state_ = p.x <= edge ? State::Candidate : State::Idle;
        start_ = at_ = p;
        progress_ = last_dx_ = speed_ = 0;
    }
    else if (down && state_ != State::Idle)
    {
        const float dx = p.x - start_.x, dy = p.y - start_.y;
        if (state_ == State::Candidate)
        {
            if (dx > kSlop && dx > std::fabs(dy) * 1.2f)
            {
                state_ = State::Tracking; // sideways: it is ours
            }
            else if (std::fabs(dy) > kSlop || dx < -kSlop)
            {
                state_ = State::Idle; // a scroll or something else
            }
        }
        if (state_ == State::Tracking)
        {
            speed_ = 0.5f * speed_ + 0.5f * (dx - last_dx_); // smoothed, like the drag scroll's
            progress_ = std::clamp(dx / dist, 0.0f, 1.0f);
        }
        last_dx_ = dx;
        at_ = p;
    }
    else if (!down && was_down)
    { // release: back if armed or flicked
        if (state_ == State::Tracking)
        {
            fired = progress_ >= 1.0f || (speed_ > kFlick * width && progress_ >= kFlickMin);
        }
        state_ = State::Idle;
        progress_ = 0;
    }
    // the indicator: in while tracking, out over a few ticks after
    const float want = state_ == State::Tracking ? std::min(1.0f, progress_ * 3.0f) : 0.0f;
    shown_ += (want - shown_) * (want > shown_ ? 0.5f : 0.25f);
    if (shown_ < 0.01f)
    {
        shown_ = 0;
    }
    return fired;
}

} // namespace gamic
