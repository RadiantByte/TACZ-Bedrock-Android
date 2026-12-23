#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "model/GeoModel.h"

namespace tacz::model {

struct HandAlignment {
    glm::vec3 translation{0.f}; // Blocks in normalized hand-local space.
    glm::vec3 rotationDeg{0.f}; // Euler XYZ degrees in normalized hand-local space.
};

inline glm::mat4 handAlignmentMatrix(HandAlignment const& align) {
    auto finiteOrZero = [](float value) { return std::isfinite(value) ? value : 0.f; };
    auto matrix = glm::translate(glm::mat4(1.f), {
        finiteOrZero(align.translation.x), finiteOrZero(align.translation.y), finiteOrZero(align.translation.z)});
    matrix = glm::rotate(matrix, glm::radians(finiteOrZero(align.rotationDeg.x)), {1, 0, 0});
    matrix = glm::rotate(matrix, glm::radians(finiteOrZero(align.rotationDeg.y)), {0, 1, 0});
    return glm::rotate(matrix, glm::radians(finiteOrZero(align.rotationDeg.z)), {0, 0, 1});
}

inline HandAlignment defaultThirdPersonHandAlignment() {
    return {};
}

inline bool isThirdPersonWorldPass(uint8_t flags) {
    constexpr uint8_t firstPersonPass = 1 << 0;
    constexpr uint8_t worldPass = 1 << 1;
    constexpr uint8_t uiPass = 1 << 2;
    return (flags & worldPass) && !(flags & (firstPersonPass | uiPass));
}

inline bool isThirdPersonPaperDollPass(uint8_t flags) {
    constexpr uint8_t firstPersonPass = 1 << 0;
    constexpr uint8_t uiPass = 1 << 2;
    return (flags & uiPass) && !(flags & firstPersonPass);
}

inline glm::vec3 matrixBasisScale(glm::mat4 const& m) {
    return {glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))};
}

inline glm::mat4 normalizeMatrixBasisScale(glm::mat4 m) {
    auto scale = matrixBasisScale(m);
    for (int i = 0; i < 3; ++i) {
        if (std::isfinite(scale[i]) && scale[i] > 1e-4f) {
            m[i] = glm::vec4(glm::vec3(m[i]) / scale[i], m[i].w);
        }
    }
    return m;
}

inline glm::mat4 bedrockToJavaThirdPersonHandRotation() {
    // Undo Bedrock's vanilla 2D held-item rotation Rz(60) * Rx(-90) * Rz(20)
    // to recover rightItem bone space, then apply Java ItemInHandLayer's Rx(-90) * Ry(180).
    auto m = glm::rotate(glm::mat4(1.f), glm::radians(-20.f), {0, 0, 1});
    m = glm::rotate(m, glm::radians(90.f), {1, 0, 0});
    m = glm::rotate(m, glm::radians(-60.f), {0, 0, 1});
    m = glm::rotate(m, glm::radians(-90.f), {1, 0, 0});
    return glm::rotate(m, glm::radians(180.f), {0, 1, 0});
}

inline constexpr float ThirdPersonPlayerScale = 0.9375f; // 15/16 vanilla player model scale
inline constexpr float BedrockThirdPersonItemScale = 0.375f; // vanilla 2D held-item scale inside rightItem bone
inline constexpr glm::vec3 BedrockToJavaHandBoneOffset{-5.f / 16.f, 0.f, 0.f}; // undo +5px inward 2D item shift

struct SlungBodyPose {
    bool sneaking = false;
    bool crawling = false;
    bool swimming = false;
    float swimAmount = 0.f;
    float pitchDeg = 0.f;
};

