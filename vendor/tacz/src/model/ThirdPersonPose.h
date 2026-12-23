#pragma once

#include <algorithm>
#include <cmath>
#include <string_view>

#include <glm/trigonometric.hpp>
#include <glm/vec3.hpp>

namespace tacz::model {

struct ArmPoseDeg {
    glm::vec3 rightArm{0}, leftArm{0};
    bool valid = false;
};

inline ArmPoseDeg computeThirdPersonArmPose(
    std::string_view animationName, float headPitchDeg, float headYawDeg, float aimProgress
) {
    if (animationName.empty() || animationName == "empty") return {};

    auto clampFinite = [](float value, float min, float max) {
        return std::isfinite(value) ? std::clamp(value, min, max) : 0.f;
    };
    auto headYaw = clampFinite(headYawDeg, -180.f, 180.f);
    if (animationName == "minigun") {
        // TaCZ ThirdPersonManager.MINI_GUN uses the same arm rotations for hold and aim.
        auto bodyYaw = headYaw + glm::degrees(0.8f);
        return {
            {-glm::degrees(0.1f), bodyYaw - glm::degrees(1.0f), 0.f},
            {-glm::degrees(1.0f), bodyYaw - glm::degrees(0.1f), 0.f},
            true
        };
    }

    auto headPitch = clampFinite(headPitchDeg, -90.f, 90.f);
    auto aim = animationName == "hold" ? 0.f : clampFinite(aimProgress, 0.f, 1.f);

    // TaCZ ThirdPersonManager.DEFAULT, converted to Bedrock Euler degrees.
    auto armPitch = headPitch - glm::degrees(std::lerp(1.4f, 1.6f, aim));
    auto rightYaw = headYaw - glm::degrees(std::lerp(0.3f, 0.35f, aim));
    auto leftYaw = headYaw + glm::degrees(0.8f);
    return {{armPitch, rightYaw, 0.f}, {armPitch, leftYaw, 0.f}, true};
}

} // namespace tacz::model
