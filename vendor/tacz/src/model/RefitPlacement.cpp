#include "model/RefitPlacement.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace tacz::model {

glm::mat4 lerpViewMatrix(glm::mat4 const& from, glm::mat4 const& to, float alpha) {
    if (alpha == 0) return from;
    auto a = glm::normalize(glm::quat_cast(glm::mat3(from)));
    auto b = glm::normalize(glm::quat_cast(glm::mat3(to)));
    auto step = glm::normalize(glm::slerp(glm::quat(1, 0, 0, 0), glm::inverse(a) * b, alpha));
    auto result = from * glm::mat4_cast(step); // JOML rotate(): post-multiply, translation column untouched
    auto delta = glm::vec3(to[3]) - glm::vec3(from[3]);
    result[3] = glm::vec4(glm::vec3(from[3]) + delta * alpha, from[3].w);
    return result;
}

glm::mat4 firstPersonWrap(glm::mat4 const& view) {
    auto m = glm::translate(glm::mat4(1), {0, 1.5f, 0});
    m = glm::rotate(m, std::numbers::pi_v<float>, {0, 0, 1});
    m = glm::translate(m, {0, 1.5f, 0});
    return glm::translate(m * view, {0, -1.5f, 0});
}

glm::mat4 refitView(RefitPlacementInput const& in) {
    float opening = std::clamp(in.opening, 0.f, 1.f);
    float transition = std::isfinite(in.transition) ? std::clamp(in.transition, 0.f, 1.f) : 1.f;
    float aim = std::isfinite(in.aimProgress) ? in.aimProgress : 0.f;
    // Same fallback as firstPersonAimTransform: an absent or invalid path is the legacy linear one.
    auto fallback = pack::legacyAdsPreset().path;
    auto const& path = in.path && in.path->valid() ? *in.path : *fallback;
    float weight = 1 - opening;
    float rotation = path.rotation.evaluate(aim);
    glm::mat4 m(1);
    m = lerpViewMatrix(m, in.idle, weight);
    m = lerpViewMatrix(m, in.aim, weight * rotation);
    // Java: each axis reaches the aim translation on its own curve, on top of the rotation weight.
    m[3].x += (in.aim[3].x - in.idle[3].x) * (path.x.evaluate(aim) - rotation) * weight;
    m[3].y += (in.aim[3].y - in.idle[3].y) * (path.y.evaluate(aim) - rotation) * weight;
    m[3].z += (in.aim[3].z - in.idle[3].z) * (path.z.evaluate(aim) - rotation) * weight;
    m = lerpViewMatrix(m, in.from, opening);
    return lerpViewMatrix(m, in.to, opening * transition);
}

glm::mat4 refitPlacement(glm::mat4 const& placementAfterAim, RefitPlacementInput const& in) {
    if (!(in.opening > 0)) return placementAfterAim;
    return firstPersonWrap(refitView(in));
}

} // namespace tacz::model