inline glm::mat4 layerGunShowInModelSpace(SlungBodyPose const& pose,
    std::array<float, 3> const& pos, std::array<float, 3> const& rotate, std::array<float, 3> const& scale) {
    glm::mat4 matrix(1.f);
    float const s = std::isfinite(pose.swimAmount) ? std::clamp(pose.swimAmount, 0.f, 1.f) : 0.f;
    if (s > 0.f) {
        float const pitch = (pose.crawling && !pose.swimming)
            ? 0.f
            : (std::isfinite(pose.pitchDeg) ? std::clamp(pose.pitchDeg, -90.f, 90.f) : 0.f);
        float const pRad = glm::radians(pitch);
        // Conjugate Bedrock animation.player.crawl/swim into Y-down player model space (C^-1 * T * Rx * C).
        matrix = glm::translate(matrix, {0.f, 1.501f, 0.f});
        matrix = glm::scale(matrix, {-1.f, -1.f, 1.f});
        matrix = glm::translate(matrix, {
            0.f,
            (std::sin(pRad) * 17.f + 5.f) * s / 16.f,
            (std::cos(pRad) * 17.f) * s / 16.f
        });
        matrix = glm::rotate(matrix, glm::radians(-(90.f + pitch) * s), {1.f, 0.f, 0.f});
        matrix = glm::scale(matrix, {-1.f, -1.f, 1.f});
        matrix = glm::translate(matrix, {0.f, -1.501f, 0.f});
    } else if (pose.sneaking) {
        // Conjugate Bedrock's vanilla feet-local player.sneaking root pose and body offset
        // into Y-down player model space: (S(-1,-1,1)*T(0,-1.501,0))^-1 * sneak * (S(-1,-1,1)*T(0,-1.501,0)).
        matrix = glm::translate(matrix, {0, 1.501f, 0});
        matrix = glm::scale(matrix, {-1, -1, 1});
        matrix = glm::translate(matrix, {0, 1.25f / 16.f, 9.f / 16.f});
        matrix = glm::rotate(matrix, glm::radians(-28.f), {1, 0, 0});
        matrix = glm::translate(matrix, {0, -2.f / 16.f, 0});
        matrix = glm::scale(matrix, {-1, -1, 1});
        matrix = glm::translate(matrix, {0, -1.501f, 0});
    }
    matrix = glm::translate(matrix, {-pos[0] / 16.f, 1.5f - pos[1] / 16.f, pos[2] / 16.f});
    matrix = glm::scale(matrix, {-scale[0], -scale[1], scale[2]});
    // MathUtil.toQuaternion composes qz * qy * qx for column vectors.
    matrix = glm::rotate(matrix, glm::radians(rotate[2]), {0, 0, 1});
    matrix = glm::rotate(matrix, glm::radians(rotate[1]), {0, 1, 0});
    return glm::rotate(matrix, glm::radians(rotate[0]), {1, 0, 0});
}

inline glm::mat4 layerGunShowInModelSpace(bool sneaking,
    std::array<float, 3> const& pos, std::array<float, 3> const& rotate, std::array<float, 3> const& scale) {
    return layerGunShowInModelSpace(SlungBodyPose{.sneaking = sneaking}, pos, rotate, scale);
}

inline glm::mat4 offhandGunShowTransform(glm::vec3 entityFeetRelCamera, float bodyYawDeg, SlungBodyPose const& pose,
    std::array<float, 3> const& pos, std::array<float, 3> const& rotate, std::array<float, 3> const& scale) {
    auto matrix = glm::translate(glm::mat4(1.f), entityFeetRelCamera);
    matrix = glm::rotate(matrix, glm::radians(180.f - bodyYawDeg), {0, 1, 0});
    matrix = glm::scale(matrix, glm::vec3(ThirdPersonPlayerScale));
    // Java's two X/Y flips cancel in scale. The first flip also maps the layer
    // translation to (pos.x/16, pos.y/16 + 0.001, pos.z/16) above the feet.
    matrix = glm::scale(matrix, {-1, -1, 1});
    matrix = glm::translate(matrix, {0, -1.501f, 0});
    return matrix * layerGunShowInModelSpace(pose, pos, rotate, scale);
}

inline glm::mat4 offhandGunShowTransform(glm::vec3 entityFeetRelCamera, float bodyYawDeg, bool sneaking,
    std::array<float, 3> const& pos, std::array<float, 3> const& rotate, std::array<float, 3> const& scale) {
    return offhandGunShowTransform(entityFeetRelCamera, bodyYawDeg, SlungBodyPose{.sneaking = sneaking}, pos, rotate, scale);
}

