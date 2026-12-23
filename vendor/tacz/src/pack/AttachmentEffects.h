#pragma once
#include "gun/AllowAttachment.h"
#include "gun/AttachmentEffects.h"
#include "gun/GunStats.h"
#include "gun/InstalledAttachments.h"
#include "gun/Melee.h"
#include "gun/RecoilPush.h"
#include "gun/ShootRules.h"
#include "pack/BuiltInAttachments.h"
#include "pack/GunPackLoader.h"

namespace tacz::pack {
inline std::optional<ResourceId> effectiveSlotAttachmentId(
    GunData const&                   gun,
    gun::InstalledAttachments const& installed,
    size_t                           slot
) {
    if (slot >= installed.size()) return std::nullopt;
    if (!installed[slot].empty() && installed[slot] != gun::EmptyAttachment) {
        return ResourceId::parse(installed[slot]);
    }
    if (slot < gun.builtInAttachments.size() && gun.builtInAttachments[slot]
        && gun.builtInAttachments[slot]->displayAttachment) {
        return gun.builtInAttachments[slot]->displayAttachment;
    }
    return std::nullopt;
}
inline AttachmentDisplay const* installedScope(GunPackRegistry const& packs,gun::InstalledAttachments const& installed) {
    auto id=ResourceId::parse(installed[0]);
    auto entry=id ? packs.attachment(*id) : nullptr;
    return entry && (entry->index.type=="scope" || entry->index.type=="SCOPE") && entry->index.display
        ? packs.attachmentDisplay(*entry->index.display) : nullptr;
}
inline AttachmentDisplay const* installedScope(
    GunPackRegistry const&           packs,
    GunData const&                   gun,
    gun::InstalledAttachments const& installed
) {
    auto id=effectiveSlotAttachmentId(gun,installed,0);
    auto entry=id ? packs.attachment(*id) : nullptr;
    return entry && (entry->index.type=="scope" || entry->index.type=="SCOPE") && entry->index.display
        ? packs.attachmentDisplay(*entry->index.display) : nullptr;
}
inline nlohmann::json const* attachmentEffectData(GunPackRegistry const& packs,GunData const& gun,
    gun::InstalledAttachments const& installed,size_t slot) {
    auto id=ResourceId::parse(installed[slot]);
    auto entry=id ? packs.attachment(*id) : nullptr;
    if (!entry || (entry->index.type!=gun::AttachmentTypes[slot].serialized
        && entry->index.type!=gun::AttachmentTypes[slot].constant)) return nullptr;
    if (gun.exclusiveAttachments.is_object()) {
        auto it=gun.exclusiveAttachments.find(id->toString());
        if (it!=gun.exclusiveAttachments.end() && it->is_object()) return &*it;
    }
    return &entry->data.raw;
}
inline int attachmentMagLevel(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed) {
    auto raw=attachmentEffectData(packs,data,installed,5);
    if (!raw) return 0;
    auto it=raw->find("extended_mag_level");
    return it!=raw->end() && it->is_number_integer() ? gun::extendedMagLevel(it->get<int>()) : 0;
}
inline std::vector<gun::StaticModifier> attachmentModifiers(GunPackRegistry const& packs,GunData const& data,
    gun::InstalledAttachments const& installed,std::string_view key,std::string_view legacy={}) {
    std::vector<gun::StaticModifier> result;
    for (size_t i=0;i<installed.size();++i) if (!installed[i].empty())
        if (auto raw=attachmentEffectData(packs,data,installed,i)) {
            result.push_back(gun::propertyModifier(*raw,key,legacy));
        }
    return result;
}
inline double attachmentProperty(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed,
    double base,std::string_view key,std::string_view legacy={}) {
    return gun::evaluateModifiers(base,attachmentModifiers(packs,data,installed,key,legacy));
}
inline std::vector<gun::StaticModifier> attachmentRecoil(GunPackRegistry const& packs,GunData const& data,
    gun::InstalledAttachments const& installed,std::string_view axis) {
    std::vector<gun::StaticModifier> result;
    for (size_t i=0;i<installed.size();++i) if (!installed[i].empty())
        if (auto raw=attachmentEffectData(packs,data,installed,i)) {
            auto modern=gun::effectField(*raw,"recoil");
            gun::StaticModifier modifier;
            if (modern && !modern->is_null()) modifier=gun::staticModifier(gun::effectField(*modern,axis));
            else if (auto legacy=gun::effectField(*raw,"recoil_modifier"))
                modifier.percent=gun::effectNumber(gun::effectField(*legacy,axis),0);
            result.push_back(modifier);
        }
    return result;
}
// RpmModifier cache: the gun's rpm for the mode with the installed modifiers applied, rounded like Java's
// (int) Math.round. GunData.getShootInterval clamps it to 1..1200 afterwards.
inline int attachmentRpm(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed,
    std::optional<FireMode> mode) {
    return gun::roundToInt(attachmentProperty(packs,data,installed,gun::roundsPerMinute(data,mode),"rpm"));
}
// ModernKineticGunItem.java:345-356: extended mag matching #tacz:intrinsic/slug forces bullet_amount = 1.
inline int attachmentBulletAmount(
    GunPackRegistry const&           packs,
    GunData const&                   data,
    gun::InstalledAttachments const& installed
) {
    if (installed.size() > 5 && !installed[5].empty()
        && gun::tagContains("tacz:intrinsic/slug", installed[5], packs.ruleTags())) {
        return 1;
    }
    return std::max(data.bullet.bulletAmount, 1);
}

// IgniteModifier.java:35-54: OR-reduce gun base ignite flags with all installed attachment ignite modifiers.
inline Ignite attachmentIgnite(
    GunPackRegistry const&           packs,
    GunData const&                   data,
    gun::InstalledAttachments const& installed
) {
    Ignite out = data.bullet.ignite;
    for (size_t i = 0; i < installed.size(); ++i) {
        if (installed[i].empty()) continue;
        auto const* raw = attachmentEffectData(packs, data, installed, i);
        if (!raw) continue;
        auto const* ig = gun::effectField(*raw, "ignite");
        if (!ig || ig->is_null()) continue;
        if (ig->is_boolean()) {
            bool const v = ig->get<bool>();
            out.entity = out.entity || v;
            out.block  = out.block || v;
        } else if (ig->is_object()) {
            if (auto const* e = gun::effectField(*ig, "entity"); e && e->is_boolean()) {
                out.entity = out.entity || e->get<bool>();
            }
            if (auto const* b = gun::effectField(*ig, "block"); b && b->is_boolean()) {
                out.block = out.block || b->get<bool>();
            }
        }
    }
    return out;
}

// ExplosionModifier.java:36-79: evaluate explosion modifiers over gun base (or Java default fallback).
inline std::optional<ExplosionData> attachmentExplosion(
    GunPackRegistry const&           packs,
    GunData const&                   data,
    gun::InstalledAttachments const& installed
) {
    ExplosionData base = data.bullet.explosion.value_or(ExplosionData{false, 0.5f, 2.0f, false, false, 30.0f});
    std::vector<gun::StaticModifier> radiusMods;
    std::vector<gun::StaticModifier> damageMods;
    std::vector<gun::StaticModifier> delayMods;
    bool explode      = base.explode;
    bool knockback    = base.knockback;
    bool destroyBlock = base.destroyBlock;
    bool anyExplode   = false;
    for (size_t i = 0; i < installed.size(); ++i) {
        if (installed[i].empty()) continue;
        auto const* raw = attachmentEffectData(packs, data, installed, i);
        if (!raw) continue;
        auto const* exp = gun::effectField(*raw, "explosion");
        if (!exp || !exp->is_object()) continue;
        anyExplode = true;
        if (auto const* f = gun::effectField(*exp, "explode"); f && f->is_boolean()) {
            explode = explode || f->get<bool>();
        }
        if (auto const* f = gun::effectField(*exp, "knockback"); f && f->is_boolean()) {
            knockback = knockback || f->get<bool>();
        }
        if (auto const* f = gun::effectField(*exp, "destroy_block"); f && f->is_boolean()) {
            destroyBlock = destroyBlock || f->get<bool>();
        }
        radiusMods.push_back(gun::propertyModifier(*exp, "radius"));
        damageMods.push_back(gun::propertyModifier(*exp, "damage"));
        delayMods.push_back(gun::propertyModifier(*exp, "delay"));
    }
    if (!explode) return std::nullopt;
    if (anyExplode) {
        base.explode      = true;
        base.knockback    = knockback;
        base.destroyBlock = destroyBlock;
        base.radius       = static_cast<float>(gun::evaluateModifiers(base.radius, radiusMods));
        base.damage       = static_cast<float>(gun::evaluateModifiers(base.damage, damageMods));
        base.delay        = static_cast<float>(gun::evaluateModifiers(base.delay, delayMods));
    }
    return base;
}

// RecoilPushModifier.java:36-42: last non-null attachment recoil_push in slot order replaces gun base.
inline std::optional<GunRecoilPushData> attachmentRecoilPush(
    GunPackRegistry const&           packs,
    GunData const&                   data,
    gun::InstalledAttachments const& installed
) {
    std::optional<GunRecoilPushData> out = data.recoilPush;
    for (size_t i = 0; i < installed.size(); ++i) {
        if (installed[i].empty()) continue;
        auto const* raw = attachmentEffectData(packs, data, installed, i);
        if (!raw) continue;
        auto const* push = gun::effectField(*raw, "recoil_push");
        if (!push || !push->is_object()) continue;
        GunRecoilPushData value;
        if (auto const* f = gun::effectField(*push, "ground_strength"); f && f->is_number()) {
            value.groundStrength = f->get<double>();
        }
        if (auto const* f = gun::effectField(*push, "air_strength"); f && f->is_number()) {
            value.airStrength = f->get<double>();
        }
        if (auto const* f = gun::effectField(*push, "sneak_strength"); f && f->is_number()) {
            value.sneakStrength = f->get<double>();
        }
        if (auto const* f = gun::effectField(*push, "crawl_strength"); f && f->is_number()) {
            value.crawlStrength = f->get<double>();
        }
        if (auto const* f = gun::effectField(*push, "per_projectile"); f && f->is_boolean()) {
            value.perProjectile = f->get<bool>();
        }
        if (auto const* f = gun::effectField(*push, "projectile_multiplier"); f && f->is_number()) {
            value.projectileMultiplier = f->get<double>();
        }
        if (gun::finiteRecoilPush(value)) {
            out = value;
        }
    }
    return out;
}

// What a bullet takes from the gun when it is fired (EntityKineticBullet's constructor reading the
// AttachmentCacheProperty, and ModernKineticGunScriptAPI.shootOnce for the speed).
struct AttachmentShot {
    double speedPerTick=0;
    gun::BulletDamage damage;
    int pierce=1;
    float knockback=0;
};
inline AttachmentShot attachmentShot(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed,
    std::optional<FireMode> mode,gun::DamageConfig const& config={}) {
    auto eval=[&](double base,std::string_view key) { return static_cast<float>(attachmentProperty(packs,data,installed,base,key)); };
    auto const* adjust=data.fireModeAdjustFor(mode);
    auto const& extra=data.bullet.extraDamage;
    AttachmentShot shot;
    shot.damage=gun::BulletDamage::from(data,mode,config);
    int const pellets = attachmentBulletAmount(packs, data, installed);
    shot.damage.pelletModifier = pellets > 1 ? 1.0f / static_cast<float>(pellets) : 1.0f;
    // DamageModifier.eval: every distance/damage pair is evaluated on its own.
    for (auto& pair:shot.damage.table) pair.damage=eval(pair.damage,"damage");
    shot.damage.effectiveRange=eval(gun::effectiveRange(data),"effective_range");
    // The cache keeps the raw sums; the clamps come after the modifiers.
    float headShot=((extra ? extra->headShotMultiplier : 0.f)+(adjust ? adjust->headShotMultiplier : 0.f))*config.headShotBase;
    shot.damage.headShot=std::max(eval(headShot,"head_shot"),0.f);
    float armorIgnore=((extra ? extra->armorIgnore : 0.f)+(adjust ? adjust->armorIgnore : 0.f))*config.armorIgnoreBase;
    shot.damage.armorIgnore=std::clamp(eval(armorIgnore,"armor_ignore"),0.f,1.f);
    shot.speedPerTick=gun::bulletSpeedPerTick(eval(data.bullet.speed+(adjust ? adjust->speed : 0.f),"ammo_speed"));
    shot.pierce=std::max(gun::roundToInt(attachmentProperty(packs,data,installed,data.bullet.pierce,"pierce")),1);
    shot.knockback=std::max(eval(data.bullet.knockback+(adjust ? adjust->knockback : 0.f),"knockback"),0.f);
    return shot;
}
// ExtraMovementModifier cache (MoveSpeed.of): the gun's movement_speed plus every installed attachment's
// movement_speed fields, each clamped to 0 or more.
inline MoveSpeed attachmentMoveSpeed(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed) {
    MoveSpeed result=data.movementSpeed;
    bool any=false;
    for (size_t i=0;i<installed.size();++i) if (!installed[i].empty())
        if (auto raw=attachmentEffectData(packs,data,installed,i))
            if (auto speed=gun::effectField(*raw,"movement_speed"); speed && speed->is_object()) {
                any=true;
                result.base+=static_cast<float>(gun::effectNumber(gun::effectField(*speed,"base"),0));
                result.aim+=static_cast<float>(gun::effectNumber(gun::effectField(*speed,"aim"),0));
                result.reload+=static_cast<float>(gun::effectNumber(gun::effectField(*speed,"reload"),0));
            }
    // Java only calls MoveSpeed.of (with its 0 floor) when some installed attachment has the modifier.
    if (any) { result.base=std::max(0.f,result.base); result.aim=std::max(0.f,result.aim); result.reload=std::max(0.f,result.reload); }
    return result;
}
// WeightModifier cache: the gun's weight with the installed modifiers (and the deprecated `weight` addend).
inline float attachmentWeight(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed) {
    return static_cast<float>(attachmentProperty(packs,data,installed,data.weight,"weight_modifier","weight"));
}
inline float attachmentFlashScale(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed) {
    return gun::muzzleFlashScale(attachmentEffectData(packs,data,installed,1));
}
inline bool attachmentUseSilenceSound(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed) {
    for (size_t i=0;i<installed.size();++i) if (!installed[i].empty())
        if (gun::useSilenceSound(attachmentEffectData(packs,data,installed,i))) return true;
    return false;
}
inline int firstPersonFireSoundDistance(GunData const& data, bool silenced) {
    double const base = silenced ? gun::DefaultGunSilenceSoundDistance : gun::DefaultGunFireSoundDistance;
    double const mult = silenced ? data.fireSound.silenceMultiplier : data.fireSound.fireMultiplier;
    return std::max(1, gun::roundToInt(base * mult));
}
inline int attachmentBroadcastSoundDistance(
    GunPackRegistry const&           packs,
    GunData const&                   data,
    gun::InstalledAttachments const& installed,
    int                              baseDistance = gun::DefaultGunFireSoundDistance
) {
    std::vector<gun::StaticModifier> modifiers;
    for (size_t i = 0; i < installed.size(); ++i) if (!installed[i].empty())
        if (auto raw = attachmentEffectData(packs, data, installed, i))
            modifiers.push_back(gun::silenceDistanceModifier(raw));
    double const distance = gun::evaluateModifiers(static_cast<double>(std::max(0, baseDistance)), modifiers);
    return std::max(0, gun::roundToInt(distance));
}
inline AttachmentMeleeData const* attachmentMeleeData(GunPackRegistry const& packs,gun::InstalledAttachments const& installed,size_t slot) {
    if (slot>=installed.size() || installed[slot].empty()) return nullptr;
    auto id=ResourceId::parse(installed[slot]);
    auto entry=id ? packs.attachment(*id) : nullptr;
    if (!entry || (entry->index.type!=gun::AttachmentTypes[slot].serialized
        && entry->index.type!=gun::AttachmentTypes[slot].constant)) return nullptr;
    return entry->data.melee ? &*entry->data.melee : nullptr;
}
inline std::optional<gun::melee::Action> resolveGunMelee(GunPackRegistry const& packs,GunData const& data,
    gun::InstalledAttachments const& installed) {
    return gun::melee::resolve(data.melee,attachmentMeleeData(packs,installed,1),attachmentMeleeData(packs,installed,2));
}
inline float attachmentInaccuracy(GunPackRegistry const& packs,GunData const& data,gun::InstalledAttachments const& installed,
    InaccuracyType type,float base) {
    auto key=type==InaccuracyType::Aim ? "aim_inaccuracy" : type==InaccuracyType::Sneak ? "sneak_inaccuracy"
        : type==InaccuracyType::Lie ? "lie_inaccuracy" : "inaccuracy";
    auto legacy=type==InaccuracyType::Aim || type==InaccuracyType::Sneak || type==InaccuracyType::Lie ? "" : "inaccuracy_addend";
    return static_cast<float>(attachmentProperty(packs,data,installed,base,key,legacy));
}
} // namespace tacz::pack
