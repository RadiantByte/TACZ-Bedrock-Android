#include "model/Aiming.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace tacz::model {
namespace {
float progressValue(float p) { return std::isfinite(p) ? std::clamp(p, 0.f, 1.f) : 0.f; }
bool validFov(float f) { return std::isfinite(f) && f > 0 && f < 180; }
}
float effectiveAdsTime(float gunSeconds, std::optional<float> cachedAds) {
    float value = cachedAds.value_or(gunSeconds);
    return std::isfinite(value) ? std::max(0.f, value) : .2f;
}
float advanceAimProgress(float progress, bool aiming, double elapsedMs, float adsSeconds) {
    progress = progressValue(progress);
    if (!std::isfinite(elapsedMs) || elapsedMs < 0) return progress;
    auto time = effectiveAdsTime(adsSeconds);
    if (time == 0) return aiming ? 1.f : 0.f;
    auto delta = static_cast<float>((elapsedMs + 1) / (time * 1000.0));
    return std::clamp(progress + (aiming ? delta : -delta), 0.f, 1.f);
}
bool fullyAimed(float progress) { return std::isfinite(progress) && progress >= 1.f; }
float magnificationToFov(float baseDegrees, float magnification) {
    if (!validFov(baseDegrees) || !std::isfinite(magnification) || magnification <= 0) return baseDegrees;
    return glm::degrees(2.f * std::atan(std::tan(glm::radians(baseDegrees) / 2.f) / magnification));
}
float aimingFov(float baseDegrees, float zoom, float progress) {
    if (!std::isfinite(zoom) || zoom <= 0) zoom = 1;
    return magnificationToFov(baseDegrees, 1.f + (zoom - 1.f) * progressValue(progress));
}
float aimingSensitivity(float baseDegrees, float zoom, float progress, float screenDistance, float multiplier) {
    if (!validFov(baseDegrees)) return 1;
    // MouseHandlerMixin 1.2.0: Expo only for magnification, raw synced p for
    // the user's extra multiplier. Independent of the display's ADS preset.
    auto p = progressValue(progress);
    auto expo = p <= 0 ? 0.f : p >= 1 ? 1.f : static_cast<float>(std::pow(2.0, 10.0 * p - 10.0));
    auto current = aimingFov(baseDegrees, zoom, expo);
    if (!std::isfinite(screenDistance) || screenDistance < 0.f) screenDistance = 1.33f;
    multiplier = std::isfinite(multiplier) ? std::clamp(multiplier, 0.f, 2.f) : 1.f;
    float const tanHalfCur  = std::tan(glm::radians(current) / 2.f);
    float const tanHalfBase = std::tan(glm::radians(baseDegrees) / 2.f);
    float const baseRatio   = (screenDistance < 1e-6f)
        ? (tanHalfCur / tanHalfBase)
        : (std::atan(tanHalfCur * screenDistance) / std::atan(tanHalfBase * screenDistance));
    return baseRatio * (1 + (multiplier - 1) * progressValue(progress));
}
float movementModifier(pack::MoveSpeed const& speed, bool aiming, bool reloading) {
    auto amount = reloading ? speed.reload : aiming ? speed.aim : speed.base;
    return std::isfinite(amount) ? std::max(amount, -1.f) : 0.f;
}
AimDynamics::AimDynamics(float f, float z, float r)
: k1(z / (std::numbers::pi_v<float> * f)),
  k2(1.f / std::pow(2.f * std::numbers::pi_v<float> * f, 2.f)),
  k3(r * z / (2.f * std::numbers::pi_v<float> * f)) {}
