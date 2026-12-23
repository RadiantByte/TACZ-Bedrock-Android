#pragma once

#include <algorithm>
#include <limits>
#include <optional>
#include "gun/ShootRules.h"

namespace tacz::gun {

// GunAmmoUnloadHelper.java:28-81. Return physical rounds BEFORE removing them:
// giveAmmo can fail to create/drop a stack; only acknowledged rounds may leave
// the gun. Ordinary ammo definitions must be checked before entering this rule.
template <class Return>
int unloadAmmo(GunAmmo& ammo, Bolt bolt, int barrel, int amount, bool inventory,
    bool returnAmmo, bool validAmmo, std::optional<int>& dummy, Return give, std::optional<int> maxDummy = {}) {
    if (inventory || (barrel != 0 && barrel != 1) || amount < -1) return 0;
    int current = std::max(0, ammo.magazine);
    int magazine = amount == -1 ? current : std::min(current, amount);
    bool chamber = barrel == 1 && bolt != Bolt::OpenBolt && ammo.barrel;
    // Keep arithmetic defined even for corrupt INT_MAX magazine NBT.
    if (chamber) magazine = std::min(magazine, std::numeric_limits<int>::max() - 1);
    int total = magazine + int(chamber);
    if (!total || (returnAmmo && !dummy && !validAmmo)) return 0;
    int accepted = total;
    if (returnAmmo) {
        if (dummy) {
            // GunItemDataAccessor.addDummyAmmoAmount uses long then clamps to MaxDummyAmmo.
            *dummy = static_cast<int>(std::max<int64_t>(0, std::min<int64_t>(
                int64_t(std::max(0, *dummy)) + total, maxDummy.value_or(std::numeric_limits<int>::max()))));
        } else accepted = std::clamp(give(total), 0, total);
    }
    // Partial native insertion/drop failure leaves the unreturned rounds loaded.
    int removedMagazine = std::min(magazine, accepted);
    if (removedMagazine) ammo.magazine = current - removedMagazine;
    if (chamber && accepted > removedMagazine) ammo.barrel = false;
    return accepted;
}

} // namespace tacz::gun
