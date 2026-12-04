// The back swipe gesture (see back_swipe.h).
#include "input/back_swipe.h"

#include <algorithm>
#include <cmath>

namespace gamic {

namespace {
// The edge zone a swipe starts in: this share of the screen width (at least kEdgeMinPx) past the safe inset.
constexpr float kEdgeShare = 0.03f;
constexpr float kEdgeMinPx = 18;
constexpr float kSlopPx = 12;     // movement before the drag reads as horizontal (or not)
constexpr float kArmShare = 0.3f; // dragged this share of the width (at most kArmMaxPx): it goes back
constexpr float kArmMaxPx = 360;
constexpr float kFlickShare =
    0.018f; // a release moving right faster than this share of the width per tick...
constexpr float kFlickMinProgress = 0.3f; // ...after at least this much progress also goes back
constexpr float kHorizontalRatio = 1.2f;  // sideways movement must beat vertical by this much
} // namespace

bool BackSwipe::update(Vec2 pointer, bool down, bool was_down, float width, float safe_left)
{
    const float arm_distance = std::min(kArmMaxPx, kArmShare * std::max(1.0f, width));
    bool fired = false;
    if (down && !was_down)
    {
        // a press: in the edge zone it may be a swipe
        const float edge = safe_left + std::max(kEdgeMinPx, kEdgeShare * width);
        state_ = pointer.x <= edge ? State::Candidate : State::Idle;
        start_ = pointer;
        at_ = pointer;
        progress_ = 0;
        last_dx_ = 0;
        speed_ = 0;
    }
    else if (down && state_ != State::Idle)
    {
        track(pointer, arm_distance);
    }
    else if (!down && was_down)
    {
        // a release: back if armed or flicked
        if (state_ == State::Tracking)
        {
            const bool flicked = speed_ > kFlickShare * width && progress_ >= kFlickMinProgress;
            fired = progress_ >= 1.0f || flicked;
        }
        state_ = State::Idle;
        progress_ = 0;
    }
    // the indicator slides in while tracking, and out over a few ticks after
    const float target = state_ == State::Tracking ? std::min(1.0f, progress_ * 3.0f) : 0.0f;
    shown_ += (target - shown_) * (target > shown_ ? 0.5f : 0.25f);
    if (shown_ < 0.01f)
    {
        shown_ = 0;
    }
    return fired;
}

void BackSwipe::track(Vec2 pointer, float arm_distance)
{
    const float dx = pointer.x - start_.x;
    const float dy = pointer.y - start_.y;
    if (state_ == State::Candidate)
    {
        if (dx > kSlopPx && dx > std::fabs(dy) * kHorizontalRatio)
        {
            state_ = State::Tracking; // sideways: it is ours
        }
        else if (std::fabs(dy) > kSlopPx || dx < -kSlopPx)
        {
            state_ = State::Idle; // a scroll or something else
        }
    }
    if (state_ == State::Tracking)
    {
        speed_ = 0.5f * speed_ + 0.5f * (dx - last_dx_); // smoothed, like the drag scroll's
        progress_ = std::clamp(dx / arm_distance, 0.0f, 1.0f);
    }
    last_dx_ = dx;
    at_ = pointer;
}

} // namespace gamic