inline glm::mat4 paperDollPlayerModelRoot(glm::mat4 const& entryMatrix, glm::vec3 const& actorRenderPos,
    float bodyYawDeg, std::optional<std::pair<float, float>> damageOrGlidingXYDeg = std::nullopt) {
    auto finiteOrZero = [](float value) { return std::isfinite(value) ? value : 0.f; };
    glm::mat4 safeEntry = entryMatrix;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            safeEntry[col][row] = finiteOrZero(safeEntry[col][row]);
        }
    }
    auto matrix = glm::translate(safeEntry, {
        finiteOrZero(actorRenderPos.x), finiteOrZero(actorRenderPos.y), finiteOrZero(actorRenderPos.z)});
    matrix = glm::rotate(matrix, glm::radians(180.f - finiteOrZero(bodyYawDeg)), {0, 1, 0});
    if (damageOrGlidingXYDeg) {
        float rotX = finiteOrZero(damageOrGlidingXYDeg->first);
        float rotY = finiteOrZero(damageOrGlidingXYDeg->second);
        if (rotX != 0.f) {
            matrix = glm::rotate(matrix, glm::radians(rotX), {1, 0, 0});
        }
        if (rotY != 0.f) {
            matrix = glm::rotate(matrix, glm::radians(rotY), {0, 1, 0});
        }
    }
    // DataDrivenRenderer::$render skips T(0, -1.5078125, 0) for UI PaperDoll players and preserves
    // the caller's UI basis scale (LivePlayerRenderer S(-30,30,1), HudPlayerRenderer S(-15,15,15)).
    matrix = glm::scale(matrix, {-1, -1, 1});
    return glm::scale(matrix, glm::vec3(ThirdPersonPlayerScale));
}

inline glm::mat4 bedrockToJavaThirdPersonHandTransform() {
    // Undo only Bedrock's 0.375 item scale (preserving world player scale AND PaperDoll UI scale),
    // undo Bedrock's 2D rotation Rz(60)*Rx(-90)*Rz(20) back to rightItem bone space, undo the +5px
    // inward 2D item offset back to the right hand palm (-6px), then apply Java ItemInHandLayer's
    // Rx(-90)*Ry(180).
    auto m = glm::scale(glm::mat4(1.f), glm::vec3(1.f / BedrockThirdPersonItemScale));
    m = glm::rotate(m, glm::radians(-20.f), {0, 0, 1});
    m = glm::rotate(m, glm::radians(90.f), {1, 0, 0});
    m = glm::rotate(m, glm::radians(-60.f), {0, 0, 1});
    m = glm::translate(m, BedrockToJavaHandBoneOffset);
    m = glm::rotate(m, glm::radians(-90.f), {1, 0, 0});
    return glm::rotate(m, glm::radians(180.f), {0, 1, 0});
}

inline glm::mat4 thirdPersonJavaHandMatrix(glm::mat4 const& rawWorldMatrix) {
    return rawWorldMatrix * bedrockToJavaThirdPersonHandTransform();
}

inline glm::vec3 sanitizeTransformScale(std::optional<std::array<float, 3>> const& raw) {
    if (!raw) return {1, 1, 1};
    for (float component : *raw) {
        if (!std::isfinite(component) || component <= 0.f) return {1, 1, 1};
    }
    return {(*raw)[0], (*raw)[1], (*raw)[2]};
}

inline glm::mat4 thirdPersonPositioningInverse(GeoModel const& model, std::vector<int> const& path, glm::vec3 const& scale) {
    auto matrix = glm::translate(glm::mat4(1.f), {0, 1.5f, 0});
    for (auto it = path.rbegin(); it != path.rend(); ++it) {
        auto const& part = model.bones[*it];
        matrix = glm::rotate(matrix, -part.rotation.x, {1, 0, 0});
        matrix = glm::rotate(matrix, -part.rotation.y, {0, 1, 0});
        matrix = glm::rotate(matrix, -part.rotation.z, {0, 0, 1});
        // GeoModel stores the converted Java BedrockPart offsets and radians.
        auto offset = -part.pivot / 16.f;
        if (part.parent < 0) offset.y += 1.5f;
        matrix = glm::translate(matrix, offset * scale);
    }
    return glm::translate(matrix, {0, -1.5f, 0});
}