void AimDynamics::reset(float value) {
    x = y = std::isfinite(value) ? value : 0;
    velocity = 0;
    accumulated = 0;
}
float AimDynamics::update(float target, double elapsedSeconds) {
    if (!std::isfinite(target)) target = x;
    if (std::isfinite(elapsedSeconds) && elapsedSeconds > 0) accumulated += std::min(elapsedSeconds, .25);
    while (accumulated + 1e-12 >= .006) {
        constexpr float t = .05f;
        auto xd = (target - x) / t;
        auto next = y + t * velocity;
        velocity += t * (x + k3 * xd - y - k1 * velocity) / k2;
        x = target;
        y = next;
        accumulated -= .006;
    }
    if (!std::isfinite(y) || !std::isfinite(velocity)) reset(target);
    return y + .05f * velocity;
}
void WorldAimFov::reset() { *this=WorldAimFov{}; }
float WorldAimFov::update(float nativeBase, float zoom, float progress, bool aiming,
    std::optional<pack::AdsCurve> const& curve, double elapsedSeconds) {
    if (!validFov(nativeBase)) return nativeBase;
    auto dt=std::isfinite(elapsedSeconds) ? std::clamp(elapsedSeconds,0.0,.25) : 0.0;
    bool active=aiming || progressValue(progress)>0;
    if (!initialized) {
        initialized=true;
        frozen=effectiveBase=rendered=nativeBase;
        dynamics.reset(nativeBase);
    }
    if (active) {
        if (stage==Phase::Handoff) {
            // Reversing during handoff starts from the base/output actually shown.
            frozen=effectiveBase;
            dynamics.reset(rendered);
        }
        stage=Phase::Aiming;
        recoverySeconds=handoffSeconds=0;
    } else if (stage==Phase::Aiming) {
        stage=Phase::Recovering;
        recoverySeconds=0;
    }
    if (stage==Phase::Hip) {
        frozen=effectiveBase=rendered=nativeBase;
        dynamics.reset(nativeBase);
        return nativeBase; // exact native hip behaviour, including sprint/options
    }
    if (stage==Phase::Recovering) {
        recoverySeconds+=dt;
        if (std::abs(nativeBase-frozen)<=.1f || recoverySeconds>=1.0) {
            stage=Phase::Handoff;
            handoffSeconds=0;
        }
    } else if (stage==Phase::Handoff) handoffSeconds+=dt;
    effectiveBase=frozen;
    auto desired=worldAimFov(frozen,zoom,progress,curve);
    auto smoothed=dynamics.update(desired,dt);
    rendered=pack::adsFovSmooth(curve) ? smoothed : desired;
    if (stage==Phase::Handoff) {
        float t=static_cast<float>(std::min(handoffSeconds/.5,1.0));
        t=t*t*(3-2*t);
        effectiveBase=std::lerp(frozen,nativeBase,t);
        // Blend the returned output too: the second-order ADS tail cannot cause
        // a jump when we resume exact native passthrough at the endpoint.
        rendered=std::lerp(rendered,nativeBase,t);
        if (handoffSeconds>=.5) {
            stage=Phase::Hip;
            frozen=effectiveBase=rendered=nativeBase;
            dynamics.reset(nativeBase);
        }
    }
    return std::clamp(rendered,1.f,179.f);
}
glm::mat4 blendAimViews(glm::mat4 const& idle, glm::mat4 const& iron, float progress) {
    float alpha = progressValue(progress);
    auto from = glm::normalize(glm::quat_cast(glm::mat3(idle)));
    auto to = glm::normalize(glm::quat_cast(glm::mat3(iron)));
    auto rotation = glm::normalize(glm::slerp(from, to, alpha));
    auto result = glm::mat4_cast(rotation);
    result[3] = glm::vec4(glm::mix(glm::vec3(idle[3]), glm::vec3(iron[3]), alpha), 1);
    return result;
}
void ScopeViewSwitcher::reset() {
    initialized = false;
    currentViewIndex = -1;
    oldViewIndex = 0.f;
    oldAimingViewMatrix = glm::mat4{1};
    dynamics.reset(0.f);
}
glm::mat4 ScopeViewSwitcher::update(int targetViewIndex, glm::mat4 const& currentTargetMatrix, double elapsedSeconds) {
    if (!initialized) {
        initialized = true;
        currentViewIndex = targetViewIndex;
        oldViewIndex = static_cast<float>(targetViewIndex);
        oldAimingViewMatrix = currentTargetMatrix;
        dynamics.reset(static_cast<float>(targetViewIndex));
        return currentTargetMatrix;
    }
    float const viewInterpret = dynamics.update(static_cast<float>(targetViewIndex), elapsedSeconds);
    float const span = static_cast<float>(currentViewIndex) - oldViewIndex;
    float const switchingProgress = std::abs(span) < 0.05f ? 1.f : (viewInterpret - oldViewIndex) / span;
    float const alpha = std::isfinite(switchingProgress) ? switchingProgress : 1.f;
    glm::mat4 const blended = blendAimViews(oldAimingViewMatrix, currentTargetMatrix, alpha);
    if (currentViewIndex != targetViewIndex) {
        oldAimingViewMatrix = blended;
        oldViewIndex = viewInterpret;
        currentViewIndex = targetViewIndex;
    }
    return blended;
}
glm::mat4 firstPersonAimTransform(glm::mat4 const& idle, glm::mat4 const& iron, float progress) {
    auto m = glm::translate(glm::mat4(1), {0, 1.5f, 0});
    m = glm::rotate(m, std::numbers::pi_v<float>, {0, 0, 1});
    m = glm::translate(m, {0, 1.5f, 0});
    m *= blendAimViews(idle, iron, progress);
    return glm::translate(m, {0, -1.5f, 0});
}
glm::mat4 firstPersonAimTransform(glm::mat4 const& idle,glm::mat4 const& iron,float progress,
    std::optional<pack::AdsPath> const& path) {
    // Preserve the old port's operation order in-domain; Java legacy also permits overshoot.
    auto fallback=pack::legacyAdsPreset().path;
    auto const& selected=path && path->valid() ? *path : *fallback;
    auto linear=[](pack::AdsCurve const& c) {
        return c.start==0 && c.end==1 && c.ease==pack::AdsEase::Linear && !c.clamp;
    };
    if (progress>=0 && progress<=1 && linear(selected.x) && linear(selected.y) && linear(selected.z) && linear(selected.rotation))
        return firstPersonAimTransform(idle,iron,progress);
    // Java FirstPersonRenderGunEvent:226-235: slerp rotation, independently mix XYZ.
    // Do not clamp the output: Back deliberately overshoots even with clamp=true.
    float rotationProgress=selected.rotation.evaluate(progress);
    auto from=glm::normalize(glm::quat_cast(glm::mat3(idle)));
    auto to=glm::normalize(glm::quat_cast(glm::mat3(iron)));
    auto blended=glm::mat4_cast(glm::normalize(glm::slerp(from,to,rotationProgress)));
    auto delta=glm::vec3(iron[3]-idle[3]);
    blended[3]=glm::vec4(glm::vec3(idle[3])+delta*glm::vec3(
        selected.x.evaluate(progress),selected.y.evaluate(progress),selected.z.evaluate(progress)),1);
    auto m=glm::translate(glm::mat4(1),{0,1.5f,0});
    m=glm::rotate(m,std::numbers::pi_v<float>,{0,0,1});
    m=glm::translate(m,{0,1.5f,0});
    return glm::translate(m*blended,{0,-1.5f,0});
}
float modelAimFov(float idleFov,float zoomFov,float progress,std::optional<pack::AdsCurve> const& curve) {
    auto target=std::lerp(idleFov,zoomFov,pack::adsFovProgress(curve,progress));
    return std::isfinite(target) ? target : idleFov;
}
float worldAimFov(float baseFov,float zoom,float progress,std::optional<pack::AdsCurve> const& curve) {
    // Preserve Back output overshoot here; aimingFov also serves sensitivity and clamps progress.
    return magnificationToFov(baseFov,1+(zoom-1)*pack::adsFovProgress(curve,progress));
}
float projectionFov(glm::mat4 const& p) {
    if (!std::isfinite(p[1][1]) || p[1][1] <= 0 || std::abs(p[2][3] + 1.f) > .001f
        || std::abs(p[3][3]) > .001f) return 0;
    return glm::degrees(2.f * std::atan(1.f / p[1][1]));
}
glm::mat4 withModelFov(glm::mat4 p, float degrees) {
    auto base = projectionFov(p);
    if (!base || !validFov(degrees)) return p;
    float scale = std::tan(glm::radians(base) / 2.f) / std::tan(glm::radians(degrees) / 2.f);
    p[0][0] *= scale;
    p[1][1] *= scale;
    return p;
}
} // namespace tacz::model
