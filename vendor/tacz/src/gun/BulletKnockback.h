#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <glm/glm.hpp>

namespace tacz::gun::bulletknockback {
inline std::atomic_bool enabled{true};
inline std::atomic_bool diagnostic{false};
inline std::atomic_uint diagnosticBudget{0};
inline bool applyPart(bool modern, bool accepted, bool hasAttacker, float amount) {
    return modern && accepted && hasAttacker && amount>0;
}
inline bool takeDiagnostic() {
    if (!diagnostic.load(std::memory_order_relaxed)) return false;
    auto remaining=diagnosticBudget.load(std::memory_order_relaxed);
    while (remaining && !diagnosticBudget.compare_exchange_weak(remaining,remaining-1,std::memory_order_relaxed)) {}
    return remaining!=0;
}

// LivingEntity.hurt supplies attacker position minus victim position, NOT the
// projectile velocity. At near-coincident positions vanilla chooses a random ratio.
inline glm::dvec2 ratio(glm::dvec3 attacker, glm::dvec3 victim, glm::dvec2 fallback) {
    glm::dvec2 result{attacker.x-victim.x, attacker.z-victim.z};
    return glm::dot(result,result) < 1.0e-4 ? fallback : result;
}

// Forge's event replaces strength BEFORE vanilla multiplies by resistance.
// Returns a total velocity. Airborne victims retain Y; zero strength does not
// halve existing motion. Call once per accepted positive damage part, not tick.
inline std::optional<glm::dvec3> velocity(glm::dvec3 before, double strength,
    double resistance, glm::dvec2 ratio, bool onGround) {
    if (!std::isfinite(strength) || !std::isfinite(resistance)
        || !std::isfinite(ratio.x) || !std::isfinite(ratio.y)
        || !std::isfinite(before.x) || !std::isfinite(before.y) || !std::isfinite(before.z)) return std::nullopt;
    strength *= 1.0-std::clamp(resistance,0.0,1.0);
    if (strength <= 0) return std::nullopt;
    double length=glm::length(ratio);
    auto impulse=length < 1.0e-4 ? glm::dvec2{0} : ratio/length*strength;
    return glm::dvec3{before.x/2-impulse.x,
        onGround ? std::min(0.4,before.y/2+strength) : before.y,
        before.z/2-impulse.y};
}
} // namespace tacz::gun::bulletknockback
