#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace tacz::model::tracerdiag {
// Observation only: never feeds back into simulation, visibility or rendering.
struct Budget {
    unsigned remaining=0;
    void arm(unsigned count) { remaining=std::min(count,16u); }
    bool take() { if (!remaining) return false; --remaining; return true; }
};
struct Sample {
    bool emit=false,deltaValid=false;
    double deltaTicks=0,deltaDistance=0,speedPerTick=0;
    glm::dvec3 delta{};
};
struct Shot {
    bool active=false,started=false,previous=false;
    unsigned frames=0,lines=0;
    double previousTick=0;
    glm::dvec3 previousPosition{};
    Sample observe(bool submitted,double tick,glm::dvec3 position) {
        Sample s;
        if (!active || lines>=6 || !std::isfinite(tick)) return s;
        if (previous) {
            s.deltaTicks=tick-previousTick;
            s.delta=position-previousPosition;
            s.deltaDistance=glm::length(s.delta);
            s.deltaValid=s.deltaTicks>1e-6;
            if (s.deltaValid) s.speedPerTick=s.deltaDistance/s.deltaTicks;
        }
        previous=true; previousTick=tick; previousPosition=position;
        if (!started) {
            if (!submitted) return s;
            started=true;
        } else if (++frames%5) return s;
        s.emit=true; ++lines;
        return s;
    }
};
} // namespace tacz::model::tracerdiag
