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

    // Feed real elapsed time; returns how many ticks to simulate now.
    int advance(double real_dt)
    {
        if (real_dt < 0.0)
        {
            real_dt = 0.0;
        }
        accumulator += real_dt;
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

    // Interpolation factor for rendering between the previous and current tick.
    float alpha() const { return static_cast<float>(accumulator / step); }
};

} // namespace gamic