inline glm::mat4 thirdPersonHandBasis() {
    // Use the incoming hand matrix as the item origin. Convert the y-down model
    // convention with the same half-turn as Java, in hand-local block units.
    return glm::scale(glm::translate(glm::mat4(1.f), {0, 1.5f, 0}), {-1, -1, 1});
}

inline glm::mat4 slotIconBasis() {
    // buildItemIconGeoModel centers 2D item cards at y_model = 1.0 (not 1.5); T(0,1,0)*S(-1,-1,1) maps y=1 -> y=0.
    return glm::scale(glm::translate(glm::mat4(1.f), {0, 1.f, 0}), {-1, -1, 1});
}

inline glm::mat4 thirdPersonAttachmentPlacement(HandAlignment const& align = HandAlignment{}) {
    // Java attachment.json applies this display transform before AttachmentItemRenderer.
    auto display = glm::translate(glm::mat4(1.f), {0, 1.f / 16.f, 1.f / 16.f});
    display = glm::scale(display, glm::vec3(0.55f));
    return handAlignmentMatrix(align) * display * thirdPersonHandBasis();
}

inline glm::mat4 thirdPersonAttachmentIconPlacement(HandAlignment const& align = HandAlignment{}) {
    auto display = glm::translate(glm::mat4(1.f), {0, 1.f / 16.f, 1.f / 16.f});
    display = glm::scale(display, glm::vec3(0.55f));
    return handAlignmentMatrix(align) * display * slotIconBasis();
}

inline glm::mat4 thirdPersonPlacement(GeoModel const& model, std::optional<std::array<float, 3>> const& scale,
    HandAlignment const& align = HandAlignment{}) {
    auto sanitized = sanitizeTransformScale(scale);
    auto matrix = handAlignmentMatrix(align) * thirdPersonHandBasis()
        * thirdPersonPositioningInverse(model, model.path(model.find("thirdperson_hand")), sanitized);
    matrix = glm::translate(matrix, {0, 1.5f, 0});
    matrix = glm::scale(matrix, sanitized);
    return glm::translate(matrix, {0, -1.5f, 0});
}

inline glm::mat4 thirdPersonAmmoIconPlacement(std::optional<std::array<float, 3>> const& scale,
    HandAlignment const& align = HandAlignment{}) {
    auto sanitized = sanitizeTransformScale(scale);
    return glm::scale(handAlignmentMatrix(align), sanitized) * slotIconBasis();
}

inline glm::mat4 groundPlacement(GeoModel const& model, std::optional<std::array<float, 3>> const& scale) {
    auto sanitized = sanitizeTransformScale(scale);
    auto matrix = thirdPersonHandBasis()
        * thirdPersonPositioningInverse(model, model.path(model.find("ground")), sanitized);
    matrix = glm::translate(matrix, {0, 1.5f, 0});
    matrix = glm::scale(matrix, sanitized);
    return glm::translate(matrix, {0, -1.5f, 0});
}

inline glm::mat4 groundAmmoIconPlacement(std::optional<std::array<float, 3>> const& scale) {
    return glm::scale(glm::mat4(1.f), sanitizeTransformScale(scale)) * slotIconBasis();
}

inline glm::mat4 groundAttachmentPlacement() {
    auto display = glm::translate(glm::mat4(1.f), {0, 2.f / 16.f, 0});
    return glm::scale(display, glm::vec3(0.5f)) * thirdPersonHandBasis();
}

inline glm::mat4 groundAttachmentIconPlacement() {
    auto display = glm::translate(glm::mat4(1.f), {0, 2.f / 16.f, 0});
    return glm::scale(display, glm::vec3(0.5f)) * slotIconBasis();
}

struct DroppedItemBobSpin {
    float y;
    float yawRad;
};

inline DroppedItemBobSpin droppedItemBobSpin(float ageTicks, float bobOffset) {
    if (!std::isfinite(ageTicks)) ageTicks = 0.f;
    if (!std::isfinite(bobOffset)) bobOffset = 0.f;
    return {std::sin(ageTicks * 0.1f + bobOffset) * 0.1f + 0.25f, ageTicks * 0.05f + bobOffset};
}

} // namespace tacz::model
