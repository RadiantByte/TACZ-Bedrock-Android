#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <glm/glm.hpp>

namespace tacz::model::particleprobe {
inline constexpr char Effect[]="tacz:smoke_probe";
inline constexpr char Token[]="variable.tacz_probe_token";
inline constexpr unsigned Maximum=8;
inline constexpr unsigned ProcessMaximum=64;
inline constexpr uint32_t LastToken=16777215; // exact integer in a Molang float
enum class Mode { Sample, Distance, Range, Stream, TrailTest };
struct Config {
    glm::dvec3 offset{2,1,0},velocity{0},acceleration{0,-.0012,0};
    double life=5,fade=3,spread=.1; // seconds, seconds, blocks/second Gaussian sigma
    unsigned count=4;
    Mode mode=Mode::Sample;
    double sizeScale=1;
};
inline bool unfiltered(Config const& c) { return c.mode==Mode::Distance||c.mode==Mode::Range||c.mode==Mode::TrailTest; }
inline unsigned spacing(Config const& c) { return unfiltered(c)?20:c.mode==Mode::Stream?1:5; }
inline char const* modeName(Config const& c) {
    switch (c.mode) {
    case Mode::Sample: return "sample-gated";
    case Mode::Distance: return "distance-unfiltered";
    case Mode::Range: return "range-unfiltered";
    case Mode::Stream: return "stream-gated";
    case Mode::TrailTest: return "trail-components-unfiltered";
    }
    return "invalid";
}
inline Config rangeConfig(glm::dvec3 direction) {
    Config c; c.mode=Mode::Range; c.offset=direction; c.spread=0; c.acceleration={0,0,0}; c.sizeScale=8; return c;
}
inline Config streamConfig() {
    Config c; c.mode=Mode::Stream; c.offset={0,1,4}; c.velocity={1,0,0};
    c.acceleration={0,0,0}; c.life=2; c.fade=1; c.spread=0; c.count=8; return c;
}
inline Config trailConfig() {
    Config c; c.mode=Mode::TrailTest; c.offset={0,1,4}; c.velocity={0,0,0};
    c.spread=0; c.count=8; return c;
}
inline bool finite(glm::dvec3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
inline bool valid(Config const& c) {
    return finite(c.offset)&&finite(c.velocity)&&finite(c.acceleration)
        && glm::length(c.offset)<=64 && glm::length(c.velocity)<=4 && glm::length(c.acceleration)<=2
        && std::isfinite(c.life)&&c.life>=.25&&c.life<=5
        && std::isfinite(c.fade)&&c.fade>=.05&&c.fade<=c.life
        && std::isfinite(c.spread)&&c.spread>=0&&c.spread<=.25
        && std::isfinite(c.sizeScale)&&c.sizeScale==(c.mode==Mode::Range?8.:1.)
        && (!unfiltered(c)||(glm::length(c.offset)>=.001&&c.count==(c.mode==Mode::TrailTest?8u:4u)))
        && (c.mode==Mode::Sample||c.mode==Mode::Distance||c.mode==Mode::Range||c.mode==Mode::Stream||c.mode==Mode::TrailTest)
        && c.count>=1&&c.count<=Maximum;
}
inline glm::dvec3 velocity(Config const& c,glm::dvec3 gaussian) { return c.velocity+c.spread*gaussian; }
inline double alpha(double age,double life,double fade) {
    return .05+.9*std::clamp((life-age)/fade,0.,1.);
}
inline glm::dvec3 displacement(glm::dvec3 velocity,glm::dvec3 acceleration,double seconds) {
    return velocity*seconds+.5*acceleration*seconds*seconds;
}
inline glm::dvec3 distanceOffset(glm::dvec3 direction,unsigned index) {
    constexpr double distances[]={4,31,33,48};
    return glm::normalize(direction)*distances[std::min(index,3u)];
}
inline glm::dvec3 offset(Config const& c,unsigned index) {
    if (c.mode==Mode::Distance) return distanceOffset(c.offset,index);
    if (c.mode==Mode::Range) {
        constexpr double distances[]={64,96,160,256};
        return glm::normalize(c.offset)*distances[std::min(index,3u)];
    }
    return c.offset;
}
struct Window {
    uint64_t startTick=0;
    int64_t startMs=0;
    unsigned count=0,index=0,spacing=5;
    void arm(uint64_t tick,int64_t ms,unsigned amount,unsigned interval) {
        startTick=tick; startMs=ms; count=amount; index=0; spacing=std::max(1u,interval);
    }
    void clear() { count=0; }
    bool expired(uint64_t tick,int64_t ms) const { return tick-startTick>=200||ms-startMs>=10000; }
    bool due(uint64_t tick,int64_t ms) const {
        return index<count&&!expired(tick,ms)&&tick>=startTick+index*spacing;
    }
};
// CPU wall-time samples, not frame/GPU time or native emitter liveness.
struct Timing {
    unsigned count=0;
    int64_t totalNs=0,maxNs=0;
    void add(int64_t ns) { ns=std::max(int64_t{0},ns); ++count; totalNs+=ns; maxNs=std::max(maxNs,ns); }
    double meanUs() const { return count?double(totalNs)/count/1000.:0.; }
};
// A reservation is a requested emitter, never a claim of native liveness. Both
// clocks must advance: a pause cannot retire budget while native particles sleep.
// Lifecycle cancellation deliberately preserves these scalar reservations.
class Budget {
    struct Lease { uint64_t tick; int64_t ms; };
    std::deque<Lease> leases;
    uint32_t token=0;
public:
    void retire(uint64_t tick,int64_t ms) {
        std::erase_if(leases,[=](Lease const& e){return tick>=e.tick+160&&ms>=e.ms+8000;});
    }
    bool available(unsigned count) const {
        return count>=1&&count<=Maximum&&leases.size()+count<=Maximum&&token<=ProcessMaximum-count;
    }
    uint32_t reserve(uint64_t tick,int64_t ms) {
        if (!available(1)) return 0;
        leases.push_back({tick,ms}); return ++token;
    }
    size_t size() const { return leases.size(); }
    unsigned total() const { return token; }
};
} // namespace tacz::model::particleprobe
