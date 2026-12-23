#pragma once

#include <array>
#include <cstdint>
#include <utility>

namespace tacz::model::particleboundary {
enum class Kind : unsigned { Tick, Initializer, Render };
inline constexpr unsigned EngineLimit=8,ActiveLimit=32,CallLimit=4096,PairLimit=28;
inline constexpr int64_t WindowMs=10000,LogIntervalMs=1000;
struct Ticket {
    uint64_t epoch=0,call=0,engine=0,thread=0;
    Kind kind=Kind::Tick;
    uint32_t token=0;
    bool validClock=false,paused=false,sampled=false,overlap=false,crossThread=false;
    explicit operator bool() const { return call!=0; }
};
struct Counts {
    uint64_t entered=0,exited=0,errors=0,normal=0,firstClock=0,paused=0;
    uint64_t overlap=0,crossThread=0;
};
struct Engine {
    uint64_t fingerprint=0,normalSequence=0;
};
struct Snapshot {
    uint64_t epoch=0,window=0,world=0,pack=0;
    int dimension=0;
    std::array<Counts,3> counts{};
    std::array<Engine,EngineLimit> engines{};
    unsigned engineCount=0,active=0,accepted=0,pairs=0;
    uint64_t dropped=0;
    bool armed=false;
};
struct Exit {
    bool accepted=false,normal=false;
    uint64_t sequence=0;
};
// All inputs/storage are scalars. Fingerprints group observations, never prove
// object lifetime: reuse/collisions within a window are deliberately ambiguous.
// The client adapter serializes this bounded state without holding its lock
// across native calls, logs, or another subsystem's mutex.
class Tracker {
    Snapshot state;
    std::array<Ticket,ActiveLimit> active{};
    std::array<int64_t,3> nextLog{};
    uint64_t nextEpoch=0,nextCall=0;
    int64_t deadline=0;
public:
    void arm(uint64_t window,uint64_t world,int dimension,uint64_t pack,int64_t now) {
        state={}; active={}; nextLog.fill(now);
        state.epoch=++nextEpoch; state.window=window; state.world=world;
        state.dimension=dimension; state.pack=pack; state.armed=world!=0;
        deadline=now+WindowMs;
    }
    bool eligible(uint64_t world,int64_t now) const {
        return state.armed&&world&&world==state.world&&now<deadline;
    }
    bool expired(int64_t now) const { return state.armed&&now>=deadline; }
    Snapshot snapshot() const { return state; }
    Snapshot stop() {
        auto result=state; state.armed=false; active={}; state.active=0; return result;
    }
    Ticket enter(Kind kind,uint64_t engine,uint64_t thread,uint64_t world,int64_t now,
                 bool validClock=false,bool paused=false,uint32_t token=0) {
        if (!eligible(world,now)||!engine) return {};
        if (state.accepted>=CallLimit) { ++state.dropped; return {}; }
        Ticket* free=nullptr;
        bool overlap=false,cross=false;
        for (auto& item:active) {
            if (!item) { if (!free) free=&item; continue; }
            if (item.engine==engine&&(item.kind==Kind::Tick||kind==Kind::Tick)) {
                overlap=true; cross|=item.thread!=thread;
            }
        }
        if (!free) { ++state.dropped; return {}; }
        unsigned index=0;
        while (index<state.engineCount&&state.engines[index].fingerprint!=engine) ++index;
        if (index==state.engineCount) {
            if (index==EngineLimit) { ++state.dropped; return {}; }
            state.engines[state.engineCount++].fingerprint=engine;
        }
        auto k=static_cast<unsigned>(kind);
        bool sampled=state.pairs<PairLimit&&now>=nextLog[k];
        if (sampled) { ++state.pairs; nextLog[k]=now+LogIntervalMs; }
        *free={state.epoch,++nextCall,engine,thread,kind,token,validClock,paused,sampled,overlap,cross};
        ++state.active; ++state.accepted;
        auto& counts=state.counts[k]; ++counts.entered;
        if (overlap) ++counts.overlap;
        if (cross) ++counts.crossThread;
        return *free;
    }
    Exit exit(Ticket const& ticket,bool returned) {
        if (!ticket||!state.armed||ticket.epoch!=state.epoch) return {};
        for (auto& item:active) {
            if (item.call!=ticket.call) continue;
            item={}; --state.active;
            auto& counts=state.counts[static_cast<unsigned>(ticket.kind)];
            ++counts.exited;
            if (!returned) ++counts.errors;
            bool normal=ticket.kind==Kind::Tick&&returned&&ticket.validClock&&!ticket.paused;
            if (ticket.kind==Kind::Tick) {
                if (!ticket.validClock) ++counts.firstClock;
                if (ticket.paused) ++counts.paused;
            }
            uint64_t sequence=0;
            for (auto& engine:state.engines) if (engine.fingerprint==ticket.engine) {
                if (normal) { ++counts.normal; ++engine.normalSequence; }
                sequence=engine.normalSequence; break;
            }
            return {true,normal,sequence};
        }
        return {}; // duplicate completion cannot increment sequence
    }
};
// Used by the actual tick detour. An observer failure cannot retry or swallow
// origin; complete must be noexcept. Tests inject returning and throwing origins.
template<class Observation,class Origin>
void invoke(Observation& observation,Origin&& origin) {
    try { std::forward<Origin>(origin)(); }
    catch (...) { observation.complete(false); throw; }
    observation.complete(true);
}
}
