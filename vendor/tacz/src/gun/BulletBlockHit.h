#pragma once

#include <cstdint>

#include "model/BulletHole.h"

namespace tacz::gun::blockhit {

enum class CallbackKind : uint8_t {
    None,
    TargetBlock,
    VanillaProjectileHit,
};

inline CallbackKind selectCallback(bool blockIsAir, bool isTarget, bool clientSide) {
    if (blockIsAir) return CallbackKind::None;
    if (isTarget) return clientSide ? CallbackKind::None : CallbackKind::TargetBlock;
    return CallbackKind::VanillaProjectileHit;
}

inline bool shouldSendHole(
    bool    explosive,
    bool    blockIsAirAfter,
    bool    wasTarget,
    bool    isTargetAfter,
    uint8_t face
) {
    if (blockIsAirAfter || face >= 6) return false;
    return model::hole::eligible(true, explosive, false, wasTarget || isTargetAfter);
}

inline bool needsExplosionHistory(bool hasPendingExplosions, bool hasExplosiveBlockHit) {
    return hasPendingExplosions || hasExplosiveBlockHit;
}

} // namespace tacz::gun::blockhit
