#pragma once

#include "model/ThirdPersonTransform.h"

namespace tacz::model {

inline glm::mat4 firstPersonRightHandAnchor() {
    return glm::translate(glm::mat4(1.f), {0.56f, -0.52f, -0.72f});
}

inline glm::mat4 firstPersonAttachmentPlacement() {
    // Java attachment.json's firstperson_righthand display transform (Y, X=0, Z).
    auto placement = glm::translate(firstPersonRightHandAnchor(), {1.13f / 16.f, 3.2f / 16.f, 1.13f / 16.f});
    placement = glm::rotate(placement, glm::radians(-90.f), {0, 1, 0});
    placement = glm::rotate(placement, glm::radians(25.f), {0, 0, 1});
    return glm::scale(placement, glm::vec3(0.68f)) * thirdPersonHandBasis();
}

inline glm::mat4 firstPersonAttachmentIconPlacement() {
    auto placement = glm::translate(firstPersonRightHandAnchor(), {1.13f / 16.f, 3.2f / 16.f, 1.13f / 16.f});
    placement = glm::rotate(placement, glm::radians(-90.f), {0, 1, 0});
    placement = glm::rotate(placement, glm::radians(25.f), {0, 0, 1});
    return glm::scale(placement, glm::vec3(0.68f)) * slotIconBasis();
}

inline glm::mat4 firstPersonAmmoPlacement() {
    // Java ammo.json supplies the full first-person display transform.
    return glm::scale(firstPersonRightHandAnchor(), glm::vec3(0.5f)) * thirdPersonHandBasis();
}

inline glm::mat4 firstPersonAmmoIconPlacement() {
    return glm::scale(firstPersonRightHandAnchor(), glm::vec3(0.5f)) * slotIconBasis();
}

} // namespace tacz::model
