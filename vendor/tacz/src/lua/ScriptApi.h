#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <functional>
#include <optional>

#include "gun/Reload.h"
#include "gun/ShootRules.h"
#include "gun/BoltRules.h"
#include "gun/AttachmentRules.h"
#include "gun/ShootTiming.h"
#include "gun/InventoryAmmoRules.h"
#include "pack/GunData.h"
#include "pack/ResourceId.h"

// The object gun logic scripts receive as `api`, after TACZ's ModernKineticGunScriptAPI.
// It works on a copy of the gun's state; the caller writes `ammo` back to the item afterwards.
// Delayed Lua closures own this view; adapters refresh/commit only the same hold.
namespace tacz::lua {

class GunLogic;

struct ScriptApi {
    pack::ResourceId        gunId;
    pack::GunData const*    data = nullptr;
    gun::GunAmmo            ammo;
    gun::HeatState          heat;
    bool                    heatStored = false;
    std::optional<int>      dummyAmmo; // read-only IGun reserve view, refreshed by adapter
    int                     maxAmmo        = 0; // ammo_amount (extended magazines come with attachments)
    int                     magExtentLevel = 0;
    std::optional<pack::FireMode> fireMode;
    std::optional<int> attachmentRpm; // RpmModifier cache of the held gun; unset leaves the pack rpm

    bool needCheckAmmo = true; // LivingEntityAmmoCheck.needCheckAmmo: not creative
    bool consumesAmmo  = true; // consumesAmmoOrNot: shooting uses ammo (creative too, TACZ default)

    gun::ReloadStateType reloadState  = gun::ReloadStateType::NotReloading;
    int64_t              reloadTimeMs = 0; // since the reload started
    int64_t              nowMs        = 0;
    float                aimingProgress = 0;
    float                chargeProgress = 0; // last accepted trigger's pre-consumption amount, as Java
    bool                 isBolting = false;
    int64_t              boltNowMs = 0; // deterministic clock when boltClock is unset
    int64_t              boltTimestamp = 0; // caller reads back after script calls
    std::function<int64_t()> boltClock; // server wall clock, sampled on each getBoltTime
    gun::NbtReader readNbt; // caller-owned item user data, read only during the hook

    // Removes up to n rounds of the gun's ammo from the shooter's inventory; returns how many.
    std::function<int(int)> extractAmmo;
    // Only the authoritative adapter installs this. Client calls are no-ops.
    std::function<int(ScriptApi&, int, int)> unload;
    // Whether the shooter carries any of the gun's ammo.
    std::function<bool()> inventoryHasAmmo;

    // Refresh item/player views before each Lua API call, commit mutations after.
    // Both closures own their original-item context, never a borrowed NBT pointer.
    std::function<void(ScriptApi&)> refresh;
    std::function<void(ScriptApi const&)> commit;
    std::function<bool()> alive;
    std::function<bool()> sameHold;
    std::function<int64_t()> wallClock;
    std::function<int64_t()> previousShot;
    std::function<void(int64_t)> adjustShot;
    // Called once per shootOnce to capture mode, bullets/speed and inaccuracy.
    std::function<std::function<bool()>(ScriptApi&, bool)> prepareRound;

    void refreshView() { if (refresh) refresh(*this); }
    void commitView() const { if (commit) commit(*this); }
    [[nodiscard]] int64_t getCurrentTimestamp() const { return wallClock ? wallClock() : nowMs; }
    [[nodiscard]] int64_t getLastShootTimestamp() const { return previousShot ? previousShot() : -1; }
    [[nodiscard]] int64_t getShootInterval() const { return std::max<int64_t>(gun::triggerIntervalMs(*data, fireMode, heat.amount, attachmentRpm) - 5, 0); }
    void adjustShootInterval(int64_t alpha) { if (adjustShot) adjustShot(alpha); }

