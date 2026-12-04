#pragma once
// The back swipe (iOS's interactive pop): a finger that lands at the screen's left edge and drags right goes
// back. Games opt in by binding an action to "Gesture:Back" in input.json (e.g. "back": ["Escape",
// "Gesture:Back"]); the action is pressed for one tick when the swipe completes: dragged past kDistance of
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
    // One tick: the sampled pointer (virtual px), whether it is down (and was), the screen's width and its
    // left safe inset. True the tick a swipe completes.
    bool update(Vec2 pointer, bool down, bool was_down, float width, float safe_left);
    bool claimed() const { return state_ == State::Tracking; } // the pointer is the gesture's
    float progress() const { return progress_; }               // 0..1 toward going back (1: armed)
    Vec2 at() const { return at_; }                            // the finger
    float shown() const { return shown_; }                     // the indicator's eased visibility, 0..1

  private:
    enum class State
    {
        Idle,
        Candidate,
        Tracking
    };
    State state_ = State::Idle;
    Vec2 start_{}, at_{};
    float progress_ = 0, last_dx_ = 0, speed_ = 0, shown_ = 0;
};

} // namespace gamic
