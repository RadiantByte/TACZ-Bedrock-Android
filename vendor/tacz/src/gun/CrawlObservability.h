#pragma once
#include "gun/CrawlTrial.h"
#include <array>
#include <optional>
#include <string>

namespace tacz::gun::crawltrial::diagnostics {
// Read-only explanations. Trial remains the only authority for decisions.
inline std::string invalid(Scope const& s) {
    std::string out;
    auto missing=[&](bool fail,char const* name) { if (fail) { if (!out.empty()) out+=","; out+=name; } };
    missing(!s.world,"world"); missing(!s.actor,"actor"); missing(!s.client,"client");
    missing(!s.sender,"sender"); missing(s.subId<0,"subId"); missing(!s.gameplay,"gameplay");
    missing(!s.alive,"alive"); missing(s.spectator,"spectator");
    return out.empty() ? "none" : out;
}
struct Gates {
    bool conflict=false;
    unsigned modifiers=0;
    bool textboxFocused=false, inGameplay=false;
    std::string reason() const {
        std::string out;
        auto add=[&](bool fail,char const* s) { if (fail) { if (!out.empty()) out+=","; out+=s; } };
        add(conflict,"conflict"); add(modifiers!=0,"modifiers");
        add(textboxFocused,"textboxFocused"); add(!inGameplay,"inGameplay");
        return out.empty() ? "none" : out;
    }
};
enum class Skip { ScopeInvalid, ScopeMismatch, Sender, SubId, NativeStop, NonAuth, NoPending, Count };
inline char const* text(Skip r) {
    constexpr char const* names[]={"scope-invalid","scope-mismatch","sender-mismatch","subId-mismatch","nativeStop-deferred","non-auth-input","no-pending"};
    return names[static_cast<unsigned>(r)];
}
inline Skip explain(Trial const& before,Scope const& current,uint64_t sender,int subId,bool stop) {
    if (!current.valid()) return Skip::ScopeInvalid;
    if (before.scope!=current) return Skip::ScopeMismatch;
    if (current.sender!=sender) return Skip::Sender;
    if (current.subId!=subId) return Skip::SubId;
    if ((before.pending==Request::Enter || (before.pending==Request::None && before.hold && before.desired)) && stop) return Skip::NativeStop;
    return Skip::NoPending;
}
// Per try revision: at most 199 ordinary lines plus one final summary. Reserve
// one of the 20 lines/second for that summary; counters never depend on emission.
struct LogBudget {
    uint64_t second=UINT64_MAX, emitted=0, suppressed=0, used=0;
    bool finished=false;
    bool take(uint64_t ms) {
        if (second!=ms/1000) { second=ms/1000; used=0; }
        if (finished || emitted>=199 || used>=19) { ++suppressed; return false; }
        ++used; ++emitted; return true;
    }
    bool finish() { if (finished) return false; finished=true; ++emitted; return true; }
};
// Intent trials need consecutive per-tick readbacks as well as execution lines.
// Keep status observable after the detail quota is exhausted, without replenishing
// that quota on every key press or network request.
struct IntentLogBudget {
    uint64_t second=UINT64_MAX,used=0,emitted=0,suppressed=0,statuses=0;
    bool finished=false;
    bool take(uint64_t ms,bool status=false) {
        if (second!=ms/1000) { second=ms/1000; used=0; }
        if (finished || used>=64 || (status ? statuses>=45 : emitted>=2048)) { ++suppressed; return false; }
        ++used;
        if (status) ++statuses; else ++emitted;
        return true;
    }
    bool finish() { if (finished) return false; finished=true; return true; }
};
inline constexpr uint64_t WindowMs=90000;
// Origin is deliberately absent until the first eligible sample, not command.
struct ClockWindow {
    std::optional<uint64_t> origin;
    bool expired=false;
    uint64_t age=0;
    bool advance(uint64_t ms) {
        if (expired) return false;
        if (!origin) origin=ms;
        if (ms<*origin || ms-*origin>=WindowMs) { expired=true; age=WindowMs; return false; }
        age=ms-*origin; return true;
    }
    uint64_t remaining(uint64_t ms) const {
        if (expired) return 0;
        if (!origin) return WindowMs;
        return ms>=*origin && ms-*origin<WindowMs ? WindowMs-(ms-*origin) : 0;
    }
};
}