    [[nodiscard]] bool hasHeatData() const { return data && data->heat.has_value(); }
    [[nodiscard]] float getHeatAmount() const { return heat.amount; }
    void setHeatAmount(float amount) { heat.amount = gun::storedHeat(amount); heatStored = true; }
    [[nodiscard]] bool isOverheatLocked() const { return heat.locked; }
    void setOverheatLocked(bool locked) { heat.locked = locked; heatStored = true; }
    [[nodiscard]] float getHeatMax() const { return hasHeatData() ? data->heat->max : 0.f; }
    [[nodiscard]] float getHeatPerShot() const { return hasHeatData() ? data->heat->perShot : 0.f; }
    [[nodiscard]] float getHeatMinRpm() const { return hasHeatData() ? data->heat->minRpmMod : 0.f; }
    [[nodiscard]] float getHeatMaxRpm() const { return hasHeatData() ? data->heat->maxRpmMod : 0.f; }
    [[nodiscard]] float getHeatMinInaccuracy() const { return hasHeatData() ? data->heat->minInaccuracy : 0.f; }
    [[nodiscard]] float getHeatMaxInaccuracy() const { return hasHeatData() ? data->heat->maxInaccuracy : 0.f; }
    [[nodiscard]] int64_t getOverheatTime() const { return hasHeatData() ? data->heat->overHeatTime : 0; }
    [[nodiscard]] int64_t getCoolingDelay() const { return hasHeatData() ? data->heat->coolingDelay : 0; }
    [[nodiscard]] float calcHeatReduction(int64_t timestamp) const {
        return hasHeatData() ? gun::heatReduction(*data->heat, getCurrentTimestamp(), timestamp) : 0.f;
    }
    void handleShootHeat() { if (hasHeatData()) { gun::addShotHeat(*data->heat, heat); heatStored = true; } }
    void defaultTickHeat(int64_t timestamp) {
        if (hasHeatData()) gun::coolHeat(*data->heat, heat, getCurrentTimestamp(), timestamp);
    }

    // Set by GunLogic for the script data cache (ShooterDataHolder.scriptData).
    GunLogic* logic      = nullptr;
    int64_t   shooterKey = 0;

    [[nodiscard]] pack::Bolt bolt() const { return data->bolt.value_or(pack::Bolt::OpenBolt); }
    [[nodiscard]] int getBoltByInt() const {
        if (!data || !data->bolt) return 0;
        switch (*data->bolt) {
        case pack::Bolt::ManualAction: return 1;
        case pack::Bolt::ClosedBolt: return 2;
        case pack::Bolt::OpenBolt: return 3;
        }
        return 0;
    }
    int unloadAmmo(int barrel, int amount) {
        if ((barrel != 0 && barrel != 1) || amount < -1 || !data || useInventoryAmmo() || !unload) return 0;
        return unload(*this, barrel, amount);
    }
    [[nodiscard]] bool useInventoryAmmo() const { return data->reload.type == pack::FeedType::Inventory; }
    [[nodiscard]] bool useDummyAmmo() const { return dummyAmmo.has_value(); }
    [[nodiscard]] int getDummyAmmoAmount() const { return std::max(0, dummyAmmo.value_or(0)); }

    [[nodiscard]] int  getNeededAmmoAmount() const { return maxAmmo - ammo.magazine; }
    [[nodiscard]] int  getAmmoAmount() const { return ammo.magazine; }
    [[nodiscard]] int  getMaxAmmoCount() const { return maxAmmo; }
    [[nodiscard]] int  getMagExtentLevel() const { return magExtentLevel; }
    [[nodiscard]] bool hasAmmoInBarrel() const { return bolt() != pack::Bolt::OpenBolt && ammo.barrel; }
    void               setAmmoInBarrel(bool value) { ammo.barrel = value; }

    // Returns what did not fit.
    int putAmmoInMagazine(int amount) {
        if (amount < 0) return 0;
        int total = ammo.magazine + amount;
        if (total > maxAmmo) {
            ammo.magazine = maxAmmo;
            return total - maxAmmo;
        }
        ammo.magazine = total;
        return 0;
    }

    // Returns how many were removed.
    int removeAmmoFromMagazine(int amount) {
        if (amount < 0) return 0;
        if (ammo.magazine < amount) {
            int removed   = ammo.magazine;
            ammo.magazine = 0;
            return removed;
        }
        ammo.magazine -= amount;
        return amount;
    }

    int consumeAmmoFromPlayer(int needed) {
        if (needed <= 0) return 0;
        if (useInventoryAmmo() && !isReloadingNeedConsumeAmmo()) return needed;
        return extractAmmo ? std::max(extractAmmo(needed), 0) : 0;
    }

    [[nodiscard]] bool isReloadingNeedConsumeAmmo() const { return needCheckAmmo && !data->reload.infinite; }

    [[nodiscard]] bool hasAmmoToConsume() const {
        if (!isReloadingNeedConsumeAmmo()) return true;
        return inventoryHasAmmo && inventoryHasAmmo();
    }

    bool reduceAmmoOnce() {
        return useInventoryAmmo()
            ? gun::reduceInventoryAmmoOnce(bolt(), ammo, hasAmmoToConsume(), [&](int n) { return consumeAmmoFromPlayer(n); })
            : gun::reduceAmmoOnce(bolt(), ammo);
    }

