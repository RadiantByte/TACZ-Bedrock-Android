#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>
#include <glm/glm.hpp>
#include "pack/MeleeData.h"

namespace tacz::gun::melee {

// Rejection limits, not balance clamps. No native query/attack is wired in M1.
inline bool validSource(pack::MeleeSourceData const& s) {
    auto between = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
    return between(s.distance, 0, 16) && between(s.cooldown, 0, 60)
        && between(s.rangeAngle, 0, 360) && s.rangeAngle > 0
        && between(s.damage, 0, 1024) && between(s.knockback, 0, 4) && between(s.prep, 0, 10);
}
inline bool validBase(pack::GunMeleeData const& b) {
    return std::isfinite(b.distance) && b.distance >= 0 && b.distance <= 16
        && std::isfinite(b.cooldown) && b.cooldown >= 0 && b.cooldown <= 60;
}
enum class Source { Muzzle, Stock, Default };
struct Presentation {
    char const* soundKey;
    bool stock;
};
inline Presentation presentation(Source source, std::optional<pack::GunDefaultMeleeData> const& defaultMelee) {
    if (source == Source::Muzzle) return {"melee_bayonet", false};
    if (source == Source::Stock) return {"melee_stock", true};
    bool stock = defaultMelee && defaultMelee->animationType && *defaultMelee->animationType == "melee_stock";
    return {stock ? "melee_stock" : "melee_push", stock};
}
struct Action {
    Source source;
    pack::MeleeSourceData values;
    float distance; // Java adds two floats before widening to double
    float cooldown;
    std::vector<pack::MeleeEffectData> effects;
};
inline std::optional<Action> resolve(std::optional<pack::GunMeleeData> const& base,
    pack::AttachmentMeleeData const* muzzle = nullptr, pack::AttachmentMeleeData const* stock = nullptr) {
    if (!base || !validBase(*base)) return {};
    auto source = muzzle ? Source::Muzzle : stock ? Source::Stock : Source::Default;
    pack::AttachmentMeleeData const* attachment = muzzle ? muzzle : stock;
    pack::MeleeSourceData const* s = attachment;
    if (!s && base->defaultMelee) s = &*base->defaultMelee;
    if (!s || !validSource(*s)) return {};
    float distance = base->distance + s->distance;
    float cooldown = base->cooldown + s->cooldown;
    if (!std::isfinite(distance) || distance <= 0 || distance > 16 || !std::isfinite(cooldown) || cooldown > 60) return {};
    std::vector<pack::MeleeEffectData> effects;
    if (attachment && attachment->effects) {
        for (auto const& effect : *attachment->effects) {
            if (effect && effect->id) effects.push_back(*effect);
        }
    }
    return Action{source, *s, distance, cooldown, std::move(effects)};
}
inline int64_t cooldownRemaining(Action const& action, int64_t acceptedMs, int64_t nowMs) {
    if (!std::isfinite(action.cooldown) || action.cooldown < 0 || action.cooldown > 60) return 0;
    int64_t duration = static_cast<int64_t>(action.cooldown * 1000.f);
    // Caller supplies one monotonic/epoch-bound clock. Saturate pathological
    // timestamps without signed subtraction overflow or reviving an old action.
    uint64_t elapsed = nowMs >= acceptedMs ? static_cast<uint64_t>(nowMs) - static_cast<uint64_t>(acceptedMs) : 0;
    return elapsed >= static_cast<uint64_t>(std::max<int64_t>(0, duration - 5))
        ? 0 : duration - 5 - static_cast<int64_t>(elapsed);
}
inline int prepTicks(float seconds) {
    return std::isfinite(seconds) && seconds >= 0 && seconds <= 10 ? static_cast<int>(seconds * 20.f) : -1;
}
struct Preparation {
    int remaining = -1;
    bool begin(Action const& action) {
        if (remaining >= 0) return false; // prep may outlive cooldown; never overwrite
        remaining = prepTicks(action.values.prep);
        return remaining >= 0;
    }
    bool tick() {
        if (remaining > 0) { --remaining; return false; }
        if (remaining == 0) { remaining = -1; return true; }
        return false;
    }
    void cancel() { remaining = -1; }
};

struct Box { glm::dvec3 min, max; };
inline bool finite(glm::dvec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline bool valid(Box const& box) { return finite(box.min) && finite(box.max) && glm::all(glm::lessThanEqual(box.min, box.max)); }
inline bool intersects(Box const& a, Box const& b) {
    return valid(a) && valid(b) && glm::all(glm::greaterThan(a.max, b.min)) && glm::all(glm::lessThan(a.min, b.max));
}
inline glm::dvec3 forward(float pitch, float yaw) {
    // ModernKineticGunItem.doMelee: float radians -> Vec3.xRot -> yRot -> normalize.
    float x = static_cast<float>(-pitch * std::numbers::pi / 180.0);
    float y = static_cast<float>(-yaw * std::numbers::pi / 180.0);
    return glm::normalize(glm::dvec3{std::cos(x) * std::sin(y), std::sin(x), std::cos(x) * std::cos(y)});
}
enum class Stage { Aabb, Inner, Angle, Los, Hit };
inline char const* stageName(Stage stage) {
    constexpr char const* names[]{"aabb", "inner", "angle", "los", "hit"};
    return names[static_cast<unsigned>(stage)];
}
struct Evaluation {
    Stage stage = Stage::Aabb;
    glm::dvec3 forward{std::numeric_limits<double>::quiet_NaN()};
    double r = std::numeric_limits<double>::quiet_NaN();
    double cosine = std::numeric_limits<double>::quiet_NaN();
    double degrees = std::numeric_limits<double>::quiet_NaN();
    bool losCalled = false, losResult = false;
    bool hit() const { return stage == Stage::Hit; }
};
// Only the supplied LOS callback can have effects. details computes geometry
// even for early rejections; hit's normal path retains the old short circuits.
template<class LineOfSight>
Evaluation evaluate(Action const& action, Box const& attackerBox, glm::dvec3 eye,
    float pitch, float yaw, Box const& targetBox, glm::dvec3 targetEye, LineOfSight&& los, bool details = true) {
    Evaluation result;
    double length = action.distance;
    auto geometry = [&] {
        result.forward = forward(pitch, yaw);
        auto axis = result.forward * length;
        auto v = targetEye - (eye - axis);
        result.r = glm::length(v);
        if (details || (std::isfinite(result.r) && result.r >= length)) {
            result.cosine = glm::dot(v, axis) / (result.r * length);
            if (std::isfinite(result.cosine))
                result.degrees = std::acos(std::clamp(result.cosine, -1.0, 1.0)) * 180.0 / std::numbers::pi;
        }
    };
    if (details) geometry();
    if (!validSource(action.values) || !std::isfinite(action.distance) || action.distance <= 0 || action.distance > 16
        || !finite(eye) || !finite(targetEye) || !std::isfinite(pitch) || !std::isfinite(yaw) || !valid(attackerBox)) return result;
    if (!intersects({attackerBox.min - length, attackerBox.max + length}, targetBox)) return result;
    if (!details) geometry();
    result.stage = Stage::Inner;
    if (!std::isfinite(result.r) || result.r < length) return result;
    result.stage = Stage::Angle;
    if (!std::isfinite(result.cosine) || !(result.degrees < action.values.rangeAngle / 2.f)) return result;
    result.stage = Stage::Los;
    result.losCalled = true;
    result.losResult = los();
    if (result.losResult) result.stage = Stage::Hit;
    return result;
}
template<class LineOfSight>
bool hit(Action const& action, Box const& attackerBox, glm::dvec3 eye,
    float pitch, float yaw, Box const& targetBox, glm::dvec3 targetEye, LineOfSight&& los) {
    return evaluate(action, attackerBox, eye, pitch, yaw, targetBox, targetEye, los, false).hit();
}

// Java GunMeleeDebug.showRange + ModernKineticGunItem.doMelee cone sampling at 0.5-block steps.
inline std::vector<glm::dvec3> debugRangePoints(
    glm::dvec3 eye, float pitch, float yaw, float distance, float rangeAngle) {
    std::vector<glm::dvec3> points;
    if (!finite(eye) || !std::isfinite(pitch) || !std::isfinite(yaw)
        || !std::isfinite(distance) || !std::isfinite(rangeAngle) || distance <= 0.f || rangeAngle <= 0.f) {
        return points;
    }
    int const distInt = static_cast<int>(std::lround(distance));
    if (distInt <= 0) return points;
    glm::dvec3 const fwd = forward(pitch, yaw);
    glm::dvec3 const eyeVec = fwd * static_cast<double>(distance);
    glm::dvec3 const centrePos = eye - eyeVec;
    int const half = distInt / 2;
    glm::dvec3 const startPos = eye - glm::dvec3{static_cast<double>(half), static_cast<double>(half), static_cast<double>(half)};
    int const steps = distInt * 2;
    double const halfAngle = static_cast<double>(rangeAngle) / 2.0;
    for (int i = 0; i < steps; ++i) {
        for (int j = 0; j < steps; ++j) {
            for (int k = 0; k < steps; ++k) {
                glm::dvec3 const tmpPos = startPos + glm::dvec3{i / 2.0, j / 2.0, k / 2.0};
                glm::dvec3 const targetVec = tmpPos - centrePos;
                double const targetLength = glm::length(targetVec);
                if (!std::isfinite(targetLength) || targetLength < static_cast<double>(distInt)) continue;
                // Mirror Java GunMeleeDebug.showRange unclamped acos so distance > round(distance) matches NaN behavior.
                double const rawCos = glm::dot(targetVec, eyeVec) / (targetLength * static_cast<double>(distInt));
                double const degree = glm::degrees(std::acos(rawCos));
                if (std::isfinite(degree) && degree < halfAngle) {
                    points.push_back(tmpPos);
                }
            }
        }
    }
    return points;
}

} // namespace tacz::gun::melee
