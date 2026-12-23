#pragma once

#include <array>
#include <optional>
#include <string_view>
#include <glm/glm.hpp>
#include "pack/AdsPreset.h"

namespace tacz::model {

// Gun model node of each refit view: index -1 (whole gun) or a gun::AttachmentTypes index 0..5.
inline constexpr std::array<std::string_view, 6> RefitViewNodes{
    "refit_scope_view", "refit_muzzle_view", "refit_stock_view",
    "refit_grip_view", "refit_laser_view", "refit_extended_mag_view"};
inline constexpr std::string_view refitViewNode(int type) {
    return type >= 0 && type < static_cast<int>(RefitViewNodes.size()) ? RefitViewNodes[static_cast<size_t>(type)] : "refit_view";
}

// Java MathUtil.applyMatrixLerp(from, to, from, alpha): translation mixed linearly, rotation
// slerped from `from` to `to` (relative quaternion, shortest path). Components are not lerped.
glm::mat4 lerpViewMatrix(glm::mat4 const& from, glm::mat4 const& to, float alpha);

// The Bedrock wrapper around the positioning matrix: T(0,1.5,0) Rz(180) T(0,1.5,0) * view * T(0,-1.5,0).
// firstPersonAimTransform applies the same wrapper to its blended idle/iron matrix.
glm::mat4 firstPersonWrap(glm::mat4 const& view);

// All matrices are positioningInverse results (Java getPositioningNodeInverse), before the wrapper.
struct RefitPlacementInput {
    glm::mat4 idle{1}, aim{1}, from{1}, to{1}; // a missing node is the identity matrix, as in Java
    float aimProgress = 0;                       // the same view progress firstPersonAimTransform receives
    std::optional<pack::AdsPath> path;
    float opening = 0;                           // smoothed REFIT_OPENING_DYNAMICS value
    float transition = 1;                        // easeOutCubic of the from -> to progress
};

// Java FirstPersonRenderGunEvent.applyFirstPersonPositioningTransform, whole refit-aware sequence:
// idle at weight (1-opening), aim at (1-opening)*progress, then from at `opening`, then to at
// opening*transition.
glm::mat4 refitView(RefitPlacementInput const& in);

// `placementAfterAim` is what firstPersonAimTransform returned. A closed view (opening not > 0, NaN
// included) returns it unchanged, bit for bit; otherwise the wrapped refit view replaces it.
glm::mat4 refitPlacement(glm::mat4 const& placementAfterAim, RefitPlacementInput const& in);

// applyAnimationConstraintTransform weight: aimingProgress * (1 - opening).
inline float refitConstraintWeight(float aimProgress, float opening) {
    return opening > 0 ? aimProgress * (1 - opening) : aimProgress;
}

} // namespace tacz::model
