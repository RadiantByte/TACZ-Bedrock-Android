#pragma once

#include <array>
#include <climits>
#include <cmath>

#include "gun/BulletHit.h"

namespace tacz::gun::explosion {

// EntityKineticBullet decrements at tick start, then detonates on the NEXT tick.
inline int delayTicks(float seconds) {
    float ticks = seconds * 20.0f;
    if (std::isnan(ticks)) return 1; // Java float-to-int: NaN becomes zero.
    if (ticks <= -1 || ticks >= static_cast<float>(INT_MAX)) return INT_MAX;
    return std::max(static_cast<int>(ticks), 1);
}
inline bool fuseDue(int& remaining) {
    if (remaining > 0) { --remaining; return false; }
    return true;
}
inline bool stopsAfterEntity(bool explosive, int remainingPierce) {
    return explosive || remainingPierce < 1;
}

// ProjectileExplosion queries floor(center +/- radius +/- 1), not a 2*radius cube.
inline Box scanBox(glm::dvec3 center, double radius) {
    return {glm::floor(center - radius - 1.0), glm::floor(center + radius + 1.0)};
}
inline std::array<glm::dvec3, 15> samples(Box const& b) {
    auto c = (b.min + b.max) / 2.0;
    return {{{b.min.x,b.min.y,b.min.z}, {b.min.x,b.min.y,b.max.z},
        {b.min.x,b.max.y,b.min.z}, {b.max.x,b.min.y,b.min.z},
        {b.min.x,b.max.y,b.max.z}, {b.max.x,b.min.y,b.max.z},
        {b.max.x,b.max.y,b.min.z}, {b.max.x,b.max.y,b.max.z},
        {b.min.x,c.y,c.z}, {b.max.x,c.y,c.z}, {c.x,b.min.y,c.z},
        {c.x,b.max.y,c.z}, {c.x,c.y,b.min.z}, {c.x,c.y,b.max.z}, c}};
}
template <class Visible>
double nearestVisibleDistance(glm::dvec3 center, Box const& box, double radius, Visible&& visible) {
    double nearest = radius * 2.0; // Java starts with the doubled radius.
    for (auto p : samples(box)) if (visible(p)) nearest = std::min(nearest, glm::length(p - center));
    return nearest;
}
inline double attenuation(double distance, double radius) {
    if (!(radius > 0) || !std::isfinite(radius) || !std::isfinite(distance) || distance < 0) return 0;
    return std::clamp(1.0 - distance / radius, 0.0, 1.0);
}
inline float damage(float power, double distance, float radius) {
    return static_cast<float>(attenuation(distance, radius)) * power;
}
inline glm::dvec3 impulse(glm::dvec3 direction, float power, float radius, double distance, int blastProtection) {
    auto length = glm::length(direction);
    if (!(length > 0)) return glm::dvec3{0};
    // Java ProtectionEnchantment uses the highest blast-protection level, 15% per level.
    float strength = static_cast<float>(attenuation(distance, radius));
    strength *= std::max(0.0f, 1.0f - std::max(blastProtection, 0) * 0.15f);
    float multiplier = power * (radius * 2.0f) / 500.0f;
    return direction / length * static_cast<double>(strength * multiplier);
}
} // namespace tacz::gun::explosion
