#pragma once

#include "model/AmmoVisual.h"
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace tacz::model::campfiretrail {
// Set false and rebuild the client to restore the native enum route.
inline constexpr bool Enabled=true;
// Owning-client aggregate campfire request leases (named plus observed native
// fallback appends), NOT native live particles. Adjust here and rebuild client.
// Keep a finite bound: native occupancy/reclamation is unread, and rapid fire or
// multiple shooters must not accumulate unbounded requests. 6000 allows ~10 RPG
// flights (~600 requests each) to overlap; it is not a performance guarantee.
inline constexpr unsigned Maximum=6000;
inline constexpr int MaximumLifeTicks=1200; // Reject, never clamp: at most 60 simulation seconds.
inline constexpr uint32_t LastToken=16777215;
inline constexpr char Effect[]="tacz:trail_campfire_signal_smoke";
inline constexpr char Token[]="variable.tacz_trail_token";
inline constexpr char Resource[]="particles/tacz/trail_campfire_signal_smoke.particle.json";
enum class Route { Native, Named, Skip };
// Window totals include every submit exit (success/drop/preparation failure),
// while API timings remain separate. Finish tick before a window is reported.
struct SubmitCosts {
    uint64_t calls=0,totalNs=0,maxNs=0,tickNs=0,peakTickNs=0;
    void add(uint64_t ns) {
        ++calls; totalNs+=ns; maxNs=std::max(maxNs,ns); tickNs+=ns;
        peakTickNs=std::max(peakTickNs,tickNs);
    }
    void finishTick() { tickNs=0; }
};
template<class Now,class Record> class SubmitTimer {
    Now now;
    Record record;
    uint64_t start;
public:
    SubmitTimer(Now clock,Record sink):now(clock),record(sink),start(now()) {}
    ~SubmitTimer() { record(now()-start); }
    SubmitTimer(SubmitTimer const&)=delete;
    SubmitTimer& operator=(SubmitTimer const&)=delete;
};
struct PreparationScope {
    uint64_t world=0,pack=0;
    uintptr_t client=0,level=0;
    int dimension=0;
    bool valid() const { return world && client && level; }
    friend bool operator==(PreparationScope const&,PreparationScope const&)=default;
};
// Only the owning tick runs native preparation, outside the observer lock.
// A reset/reload invalidates both successful and failed in-flight completions.
class Preparation {
    enum class Phase { Idle, Preparing, Ready, Failed };
    Phase phase=Phase::Idle;
    PreparationScope scope;
    uint64_t generation=0;
    bool loading=false;
public:
    uint64_t epoch() const { return generation; }
    bool reloading() const { return loading; }
    bool ready() const { return !loading && phase==Phase::Ready; }
    bool failed() const { return phase==Phase::Failed; }
    void clear() { ++generation; phase=Phase::Idle; scope={}; } // preserve reload exclusion
    void reload(bool inProgress) { clear(); loading=inProgress; }
    std::optional<uint64_t> begin(PreparationScope current,bool allowed=true) {
        if (!allowed || loading || !current.valid()) return {};
        if (!(current==scope)) { clear(); scope=current; }
        if (phase!=Phase::Idle) return {};
        phase=Phase::Preparing; return generation;
    }
    bool finish(uint64_t ticket,PreparationScope current,bool success) {
        if (ticket!=generation || loading || phase!=Phase::Preparing) return false;
        if (!(scope==current)) { clear(); return false; }
        phase=success ? Phase::Ready : Phase::Failed; return true;
    }
};
// ResourcePack::getResource asserts resourceStream.empty() on Windows. Both
// successful reads and failed/partial reads may leave bytes; always clear at
// the actual native call boundary, including when reusing a buffer for textures.
template<typename Loader> bool readResource(std::string& bytes,Loader&& loader) {
    bytes.clear();
    return std::forward<Loader>(loader)(bytes);
}
inline bool matches(std::string_view kind) {
    return kind=="campfire_signal_smoke" || kind=="minecraft:campfire_signal_smoke";
}
inline bool validLife(int ticks) { return ticks>0 && ticks<=MaximumLifeTicks; }
inline Route route(std::string_view kind,int ticks,bool enabled=Enabled,bool failed=false) {
    if (!matches(kind)) return Route::Native;
    if (!validLife(ticks)) return Route::Skip;
    return enabled && !failed ? Route::Named : Route::Native;
}
struct Parameters { glm::dvec3 velocity; double life; };
inline bool validPosition(glm::dvec3 position) {
    for (int i=0;i<3;++i) if (!std::isfinite(position[i]) || std::abs(position[i])>std::numeric_limits<float>::max()) return false;
    return true;
}
inline std::optional<Parameters> parameters(glm::dvec3 velocity,int ticks,int ageOffsetTicks=0) {
    if (!validLife(ticks) || ageOffsetTicks<0 || ageOffsetTicks>=ticks) return {};
    velocity*=20.;
    for (int i=0;i<3;++i) if (!std::isfinite(velocity[i]) || std::abs(velocity[i])>std::numeric_limits<float>::max()) return {};
    return Parameters{velocity,(ticks-ageOffsetTicks)*.05};
}
// Request leases only, NOT native live particles/emitters. Keep pending requests
// until acknowledgment/timeout as well as both expiry clocks (pause conservative).
class Budget {
    struct Lease { uint32_t token; uint64_t tick; int64_t ms; int life; bool pending=true; };
    std::vector<Lease> leases;
    uint32_t next=0;
    size_t peak=0;
    void added() { peak=std::max(peak,leases.size()); }
public:
    bool available() const { return leases.size()<Maximum; }
    bool tokensAvailable() const { return next<LastToken; }
    bool pendingToken(uint32_t token) const {
        return token && std::any_of(leases.begin(),leases.end(),[=](auto const& l) { return l.token==token && l.pending; });
    }
    bool pending() const { return std::any_of(leases.begin(),leases.end(),[](auto const& l) { return l.pending; }); }
    uint32_t reserve(uint64_t tick,int64_t ms,int life) {
        if (!available() || !tokensAvailable() || !validLife(life)) return 0;
        auto token=++next; leases.push_back({token,tick,ms,life}); added(); return token;
    }
    bool reserveNative(uint64_t tick,int64_t ms,int life) {
        if (!available() || !validLife(life)) return false;
        leases.push_back({0,tick,ms,life,false}); added(); return true;
    }
    bool acknowledge(uint32_t token) {
        for (auto& l:leases) if (token && l.token==token && l.pending) { l.pending=false; return true; }
        return false;
    }
    void cancelBeforeDispatch(uint32_t token) {
        std::erase_if(leases,[=](auto const& l) { return l.token==token; });
    }
    void settlePending() { for (auto& l:leases) l.pending=false; }
    bool advance(uint64_t tick,int64_t ms) {
        bool missing=false;
        for (auto& l:leases) if (l.pending && tick-l.tick>=20 && ms-l.ms>=1000) { l.pending=false; missing=true; }
        std::erase_if(leases,[=](auto const& l) {
            return !l.pending && tick-l.tick>=uint64_t(l.life)+2 && ms-l.ms>=int64_t(l.life)*50+100;
        });
        return missing;
    }
    size_t size() const { return leases.size(); }
    size_t peakLive() const { return peak; }
    // Report-window reset: outstanding leases seed the next window's peak.
    void resetPeak() { peak=leases.size(); }
};
} // namespace tacz::model::campfiretrail
