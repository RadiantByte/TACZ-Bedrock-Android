#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "pack/ChargeData.h"
#include "gun/ClientTickGate.h"

namespace tacz::gun {

struct ClientChargeActions {
    bool cancelReload = false;
    bool attemptShoot = false;
};

// A release callback must survive a repress before the next render frame.
inline bool clientShotSucceededAfterInput(bool succeeded, bool triggerDown, bool releasedSinceFrame) {
    return succeeded && triggerDown && !releasedSinceFrame;
}

// Input-side decisions only: never creates or consumes a server charge grant.
inline ClientChargeActions clientChargeActions(
    pack::ChargeData const* charge, bool triggerDown, bool continuous, bool lastShotSucceeded,
    bool ready, int64_t scope, int64_t expectedScope, int64_t sequence, int64_t consumedSequence,
    bool reloading, ClientTickGate& cancelGate, uint64_t tick
) {
    bool shouldCharge = triggerDown && (continuous || !lastShotSucceeded);
    bool attempt = shouldCharge;
    if (charge) {
        attempt = !((charge->type == pack::ChargeType::Auto && !shouldCharge)
            || (charge->type == pack::ChargeType::Hold && shouldCharge))
            && ready && scope == expectedScope && sequence != consumedSequence
            && (continuous || !lastShotSucceeded); // ShootKey.java:63-65, even with a stale ready grant
    }
    // LocalPlayerMixin.chargeShoot: a rejected charge still interrupts reload
    // when ShootKey's isCharge is true. HOLD press must reach this too.
    return {reloading && (attempt || shouldCharge) && cancelGate.tryAcquire(tick), attempt};
}

// LocalPlayerShoot.chargeShoot, advanced ONLY by the server's existing tick.
// readySequence grants one trigger request; a stale/duplicate ShootPacket cannot
// reuse it. Last fired charge stays separate for ModernKineticGunScriptAPI.
struct ChargeState {
    float progress = 0;
    float firedProgress = 0;
    bool charging = false;
    bool held = false;
    bool succeeded = false;
    bool ready = false;
    int64_t readySequence = 0;

    void clear() {
        auto sequence = readySequence; // never reuse a grant after switching
        *this = {};
        readySequence = sequence;
    }
    void input(bool value) {
        held = value;
        if (!value) succeeded = false;
    }
    static bool valid(pack::ChargeData const& d) {
        return d.type && std::isfinite(d.increasePerTick) && d.increasePerTick >= 0
            && std::isfinite(d.decreasePerTick) && d.decreasePerTick >= 0
            && std::isfinite(d.decreaseOnFire) && d.decreaseOnFire >= 0
            && std::isfinite(d.maxCharge) && d.maxCharge > 0
            && std::isfinite(d.fireThreshold) && d.fireThreshold >= 0;
    }
    void tick(pack::ChargeData const* d, bool canCharge, bool cooldownReady, bool continuous) {
        if (!d || !valid(*d)) { clear(); return; }
        bool duringCooldown = d->chargeDuringCooldown || cooldownReady;
        bool shouldCharge = held && (continuous || !succeeded);
        bool allowed = canCharge && duringCooldown;
        bool advancing = allowed && (shouldCharge || (*d->type == pack::ChargeType::Delay && progress > 0));
        bool request = false;
        if (advancing) {
            charging = true;
            progress = std::min(progress + d->increasePerTick, d->maxCharge);
            request = *d->type != pack::ChargeType::Hold && progress >= d->maxCharge;
        } else {
            // Java HOLD keeps its progress while requesting a release shot.
            request = *d->type == pack::ChargeType::Hold && duringCooldown && progress >= d->fireThreshold;
            if (!request) {
                charging = false;
                progress = std::max(progress - d->decreasePerTick, 0.f);
            }
        }
        request = request && canCharge && cooldownReady && (continuous || !succeeded);
        if (request && !ready) ++readySequence;
        ready = request;
    }
    bool accepts(int64_t sequence) const { return ready && sequence == readySequence; }
    void fired(pack::ChargeData const& d) {
        firedProgress = progress;
        progress = d.type == pack::ChargeType::Delay ? 0.f : std::max(progress - d.decreaseOnFire, 0.f);
        ready = false;
        succeeded = held; // HOLD release does not consume the next press
    }
};

} // namespace tacz::gun
