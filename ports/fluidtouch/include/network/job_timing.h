#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

struct JobTiming {
    // Store cumulative planned seconds at equal file offsets during preview.
    static constexpr unsigned steps = 256;
    float seconds[steps + 1] = {};
    unsigned next = 1;
    void sample(double fraction, double elapsed) {
        while (next <= steps && next <= fraction * steps) seconds[next++] = elapsed;
    }
    float fraction(float sent) const {
        if (seconds[steps] <= 0) return -1;
        const float at = std::clamp(sent, 0.f, 1.f) * steps;
        const unsigned i = std::min(unsigned(at), steps - 1);
        return (seconds[i] + (seconds[i+1] - seconds[i]) * (at-i)) / seconds[steps];
    }
    uint32_t last = 0, active = 0, paused = 0, prior = 0;
    bool holding = false;
    void tick(uint32_t now, bool held) {
        (holding ? paused : active) += now - last;
        last = now;
        holding = held;
    }
    uint32_t remaining(float done) const {
        const double base = prior ? prior / 1000. : seconds[steps];
        const double used = active / 1000.;
        if (done < 0 || done >= 1 || base <= 0) return 0;
        // Ease in the observed pace after startup and bound planner lookahead noise.
        const double weight = std::clamp((used - 10) / 60., 0., 1.) * std::min(1., done * 10.);
        const double ratio = done > 0 ? std::clamp(used / (base * done), .25, 4.) : 1;
        const double left = base * (1 + weight * (ratio - 1)) * (1 - done);
        return left > 0 && left < 4294967 ? uint32_t(std::ceil(left)) : 0;
    }
};
