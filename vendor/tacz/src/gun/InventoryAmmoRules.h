#pragma once

#include <algorithm>
#include <limits>
#include <optional>
#include "gun/ShootRules.h"

namespace tacz::gun {

// Readers return the count only for matching, supported ammo. Native slot order
// is preserved; neither counting nor extraction changes stack limits or NBT.
template <class Read>
int countInventoryAmmo(int slots, Read read) {
    int total = 0;
    for (int slot = 0; slot < slots; ++slot)
        total += std::min(std::max(read(slot), 0), std::numeric_limits<int>::max() - total);
    return total;
}

template <class Read, class Remove>
int extractInventoryAmmo(int slots, int needed, Read read, Remove remove) {
    int taken = 0;
    for (int slot = 0; slot < slots && taken < needed; ++slot) {
        int amount = std::min(std::max(read(slot), 0), needed - taken);
        if (!amount) continue;
        remove(slot, amount);
        taken += amount;
    }
    return taken;
}

inline int reserveAmmoCount(bool needCheck, std::optional<int> dummy, int inventory) {
    return !needCheck ? 9999 : std::max(dummy.value_or(inventory), 0);
}

inline int extractDummyAmmo(int& dummy, int needed, std::optional<int> maximum = {}) {
    int taken = std::min(std::max(dummy, 0), std::max(needed, 0));
    dummy = std::max(0, std::min(std::max(dummy, 0) - taken, maximum.value_or(std::numeric_limits<int>::max())));
    return taken;
}

// Inventory feed replaces only the magazine source. The chamber is real for
// closed/manual bolts; the raw NBT chamber flag on open bolts is ignored.
template <class Consume>
ShotCheck prepareInventoryShot(Bolt bolt, GunAmmo& ammo, bool hasReserve, Consume consume) {
    bool chambered = hasChamberedRound(bolt, ammo.barrel);
    if (!hasReserve && !chambered) return ShotCheck::NoAmmo;
    if (bolt == Bolt::ManualAction && !chambered) return ShotCheck::NeedBolt;
    if (bolt == Bolt::ClosedBolt && !chambered) {
        if (consume(1) != 1) return ShotCheck::NoAmmo;
        ammo.barrel = true;
    }
    return ShotCheck::Ok;
}

template <class Consume>
bool reduceInventoryAmmoOnce(Bolt bolt, GunAmmo& ammo, bool hasReserve, Consume consume) {
    if (bolt == Bolt::ManualAction) {
        if (!ammo.barrel) return false;
        ammo.barrel = false;
        return true;
    }
    if (hasReserve) return consume(1) == 1;
    if (bolt == Bolt::ClosedBolt && ammo.barrel) {
        ammo.barrel = false;
        return true;
    }
    return false;
}

} // namespace tacz::gun
