#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>
#include <glm/glm.hpp>

namespace tacz::gun {

enum class SpreadStatus { Default, Override, Error };
struct SpreadResult {
    SpreadStatus status = SpreadStatus::Default;
    glm::dvec2 offset{0};
};
// One per actual cycle, shared across every pellet (index starts at zero).
struct SpreadBudget {
    static constexpr int Instructions = 1'000'000;
    static constexpr int PerPellet = 100'000;
    static constexpr int MaxCalls = 1024;
    int remaining = Instructions;
    int calls = 0;
};
// Values only cross into BulletSystem; no VM closures, APIs or actor pointers.
struct CycleSpread {
    std::vector<std::optional<glm::dvec2>> offsets;
    bool failed = false;
};
inline bool validSpreadOffset(glm::dvec2 offset) {
    return std::isfinite(offset.x) && std::isfinite(offset.y);
}
// EntityKineticBullet.shoot: local (x,y,8), rotateX(pitch*float DEG_TO_RAD),
// rotateY(-yaw*float DEG_TO_RAD), normalize, multiply speed. Offsets are NOT degrees.
// Normalizing before orthogonal rotations avoids finite extreme offset overflow.
inline std::optional<glm::dvec3> scriptedSpreadDirection(glm::dvec2 rotation, glm::dvec2 offset) {
    if (!validSpreadOffset(rotation) || !validSpreadOffset(offset)) return {};
    double scale = std::max({std::abs(offset.x), std::abs(offset.y), 8.0});
    glm::dvec3 local{offset.x / scale, offset.y / scale, 8.0 / scale};
    local /= std::sqrt(glm::dot(local, local));
    constexpr double rad = static_cast<double>(0.017453292F); // Mth.DEG_TO_RAD
    double pitch = rotation.x * rad, yaw = -rotation.y * rad;
    double cx = std::cos(pitch), sx = std::sin(pitch), cy = std::cos(yaw), sy = std::sin(yaw);
    glm::dvec3 xrot{local.x, local.y * cx - local.z * sx, local.y * sx + local.z * cx};
    return glm::dvec3{xrot.x * cy + xrot.z * sy, xrot.y, -xrot.x * sy + xrot.z * cy};
}

} // namespace tacz::gun
