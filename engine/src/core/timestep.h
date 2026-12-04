// Fixed-timestep accumulator. The simulation only ever advances in whole `step` increments,
// which is what makes runs deterministic and replayable.
#pragma once

#include <cmath>

namespace gamic {

struct FixedTimestep
{
    double step = 1.0 / 60.0;
    double accumulator = 0.0;
    int max_steps_per_frame = 5; // spiral-of-death guard: drop backlog beyond this

    // Adds real elapsed time (seconds) and returns how many ticks to simulate now.
    int advance(double real_seconds)
    {
        accumulator += real_seconds > 0.0 ? real_seconds : 0.0;
        int steps = 0;
        while (accumulator >= step && steps < max_steps_per_frame)
        {
            accumulator -= step;
            ++steps;
        }
        if (accumulator >= step)
        {
            accumulator = std::fmod(accumulator, step);
        }
        return steps;
    }

    // How far rendering is between the previous tick and the current one: 0..1.
    float alpha() const { return static_cast<float>(accumulator / step); }
};

} // namespace gamic