    // TACZ FireMode ordinals: AUTO 0, SEMI 1, BURST 2, UNKNOWN 3.
    [[nodiscard]] int getFireMode() const { return fireMode ? static_cast<int>(*fireMode) : 3; }
    [[nodiscard]] bool hasChargeData() const { return data && data->chargeDataFor(fireMode); }
    [[nodiscard]] float getChargeProgress() const { return chargeProgress; }
    [[nodiscard]] float getMaxCharge() const {
        auto charge = data ? data->chargeDataFor(fireMode) : nullptr;
        return charge ? charge->maxCharge : 0.f;
    }
    [[nodiscard]] float getFireThreshold() const {
        auto charge = data ? data->chargeDataFor(fireMode) : nullptr;
        return charge ? charge->fireThreshold : 0.f;
    }
    [[nodiscard]] float getChargeRatio() const {
        auto max = getMaxCharge();
        return max > 0 ? std::clamp(getChargeProgress() / max, 0.f, 1.f) : 0.f;
    }
    // Java long subtraction wraps; preserve it without C++ signed overflow.
    static int64_t subtractTime(int64_t a, int64_t b) {
        return std::bit_cast<int64_t>(static_cast<uint64_t>(a) - static_cast<uint64_t>(b));
    }
    // ModernKineticGunScriptAPI.java:312-317,372-374. Inactive even inside start_bolt.
    [[nodiscard]] int64_t getBoltTime() const {
        return isBolting ? subtractTime(boltClock ? boltClock() : boltNowMs, boltTimestamp) : 0;
    }
    void adjustBoltTime(int64_t alpha) { boltTimestamp = subtractTime(boltTimestamp, alpha); }
    [[nodiscard]] std::string getAttachment(std::string const& type) const {
        return gun::getAttachment(data ? &data->allowAttachmentTypes : nullptr, readNbt, type);
    }
};

// ModernKineticGunItem.java:340-359. Feed can precede OR follow the action time.
inline bool defaultTickBolt(ScriptApi& api) {
    auto action = gun::boltMillis(api.data->boltActionTime);
    auto feed = api.data->boltFeedTime == -1.f ? action : gun::boltMillis(api.data->boltFeedTime);
    if (api.getBoltTime() < feed) return true;
    if (!api.hasAmmoInBarrel()) {
        if (api.useInventoryAmmo()) {
            if (api.consumeAmmoFromPlayer(1) == 1) api.setAmmoInBarrel(true);
        } else if (api.removeAmmoFromMagazine(1) != 0) api.setAmmoInBarrel(true);
    }
    return api.getBoltTime() < action;
}

// ModernKineticGunItem.defaultTickReload + defaultReloadFinishing, for guns without a
// tick_reload script function.
inline gun::ReloadState defaultTickReload(ScriptApi& api) {
    using gun::ReloadStateType;
    auto const& reload = api.data->reload;
    auto        old    = api.reloadState;
    auto        ms     = [](float seconds) { return static_cast<int64_t>(seconds * 1000); };

    gun::ReloadState next;
    auto stage = [&](float feed, float finish, ReloadStateType feeding, ReloadStateType finishing) {
        if (api.reloadTimeMs < ms(feed)) next = {feeding, ms(feed) - api.reloadTimeMs};
        else if (api.reloadTimeMs < ms(finish)) next = {finishing, ms(finish) - api.reloadTimeMs};
        else next = {};
    };
    if (gun::isReloadingEmpty(old)) {
        stage(reload.feed.empty, reload.cooldown.empty, ReloadStateType::EmptyFeeding, ReloadStateType::EmptyFinishing);
    } else if (gun::isReloadingTactical(old)) {
        stage(reload.feed.tactical, reload.cooldown.tactical, ReloadStateType::TacticalFeeding, ReloadStateType::TacticalFinishing);
    }

    bool finishedFeeding = (old == ReloadStateType::EmptyFeeding || old == ReloadStateType::TacticalFeeding) && next.type != old;
    if (finishedFeeding) {
        bool tactical = old == ReloadStateType::TacticalFeeding;
        int  needed   = api.getNeededAmmoAmount();
        bool consume  = api.needCheckAmmo && !reload.infinite;
        switch (reload.type.value_or(pack::FeedType::Magazine)) {
        case pack::FeedType::Magazine:
            api.putAmmoInMagazine(consume ? api.consumeAmmoFromPlayer(needed) : needed);
            break;
        case pack::FeedType::Fuel:
            api.putAmmoInMagazine(consume ? needed * api.consumeAmmoFromPlayer(1) : needed);
            break;
        default:
            break; // TACZ: not implemented
        }
        if (!tactical && (api.bolt() == pack::Bolt::ManualAction || api.bolt() == pack::Bolt::ClosedBolt)) {
            if (api.removeAmmoFromMagazine(1) != 0) api.setAmmoInBarrel(true);
        }
    }
    return next;
}

} // namespace tacz::lua
