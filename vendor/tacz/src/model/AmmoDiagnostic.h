#pragma once
#include <algorithm>
#include <cstdint>
#include <map>

namespace tacz::model::ammo {
// Opt-in scalar observations only. Never controls simulation, emission or RNG.
struct DiagnosticShot {
    uint64_t runtime=0;
    int64_t unique=0;
    int driverAge=-1,metadataAge=-1,actorAge=-1,eligibleAge=-1;
    uint64_t driverTick=0,metadataTick=0,actorTick=0,eligibleTick=0;
    unsigned callbacks=0,missingMetadata=0,missingActor=0,duplicateAge=0,lines=0;
    bool metadataApplied=false,finished=false;
    bool actor(int age,uint64_t tick) {
        if (actorAge>=0) return false;
        actorAge=age; actorTick=tick; return true;
    }
    bool eligible(int age,uint64_t tick) {
        if (eligibleAge>=0) return false;
        eligibleAge=age; eligibleTick=tick; return true;
    }
    bool line() { if (lines>=64) return false; ++lines; return true; }
};
class DiagnosticShots {
    unsigned remaining=0;
    uint64_t until=0;
public:
    std::map<uint64_t,DiagnosticShot> shots;
    void clear() { shots.clear(); remaining=0; until=0; }
    void arm(unsigned count,uint64_t tick) { clear(); remaining=std::min(count,16u); until=tick+400; }
    DiagnosticShot* find(uint64_t serial,uint64_t runtime,int64_t unique) {
        auto it=shots.find(serial);
        return it!=shots.end() && !it->second.finished && it->second.runtime==runtime && it->second.unique==unique ? &it->second : nullptr;
    }
    DiagnosticShot* observe(uint64_t serial,uint64_t runtime,int64_t unique,uint64_t tick) {
        if (auto* shot=find(serial,runtime,unique)) return shot;
        if (!remaining || tick>=until || shots.contains(serial)) return nullptr;
        --remaining;
        auto& shot=shots[serial]; shot.runtime=runtime; shot.unique=unique; return &shot;
    }
    bool expired(uint64_t tick) const { return !shots.empty() && tick>=until; }
};
} // namespace tacz::model::ammo
