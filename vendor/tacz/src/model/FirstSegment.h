#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <vector>
#include <glm/glm.hpp>
#include "model/AmmoVisual.h"

namespace tacz::model::firstsegment {
inline constexpr unsigned MaximumPending=64;
inline constexpr unsigned MaximumCandidates=50;
inline constexpr int64_t MaximumDelayMs=100;

enum class State { Pending, Consumed, Dropped };
enum class DropReason { InvalidCapture, Duplicate, Capacity, Late, Identity, Cancelled, Removed, Correction, Scope, Expired, NoActor, Life };
inline char const* reasonName(DropReason reason) {
    switch (reason) {
    case DropReason::InvalidCapture: return "invalid-capture";
    case DropReason::Duplicate: return "duplicate";
    case DropReason::Capacity: return "capacity";
    case DropReason::Late: return "late";
    case DropReason::Identity: return "identity";
    case DropReason::Cancelled: return "cancelled";
    case DropReason::Removed: return "removed";
    case DropReason::Correction: return "correction";
    case DropReason::Scope: return "scope";
    case DropReason::Expired: return "expired";
    case DropReason::NoActor: return "actor-missing";
    case DropReason::Life: return "life";
    }
    return "unknown";
}
struct Identity {
    uint64_t world=0,pack=0,serial=0,runtime=0;
    int dimension=0;
    int64_t unique=0;
    friend bool operator==(Identity const&,Identity const&)=default;
};
struct Entry {
    Identity identity;
    uint64_t captureTick=0;
    int captureAge=0,life=0;
    int64_t captureMs=0;
    glm::dvec3 position{},velocity{};
    int64_t ownerId=0;
    std::optional<glm::dvec3> owner;
    std::vector<ammo::Candidate> candidates;
    State state=State::Pending;
};
struct Decision {
    bool replay=false;
    DropReason reason=DropReason::InvalidCapture;
    int replayTicks=0;
    double remainingLife=0;
};
// Kept with the visual for its entire lifetime, even after the bounded cache
// retires a terminal record. Late metadata never gets a second first callback.
class CaptureGate {
    bool seen=false,cancelled=false;
public:
    void cancel() { cancelled=true; }
    bool isCancelled() const { return cancelled; }
    bool beforeDrive(int age,int metadataAge,bool metadataApplied,bool actorMissing,bool named,bool allowed) {
        if (seen) return false;
        seen=true;
        return !cancelled && allowed && metadataApplied && age==0 && metadataAge==0 && actorMissing && named;
    }
};
// Existing absolute/delta observers may run before the custom driver spawn.
// Bounded scalar cancellation only; no actor lookup or emission on that thread.
class Corrections {
    struct Record { uint64_t world,runtime; int64_t ms; };
    std::deque<Record> records;
    int64_t overflowUntil=0;
public:
    void observe(uint64_t world,uint64_t runtime,int64_t ms) {
        while (!records.empty() && ms-records.front().ms>MaximumDelayMs) records.pop_front();
        if (records.size()>=MaximumPending) overflowUntil=ms+MaximumDelayMs;
        else records.push_back({world,runtime,ms});
    }
    bool blocked(uint64_t world,uint64_t runtime,int64_t ms) const {
        return ms<=overflowUntil || std::any_of(records.begin(),records.end(),[=](auto const& r) {
            return r.world==world && r.runtime==runtime && ms-r.ms<=MaximumDelayMs;
        });
    }
    void clear() { records.clear(); overflowUntil=0; }
};
template<class Uniform,class Gaussian> std::vector<ammo::Candidate> freeze(ammo::ParticleConfig const& config,
    glm::dvec3 position,glm::dvec3 velocity,std::optional<glm::dvec3> owner,Uniform&& uniform,Gaussian&& gaussian) {
    std::vector<ammo::Candidate> result;
    if (config.count<0 || config.count>int(MaximumCandidates)) return result;
    if (!config.count) { result.push_back(ammo::zeroCandidate(config,position)); return result; }
    for (int i=0;i<config.count;++i) {
        auto fraction=uniform(); auto delta=gaussian(); auto speed=gaussian();
        auto candidate=ammo::randomCandidate(config,position,velocity,fraction,delta,speed);
        if (ammo::outsideOwner(candidate,owner)) result.push_back(candidate);
    }
    return result;
}
// Reserve before each dispatch; a failed reservation drops this and all remaining
// frozen candidates permanently. The caller retains unknown dispatched leases.
template<class Reserve,class Submit> unsigned dispatch(std::vector<ammo::Candidate> const& candidates,
    Reserve&& reserve,Submit&& submit) {
    unsigned issued=0;
    for (auto const& candidate:candidates) {
        auto token=reserve();
        if (!token || !submit(candidate,token)) break;
        ++issued;
    }
    return issued;
}
class Machine {
    std::map<uint64_t,Entry> entries;
    unsigned pending=0;
    void drop(Entry& entry) {
        if (entry.state==State::Pending) --pending;
        entry.state=State::Dropped;
    }
public:
    bool available() const { return entries.size()<MaximumPending; }
    bool capture(Entry entry,bool metadataApplied,bool firstAge0,bool actorMissing,bool corrected) {
        if (!metadataApplied || !firstAge0 || !actorMissing || corrected || !entry.identity.serial ||
            entry.captureAge!=0 || entry.candidates.empty() || entry.candidates.size()>MaximumCandidates ||
            entries.contains(entry.identity.serial)) return false;
        if (entries.size()>=MaximumPending) return false;
        entry.state=State::Pending; entries[entry.identity.serial]=std::move(entry); ++pending; return true;
    }
    Entry const* find(uint64_t serial) const {
        auto it=entries.find(serial); return it==entries.end() ? nullptr : &it->second;
    }
    Entry* find(uint64_t serial) {
        auto it=entries.find(serial); return it==entries.end() ? nullptr : &it->second;
    }
    Decision replay(uint64_t serial,Identity current,uint64_t tick,int64_t nowMs,int currentAge,bool actorValid,bool corrected) {
        auto* entry=find(serial);
        if (!entry || entry->state!=State::Pending) return {false,DropReason::Duplicate};
        if (corrected) { drop(*entry); return {false,DropReason::Correction}; }
        if (!(current==entry->identity)) { drop(*entry); return {false,DropReason::Identity}; }
        if (tick!=entry->captureTick+1 || currentAge!=1 || nowMs-entry->captureMs>MaximumDelayMs || nowMs<entry->captureMs) {
            drop(*entry); return {false,nowMs-entry->captureMs>MaximumDelayMs ? DropReason::Late : DropReason::Expired};
        }
        if (!actorValid) { drop(*entry); return {false,DropReason::NoActor}; }
        auto remaining=double(entry->life)*.05-.05*double(tick-entry->captureTick);
        if (remaining<=0) { drop(*entry); return {false,DropReason::Life}; }
        entry->state=State::Consumed; --pending;
        return {true,DropReason::InvalidCapture,1,remaining};
    }
    bool cancel(uint64_t serial,DropReason reason=DropReason::Cancelled) {
        auto* entry=find(serial); if (!entry || entry->state!=State::Pending) return false;
        drop(*entry); (void)reason; return true;
    }
    unsigned pendingCount() const { return pending; }
    void forget(uint64_t serial) {
        auto it=entries.find(serial); if (it==entries.end()) return;
        if (it->second.state==State::Pending) --pending;
        entries.erase(it);
    }
    template<class OnDrop> void expire(uint64_t tick,int64_t nowMs,OnDrop&& onDrop) {
        for (auto it=entries.begin();it!=entries.end();) {
            auto& entry=it->second;
            if (entry.state!=State::Pending || tick>entry.captureTick+1 || nowMs-entry.captureMs>MaximumDelayMs) {
                if (entry.state==State::Pending) { --pending; onDrop(it->first,DropReason::Expired); }
                it=entries.erase(it);
            } else ++it;
        }
    }
    void clear() { entries.clear(); pending=0; }
};
} // namespace tacz::model::firstsegment
