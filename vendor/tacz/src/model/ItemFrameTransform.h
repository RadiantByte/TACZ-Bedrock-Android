#pragma once

#include "model/ThirdPersonTransform.h"

namespace tacz::model {

inline glm::mat4 fixedPlacement(GeoModel const& model, std::optional<std::array<float, 3>> const& scale) {
    auto sanitized = sanitizeTransformScale(scale);
    auto matrix = thirdPersonHandBasis()
        * thirdPersonPositioningInverse(model, model.path(model.find("fixed")), sanitized);
    matrix = glm::translate(matrix, {0, 1.5f, 0});
    matrix = glm::scale(matrix, sanitized);
    return glm::translate(matrix, {0, -1.5f, 0});
}

inline glm::mat4 fixedAttachmentPlacement() {
    auto display = glm::rotate(glm::mat4(1.f), glm::radians(180.f), {0, 1, 0});
    return glm::rotate(display * thirdPersonHandBasis(), glm::radians(-90.f), {0, 1, 0});
}

inline glm::mat4 fixedSlotIconPlacement() {
    return glm::rotate(glm::mat4(1.f), glm::radians(180.f), {0, 1, 0}) * slotIconBasis();
}

// Relative to the block corner. Local -Z points outward from the backing surface.
inline glm::mat4 itemFrameSurfaceTransform(int facingDirection, float itemRotationDeg) {
    constexpr std::array<glm::vec3, 6> normals{{
        {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}
    }};
    constexpr std::array<float, 6> facingDegrees{90.f, -90.f, 180.f, 0.f, -90.f, 90.f};
    if (facingDirection < 0 || facingDirection >= static_cast<int>(normals.size())) facingDirection = 2;
    if (!std::isfinite(itemRotationDeg)) itemRotationDeg = 0.f;

    auto matrix = glm::translate(glm::mat4(1.f), glm::vec3(0.5f) - (7.f / 16.f) * normals[facingDirection]);
    auto facingAxis = facingDirection < 2 ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
    matrix = glm::rotate(matrix, glm::radians(facingDegrees[facingDirection]), facingAxis);
    matrix = glm::rotate(matrix, glm::radians(itemRotationDeg), {0, 0, 1});
    matrix = glm::rotate(matrix, glm::radians(180.f), {0, 1, 0});
    return glm::scale(matrix, glm::vec3(0.5f));
}

} // namespace tacz::model
