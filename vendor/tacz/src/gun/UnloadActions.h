#pragma once

#include <cmath>
#include "gun/SyncedShooterData.h"

namespace tacz::gun::unload {

// LocalPlayerUnload.java:26-88. Shared pure contract used by the active adapters.
struct LocalGate {
    bool gameplay = false, focused = false, alive = false, spectator = false;
    bool heldGun = false, index = false, stateLock = false, charging = false;
    bool bolting = false, reloadStarting = false, shootRecorded = true, pendingBurst = false;
    bool aiming = false, sprinting = false;
    float aimingProgress = 0;
    int64_t shootCooldown = 0;
};
inline bool syncBusy(sync::Snapshot const& s) {
    return isReloading(s.reload().type) || s.isBolting() || s.shootCoolDown() != 0
        || s.drawCoolDown() != 0 || s.meleeCoolDown() != 0
        || !std::isfinite(s.sprintTime()) || s.sprintTime() > 0;
}
inline bool localIdle(LocalGate const& g, sync::Snapshot const& s) {
    return g.gameplay && g.focused && g.alive && !g.spectator && g.heldGun && g.index
        && !g.stateLock && !g.charging && !g.bolting && !g.reloadStarting && g.shootRecorded && !g.pendingBurst
        && !g.aiming && std::isfinite(g.aimingProgress) && g.aimingProgress <= 0
        && !g.sprinting && g.shootCooldown <= 0 && !syncBusy(s);
}
struct ServerGate {
    bool alive = false, spectator = false, mainHand = false, sameHold = false, index = false;
    bool reloading = false, bolting = false, meleePreparing = false;
    bool aiming = false, sprinting = false;
    float aimingProgress = 0, sprintTime = 0;
    int64_t shootCooldown = -1, drawCooldown = -1, meleeCooldown = -1;
    // Bedrock extra protection, NOT checks present in LivingEntityUnload.java.
    bool charging = false, readyGrant = false, pendingCycle = false;
};
inline bool serverIdle(ServerGate const& g) {
    return g.alive && !g.spectator && g.mainHand && g.sameHold && g.index
        && !g.reloading && !g.bolting && !g.meleePreparing && !g.aiming && !g.sprinting
        && std::isfinite(g.aimingProgress) && g.aimingProgress <= 0 && std::isfinite(g.sprintTime) && g.sprintTime <= 0
        && g.shootCooldown == 0 && g.drawCooldown == 0 && g.meleeCooldown == 0
        && !g.charging && !g.readyGrant && !g.pendingCycle;
}

} // namespace tacz::gun::unload
