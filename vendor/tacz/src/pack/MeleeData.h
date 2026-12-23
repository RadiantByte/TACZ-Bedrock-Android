#pragma once

#include <optional>
#include <string>
#include <vector>
#include "pack/ResourceId.h"

namespace tacz::pack {

// Java GunDefaultMeleeData and attachment.MeleeData share these primitive fields.
// They do not share knockback defaults, animation_type or effects.
struct MeleeSourceData {
    float distance = 1;
    float rangeAngle = 30;
    float cooldown = 0;
    float damage = 0;
    float knockback = 0;
    float prep = 0.1f;
};
struct GunDefaultMeleeData : MeleeSourceData {
    std::optional<std::string> animationType = "melee_push";
    GunDefaultMeleeData() { knockback = 0.2f; }
};
struct GunMeleeData {
    float distance = 1;
    float cooldown = 1;
    std::optional<GunDefaultMeleeData> defaultMelee;
};
struct MeleeEffectData {
    std::optional<ResourceId> id;
    int time = 0; // seconds, Java EffectData uses int
    int amplifier = 0;
    bool hideParticles = false;
};
struct AttachmentMeleeData : MeleeSourceData {
    std::optional<std::vector<std::optional<MeleeEffectData>>> effects = std::vector<std::optional<MeleeEffectData>>{};
};

} // namespace tacz::pack
