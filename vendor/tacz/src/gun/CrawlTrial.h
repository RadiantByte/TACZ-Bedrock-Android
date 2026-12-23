#pragma once
#include <cstdint>

namespace tacz::gun::crawltrial {
enum class Request { None, Enter, Exit };
inline char const* text(Request r) { return r==Request::Enter ? "enter" : r==Request::Exit ? "exit" : "none"; }
// Values only: addresses are equality tokens, never retained game references.
struct Scope {
    uint64_t world=0, actor=0, client=0, sender=0, runtime=0;
    int dim=0, subId=-1;
    bool gameplay=false, alive=false, spectator=false;
    bool valid() const { return world && actor && client && sender && subId>=0 && gameplay && alive && !spectator; }
    bool operator==(Scope const&) const = default;
};
struct Trial {
    bool enabled=false, hold=false, desired=false, keyDown=false;
    uint64_t revision=0, requestSequence=0;
    Scope scope;
    Request pending=Request::None;
    void clear() { desired=keyDown=false; pending=Request::None; scope={}; }
    void set(bool value) { clear(); enabled=value; hold=false; requestSequence=0; if (value) ++revision; }
    void setHold(bool value) { clear(); hold=value; }
    void observe(Scope next) {
        if (!enabled) return;
        if (!next.valid() || next!=scope) clear();
        if (next.valid()) scope=next;
    }
    void key(bool down,bool eligible) {
        if (!enabled) return;
        if (!eligible || !scope.valid()) { clear(); return; }
        bool edge=down && !keyDown;
        keyDown=down;
        if (!edge) return;
        ++requestSequence;
        desired=!desired;
        pending=desired ? Request::Enter : Request::Exit;
    }
    Request inject(Scope current,uint64_t sender,int subId,bool nativeStop) {
        if (!enabled) return Request::None;
        observe(current);
        if (!scope.valid() || scope.sender!=sender || scope.subId!=subId) return Request::None;
        auto r=pending!=Request::None ? pending : hold && desired ? Request::Enter : Request::None;
        // Never mask a native Stop, even in sustained mode. A pending enter is
        // deferred until a packet without Stop; exits do not need this exception.
        if (r==Request::Enter && nativeStop) return Request::None;
        pending=Request::None;
        return r;
    }
};
template<class Bits> void apply(Bits& bits,Request request) {
    if (request==Request::None) return;
    bits.set(40,request==Request::Enter);
    bits.set(41,request==Request::Exit);
}
}
