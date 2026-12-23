#pragma once
#include <atomic>
#include <limits>
#include "gun/Melee.h"
#include "gun/UnloadProtocol.h"
#include "gun/UnloadIdentity.h"
#include "gun/UnloadKey.h"

namespace tacz::gun::melee {
inline constexpr uint32_t Revision = 1;
inline constexpr size_t MaxRequestBytes = 4 + 8 + 1 + 2 + unload::MaxIdBytes;
inline constexpr size_t MaxActionBytes = 4 + 8*5 + 4 + 2 + unload::MaxIdBytes + 3;
inline std::atomic_bool enabled{true}, diagnostic{false};
inline std::atomic_uint64_t packEpoch{1};
// Monotonic milliseconds scoped to a world. Sample in the existing server
// callback; paused time is excluded, preparation still uses actual tick calls.
struct ActionClock {
    int64_t value=0, raw=0;
    mutable int64_t published=0;
    bool sampled=false, paused=false;
    void sample(int64_t now,bool isPaused) {
        if (sampled && !paused && !isPaused && now>=raw)
            value+=std::min<int64_t>(50,now-raw); // absent callbacks never catch up a paused world
        value=std::max(value,published); // a pause observation must not move time backwards
        raw=now; paused=isPaused; sampled=true;
    }
    int64_t now(int64_t monotonic) const {
        published=std::max(published,value+(!paused && sampled && monotonic>=raw ? std::min<int64_t>(50,monotonic-raw) : 0));
        return published;
    }
};
enum class Reason : uint8_t { None, Disabled, Replay, Identity, Life, Drawing, Bolting, Cooldown, Preparing, NoSource, Budget, EventCancelled, Cancelled };
inline char const* reasonName(Reason r) {
    constexpr char const* names[]{"none","disabled","replay","identity","life","drawing","bolting","cooldown","preparing","no_source","budget","event_cancelled","cancelled"};
    return r <= Reason::Cancelled ? names[static_cast<unsigned>(r)] : "invalid";
}
struct Request {
    uint64_t sequence = 0;
    int slot = -1;
    std::string gunId;
    bool operator==(Request const&) const = default;
};
struct Result {
    uint64_t world = 0, life = 0;
    int dimension = 0;
    uint64_t requestSequence = 0, actionSequence = 0, runtime = 0;
    std::string gunId;
    Source source = Source::Default;
    bool accepted = false;
    Reason reason = Reason::Identity;
    bool operator==(Result const&) const = default;
};
inline bool sequenceValid(uint64_t n) { return n && n <= uint64_t{INT64_MAX}; }
inline bool valid(Request const& r) { return sequenceValid(r.sequence) && r.slot >= 0 && r.slot <= 8 && unload::validId(r.gunId); }
inline bool valid(Result const& r) {
    return r.world && r.life && sequenceValid(r.requestSequence) && r.actionSequence && r.runtime
        && unload::validId(r.gunId) && r.source <= Source::Default && r.reason <= Reason::Cancelled
        && (r.accepted == (r.reason == Reason::None));
}
inline std::string encode(Request const& r) {
    if (!valid(r)) throw std::invalid_argument("invalid melee request");
    std::string b; unload::detail::put(b,Revision,4); unload::detail::put(b,r.sequence,8);
    unload::detail::put(b,r.slot,1); unload::detail::id(b,r.gunId); return b;
}
inline std::optional<Request> decodeRequest(std::string_view b) {
    if (b.size()>MaxRequestBytes) return {};
    unload::detail::Reader r{{b}}; if (r.get(4)!=Revision || r.truncated) return {};
    Request out; out.sequence=r.get(8); out.slot=static_cast<int>(r.get(1)); out.gunId=r.id();
    return r.done() && valid(out) ? std::optional{out} : std::nullopt;
}
inline std::string encode(Result const& r) {
    if (!valid(r)) throw std::invalid_argument("invalid melee action");
    std::string b; auto put=[&](uint64_t v,int n) { unload::detail::put(b,v,n); };
    put(Revision,4); put(r.world,8); put(r.life,8); put(static_cast<uint32_t>(r.dimension),4);
    put(r.requestSequence,8); put(r.actionSequence,8); put(r.runtime,8); unload::detail::id(b,r.gunId);
    put(static_cast<uint8_t>(r.source),1); put(r.accepted,1); put(static_cast<uint8_t>(r.reason),1); return b;
}
inline std::optional<Result> decodeResult(std::string_view b) {
    if (b.size()>MaxActionBytes) return {};
    unload::detail::Reader r{{b}}; if (r.get(4)!=Revision || r.truncated) return {};
    Result out; out.world=r.get(8); out.life=r.get(8); out.dimension=static_cast<int32_t>(r.get(4));
    out.requestSequence=r.get(8); out.actionSequence=r.get(8); out.runtime=r.get(8); out.gunId=r.id();
    auto source=r.get(1), accepted=r.get(1), reason=r.get(1);
    if (source>static_cast<unsigned>(Source::Default) || accepted>1 || reason>static_cast<unsigned>(Reason::Cancelled)) return {};
    out.source=static_cast<Source>(source); out.accepted=accepted!=0; out.reason=static_cast<Reason>(reason);
    return r.done() && valid(out) ? std::optional{out} : std::nullopt;
}

// Connection lifetime, independent of weapon/life resets. Consume before callbacks;
// replay/out-of-order packets can never execute again. Constant storage.
struct Ledger {
    uint64_t highest=0, tick=UINT64_MAX;
    unsigned requests=0;
    Reason consume(Request const& r,uint64_t serverTick) {
        if (tick!=serverTick) { tick=serverTick; requests=0; }
        bool replay=!valid(r) || r.sequence<=highest;
        if (!replay) highest=r.sequence; // even budget refusals cannot execute on replay
        if (requests>=32) return Reason::Budget;
        ++requests;
        if (replay) return Reason::Replay;
        return Reason::None;
    }
};
struct Scope {
    uint64_t world=0, life=0, selection=0;
    int dimension=0, slot=-1;
    std::string gunId;
    unload::SlotStamp stamp;
    uint64_t packs=0;
    bool operator==(Scope const&) const = default;
};
struct State {
    Preparation prep;
    std::optional<Action> action;
    Scope scope;
    int64_t acceptedMs=0;
    uint64_t requestSequence=0, actionSequence=0, acceptedTick=UINT64_MAX;
    unsigned lines=0;
    int64_t cooldown(int64_t now) const { return action ? cooldownRemaining(*action,acceptedMs,now) : 0; }
    Reason gate(int64_t now,uint64_t tick) const {
        if (cooldown(now)>0) return Reason::Cooldown;
        if (prep.remaining>=0) return Reason::Preparing;
        return acceptedTick==tick ? Reason::Budget : Reason::None;
    }
    bool begin(Action const& value,Scope hold,int64_t now,uint64_t tick,uint64_t request,uint64_t sequence) {
        if (gate(now,tick)!=Reason::None || !prep.begin(value)) return false;
        action=value; scope=std::move(hold); acceptedMs=now; acceptedTick=tick;
        requestSequence=request; actionSequence=sequence; lines=0; return true;
    }
    bool tick(Scope const& current) {
        if (scope!=current) { cancel(); return false; }
        return prep.tick();
    }
    void cancel() { prep.cancel(); action.reset(); scope={}; }
};
struct LocalScope {
    uint64_t world=0, runtime=0, inventory=0;
    int dimension=0, slot=-1;
    std::string gunId;
    uint64_t packs=0;
    bool operator==(LocalScope const&) const = default;
};
struct Cursor {
    uint64_t highest=0;
    uint64_t ownerWorld=0,ownerLife=0;
    std::optional<Request> pending;
    LocalScope scope;
    int64_t started=0;
    void reset() { pending.reset(); scope={}; }
    void clear() { reset(); highest=ownerWorld=ownerLife=0; } // fresh connection/world may restart server sequence
    void expect(Request r,LocalScope hold,int64_t now) { pending=std::move(r); scope=std::move(hold); started=now; }
    bool accept(Result const& r,LocalScope const& current) {
        if (!pending || !valid(r) || current!=scope || r.runtime!=scope.runtime || r.dimension!=scope.dimension
            || r.gunId!=scope.gunId || r.requestSequence!=pending->sequence || r.actionSequence<=highest
            || r.world<ownerWorld || (r.world==ownerWorld && r.life<ownerLife)) return false;
        highest=r.actionSequence; ownerWorld=r.world; ownerLife=r.life; reset(); return true;
    }
    void expire(int64_t now) { if (pending && now-started>=250) reset(); }
};
struct Binding {
    bool enabled=true;
    unload::KeyBinding key{'V',0};
    bool matches(int code,unsigned modifiers) const { return enabled && key.matches(code,modifiers); }
    std::string text() const { return enabled ? key.text() : "Disabled"; }
};
struct InputLatch {
    std::atomic_bool down{false},pressed{false};
    void edge(bool value,bool eligible) {
        bool was=down.exchange(value);
        if (value && !was && eligible) pressed=true;
    }
    bool take() { return pressed.exchange(false); }
    void clear() { down=pressed=false; }
};
inline std::optional<Binding> parseBinding(std::string_view text,unload::KeyBinding unloadKey) {
    if (text=="Disabled") return Binding{false};
    auto key=unload::parseKey(text); if (!key) return {};
    // G/R/H retain their legacy chord semantics, including reserved Alt+R.
    if (key->key=='G' || key->key=='R' || key->key=='H'
        || (key->key==unloadKey.key && key->modifiers==unloadKey.modifiers)) return {};
    return Binding{true,*key};
}
inline std::optional<Binding> parseConfigurableBinding(std::string_view text) {
    if (text=="Disabled") return Binding{false};
    auto key=unload::parseKey(text); if (!key) return {};
    return Binding{true,*key};
}
inline bool localGate(bool locked,bool charging,bool mainHand,bool display,bool aiming) {
    return !locked && !charging && mainHand && display && !aiming;
}
inline Reason serverGate(bool alive,bool spectator,bool sameHold,bool drawing,bool bolting) {
    if (!alive || spectator) return Reason::Life;
    if (!sameHold) return Reason::Identity;
    if (drawing) return Reason::Drawing;
    return bolting ? Reason::Bolting : Reason::None;
}
// Separate from bullet's successful-hurt gate: Java A pushes before hurt.
inline bool pushes(bool spectator,bool creativeFlying) { return !spectator && !creativeFlying; }
template<class Push,class Hurt> bool impact(float damage,Push push,Hurt hurt) {
    push();
    return damage>0 && hurt(damage); // zero hurt side effects remain unverified on Bedrock
}
} // namespace tacz::gun::melee
