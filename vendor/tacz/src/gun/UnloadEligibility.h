#pragma once

#include "pack/GunData.h"

namespace tacz::gun {

// CommonGunIndex.java:151-154. A missing/failed module does not erase its ID.
inline bool canUnloadAmmo(pack::GunData const& data, bool hasUnloadAmmoScript) {
    return !data.reload.infinite && data.reload.type != pack::FeedType::Fuel
        && data.reload.type != pack::FeedType::Inventory
        && (!data.script || data.allowAmmoUnload || hasUnloadAmmoScript);
}

} // namespace tacz::gun
