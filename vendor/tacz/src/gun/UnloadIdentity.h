#pragma once
#include <array>
#include <cstdint>
#include <limits>
#include <string_view>

namespace tacz::gun::unload {
// Fixed storage, no native reads, allocation, logging or shooter lock in notify().
struct SlotIdentity {
    static constexpr int Slots = 256;
    std::array<uint64_t, Slots> replacement;
    uint64_t binding = 0, selfWrites = 0;
    bool revoked = false;
    explicit SlotIdentity(uint64_t generation = 0) : binding(generation) { replacement.fill(1); }
    bool notify(int slot, bool ownerThread, bool containerMatch, int writeSlot,
        unsigned depth, std::string_view reason, unsigned& notifications) noexcept {
        bool preserving = reason == "selected-commit" || reason == "heat"
            || reason == "give-ammo" || reason == "ammo-extract" || reason == "unload-gun-commit";
        bool eligible = ownerThread && containerMatch && slot == writeSlot && depth == 1 && preserving;
        bool own = eligible && notifications == 0;
        if (eligible && notifications != std::numeric_limits<unsigned>::max()) ++notifications;
        if (slot < 0 || slot >= Slots || !ownerThread) { revoked = true; return false; }
        if (own) { if (selfWrites != UINT64_MAX) ++selfWrites; return true; }
        auto& revision = replacement[slot];
        if (revision == UINT64_MAX) revoked = true;
        else ++revision;
        return false;
    }
    bool matches(uint64_t generation, int slot, uint64_t revision) const noexcept {
        return !revoked && binding && binding == generation && slot >= 0 && slot < Slots
            && revision && replacement[slot] == revision;
    }
};
struct SlotStamp {
    uint64_t binding = 0, revision = 0;
    int slot = -1;
    bool operator==(SlotStamp const&) const = default;
    explicit operator bool() const { return binding && revision && slot >= 0 && slot <= 8; }
};
enum class Checkpoint { Handler, Script, Return, Commit };
// Sticky failure: a later matching snapshot cannot revive an executing request.
struct ExecutionGuard {
    bool failed = false;
    Checkpoint last = Checkpoint::Handler;
    template<class Validate> bool check(Checkpoint point, Validate validate) {
        last = point;
        if (!failed && !validate()) failed = true;
        return !failed;
    }
};
}
