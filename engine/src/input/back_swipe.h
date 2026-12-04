#pragma once
// The back swipe (iOS's interactive pop): a finger that lands at the screen's left edge and drags right goes
// back. Games opt in by binding an action to "Gesture:Back" in input.json (e.g. "back": ["Escape",
// "Gesture:Back"]); the action is pressed for one tick when the swipe completes: dragged past 30% of
// the screen's width, or flicked right fast. Once the drag reads as horizontal the pointer belongs to the
// gesture: the UI's press is cancelled (nothing is clicked, no list scrolls). On Android the system owns the
// edge: "Gesture:Back" is its back button / back gesture instead (SDL's AC Back key). Runs per tick on the
// sampled pointer, so scenarios drive it like any other pointer input.
#include <gamic/math.h>

namespace gamic {

constexpr int kGestureBack = 2000; // the action code of "Gesture:Back" (codes >= 2000 are gestures)

class BackSwipe
{
public:
    // Call once per tick with the sampled pointer (virtual px), whether it is down (and was last tick), the
    // screen's width and its left safe inset. Returns true on the tick a swipe completes.
    bool update(Vec2 pointer, bool down, bool was_down, float width, float safe_left);

    // Whether the pointer belongs to the gesture (the UI must not also act on it).
    bool claimed() const { return state_ == State::Tracking; }

    // How far toward going back the drag is: 0..1 (1: releasing goes back).
    float progress() const { return progress_; }

    // Where the finger is.
    Vec2 at() const { return at_; }

    // The indicator's eased visibility: 0..1.
    float shown() const { return shown_; }

private:
    enum class State
    {
        Idle,
        Candidate,
        Tracking
    };
    void track(Vec2 pointer, float arm_distance);

    State state_ = State::Idle;
    Vec2 start_{};
    Vec2 at_{};
    float progress_ = 0;
    float last_dx_ = 0; // the drag's x offset last tick
    float speed_ = 0;   // smoothed px per tick to the right
    float shown_ = 0;
};

} // namespace gamic
