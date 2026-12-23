#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include "pack/GunData.h"
#include "gun/HitInput.h"
#include "gun/NativeCrawl.h"

namespace tacz::gun {

enum class RecoilPushType { Ground, Air, Sneak, Crawl };
inline char const* recoilPushTypeName(RecoilPushType type) {
    switch (type) {
    case RecoilPushType::Air: return "air";
    case RecoilPushType::Sneak: return "sneak";
    case RecoilPushType::Crawl: return "crawl";
    default: return "ground";
    }
}

inline bool finiteRecoilPush(pack::GunRecoilPushData const& data) {
    return std::isfinite(data.groundStrength) && std::isfinite(data.airStrength)
        && (!data.sneakStrength || std::isfinite(*data.sneakStrength))
        && (!data.crawlStrength || std::isfinite(*data.crawlStrength))
        && std::isfinite(data.projectileMultiplier);
}
inline bool finiteRecoilVector(glm::dvec3 value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

struct RecoilPushPose {
    bool player = true;
    bool passenger = false;
    bool onGround = false;
    bool sneaking = false;
    bool crawling = false; // raw native flags, adapted here just like other gun consumers
    bool swimming = false;
};
struct RecoilPushStrength {
    RecoilPushType type = RecoilPushType::Ground;
    double value = 0;
};

inline RecoilPushStrength recoilPushStrength(pack::GunRecoilPushData const& data,
    RecoilPushPose pose, int bulletAmount) {
    if (!pose.player || pose.passenger || !finiteRecoilPush(data)) return {};
    bool crawl = nativeCrawl(pose.crawling, pose.swimming);
    bool ground = pose.onGround || crawl;
    auto type = !ground ? RecoilPushType::Air : crawl ? RecoilPushType::Crawl
        : pose.sneaking ? RecoilPushType::Sneak : RecoilPushType::Ground;
    double strength = type == RecoilPushType::Air ? data.airStrength
        : type == RecoilPushType::Crawl ? data.crawlStrength.value_or(data.groundStrength)
        : type == RecoilPushType::Sneak ? data.sneakStrength.value_or(data.groundStrength)
        : data.groundStrength;
    strength = std::clamp(strength, 0.0, 4.0);
    // Zero avoids 0 * overflow. Overflow of positive finite factors saturates,
    // as Java's final clamp does; non-finite source values are rejected above.
    if (data.perProjectile && strength > 0)
        strength *= static_cast<double>(std::max(bulletAmount, 1)) * std::max(data.projectileMultiplier, 0.0);
    return {type, std::clamp(strength, 0.0, 4.0)};
}

struct RecoilPushMotion {
    RecoilPushType type;
    double strength;
    glm::dvec3 velocity;
};
// Called only after the actual cycle's ammo/heat gates. A null result never
// schedules motion for later: units are velocity per tick, without elapsed time.
inline std::optional<RecoilPushMotion> recoilPushMotion(
    std::optional<pack::GunRecoilPushData> const& data, RecoilPushPose pose,
    int bulletAmount, glm::dvec3 direction, glm::dvec3 velocity) {
    if (!data || !finiteRecoilVector(direction) || !finiteRecoilVector(velocity)) return {};
    auto strength = recoilPushStrength(*data, pose, bulletAmount);
    if (strength.value <= 0) return {};
    auto total = velocity - direction * strength.value;
    if (!finiteRecoilVector(total)) return {};
    return RecoilPushMotion{strength.type, strength.value, total};
}

} // namespace tacz::gun
