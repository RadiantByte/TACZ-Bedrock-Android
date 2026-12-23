#pragma once
#include <algorithm>
#include <cmath>
#include "gun/GunStats.h"
#include "gun/ShootRules.h"
#include "model/GunDiagram.h"
#include "pack/AttachmentEffects.h"

// Java GunPropertyDiagrams + the getPropertyDiagramsData of every AttachmentPropertyManager modifier: the base value
// of each stat (the modifier's initCache) and the value with the installed attachments applied (its eval).
namespace tacz::pack {

inline model::gundiagram::Mode diagramMode(std::optional<FireMode> mode) {
    using model::gundiagram::Mode;
    if (!mode) return Mode::Unknown;
    switch (*mode) {
    case FireMode::Auto: return Mode::Auto;
    case FireMode::Semi: return Mode::Semi;
    case FireMode::Burst: return Mode::Burst;
    }
    return Mode::Unknown;
}

inline model::gundiagram::Inputs gunDiagramInputs(GunPackRegistry const& packs, GunData const& data,
    gun::InstalledAttachments const& installed, std::optional<FireMode> mode, bool barrel,
    float globalBulletSpeed = gun::GlobalBulletSpeedModifier,
    float damageBaseMultiplier = 1.f,
    float armorIgnoreBaseMultiplier = 1.f,
    float headShotBaseMultiplier = 1.f) {
    using model::gundiagram::Stat;
    model::gundiagram::Inputs in;
    in.mode = diagramMode(mode);
    in.inventoryAmmo = data.reload.type == FeedType::Inventory;
    int chambered = barrel && data.bolt != Bolt::OpenBolt ? 1 : 0;
    in.ammoAmount = data.ammoAmount + chambered;
    in.maxAmmoCount = gun::attachmentCapacity(data, attachmentMagLevel(packs, data, installed)) + chambered;
    in.sprintTime = data.sprintTime;
    in.globalBulletSpeed = globalBulletSpeed;

    auto const* adjust = data.fireModeAdjustFor(mode);
    auto eval = [&](double base, std::string_view key, std::string_view legacy = {}) {
        return static_cast<float>(attachmentProperty(packs, data, installed, base, key, legacy));
    };
    auto stat = [&](float base, std::string_view key, std::string_view legacy = {}) {
        return Stat{base, eval(base, key, legacy)};
    };

    in.ads = stat(data.aimTime, "ads", "ads_addend");

    float speed = data.bullet.speed + (adjust ? adjust->speed : 0.f);
    in.ammoSpeed = stat(speed, "ammo_speed");

    auto const& extra = data.bullet.extraDamage;
    float armor = (extra ? extra->armorIgnore : 0.f) + (adjust ? adjust->armorIgnore : 0.f);
    in.armorIgnore = stat(armor, "armor_ignore");
    in.armorIgnore.base = std::clamp(in.armorIgnore.base * armorIgnoreBaseMultiplier, 0.f, 1.f);
    in.armorIgnore.modified = std::clamp(in.armorIgnore.modified * armorIgnoreBaseMultiplier, 0.f, 1.f);

    // DamageModifier: the first distance/damage pair, or the plain damage when there is no table.
    float damageAdjust = adjust ? adjust->damage : 0.f;
    float rawDamage = extra && !extra->damageAdjust.empty() ? extra->damageAdjust.front().damage : data.bullet.damage;
    in.damage = stat(rawDamage + damageAdjust, "damage");
    in.damage.base *= damageBaseMultiplier;
    in.damage.modified *= damageBaseMultiplier;

    // The diagram reads 0 for a gun without a damage_adjust table, while the cache itself is INT32_MAX.
    float range = extra && !extra->damageAdjust.empty() ? extra->damageAdjust.front().distance : 0.f;
    float rangeCache = extra && !extra->damageAdjust.empty() ? range : static_cast<float>(INT32_MAX);
    in.effectiveRange = {range, eval(rangeCache, "effective_range")};

    float headShot = (extra ? extra->headShotMultiplier : 0.f) + (adjust ? adjust->headShotMultiplier : 0.f);
    in.headShot = stat(headShot, "head_shot");
    in.headShot.base *= headShotBaseMultiplier;
    in.headShot.modified *= headShotBaseMultiplier;

    // InaccuracyModifier: plain "inaccuracy" covers stand and move, the other states have their own keys.
    auto inaccuracy = [&](InaccuracyType type) {
        float base = gun::inaccuracy(data, mode, type);
        return Stat{base, attachmentInaccuracy(packs, data, installed, type, base)};
    };
    in.hipfire = inaccuracy(InaccuracyType::Stand);
    in.sneak = inaccuracy(InaccuracyType::Sneak);
    in.lie = inaccuracy(InaccuracyType::Lie);
    in.aim = inaccuracy(InaccuracyType::Aim);

    float knockback = data.bullet.knockback + (adjust ? adjust->knockback : 0.f);
    in.knockback = stat(knockback, "knockback");

    float pierce = static_cast<float>(data.bullet.pierce);
    in.pierce = {pierce, static_cast<float>(model::gundiagram::javaRound(attachmentProperty(packs, data, installed, pierce, "pierce")))};

    // RecoilModifier: the largest absolute value of the first keyframe, evaluated with the gun's recoil modifiers.
    auto recoil = [&](std::vector<RecoilKeyFrame> const& frames, char const* axis) {
        float base = 0;
        if (!frames.empty() && frames.front().value.size() >= 2)
            base = std::max(std::fabs(frames.front().value[0]), std::fabs(frames.front().value[1]));
        return Stat{base, static_cast<float>(gun::evaluateModifiers(base, attachmentRecoil(packs, data, installed, axis)))};
    };
    in.pitch = recoil(data.recoil.pitch, "pitch");
    in.yaw = recoil(data.recoil.yaw, "yaw");

    // RpmModifier: a burst gun shows its burst rate on both sides.
    if (mode == FireMode::Burst) {
        float bpm = static_cast<float>(std::max(data.burst.bpm, 1));
        in.rpm = {bpm, bpm};
    } else {
        float rpm = static_cast<float>(gun::roundsPerMinute(data, mode));
        in.rpm = {rpm, static_cast<float>(model::gundiagram::javaRound(attachmentProperty(packs, data, installed, rpm, "rpm")))};
    }

    in.weight = stat(data.weight, "weight_modifier", "weight");
    return in;
}

} // namespace tacz::pack
