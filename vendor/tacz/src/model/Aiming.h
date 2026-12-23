#pragma once

#include <optional>
#include <glm/glm.hpp>
#include "pack/GunData.h"
#include "pack/AdsPreset.h"

namespace tacz::model {

// Called once per real gameplay tick, not once per rendered frame. TACZ adds 1 ms
// to the measured tick interval; both sides use their own clocks and ads cache value.
float advanceAimProgress(float progress, bool aiming, double elapsedMs, float adsSeconds);
float effectiveAdsTime(float gunSeconds, std::optional<float> cachedAds = {});
bool fullyAimed(float progress);
float magnificationToFov(float baseDegrees, float magnification);
float aimingFov(float baseDegrees, float zoom, float progress);
float aimingSensitivity(float baseDegrees, float zoom, float progress, float screenDistance = 1.33f, float multiplier = 1.f);
float movementModifier(pack::MoveSpeed const& speed, bool aiming, bool reloading);

// Java SecondOrderDynamics: same k1/k2/k3, 0.05 simulation step, ~6 ms cadence,
// and one-step velocity prediction. Deterministic, no Java-style worker threads.
class AimDynamics {
public:
    AimDynamics(float f = 1.2f, float z = 1.2f, float r = .5f);
    void reset(float value = 0);
    float update(float target, double elapsedSeconds);
private:
    float k1, k2, k3;
    float x = 0, y = 0, velocity = 0;
    double accumulated = 0;
};

// Native hip FOV is authoritative. Freeze it only for ADS, then hand it back
// after native movement FOV recovers (or a timeout, e.g. settings changed in ADS).
class WorldAimFov {
public:
    enum class Phase { Hip, Aiming, Recovering, Handoff };
    void reset();
    float update(float nativeBase, float zoom, float progress, bool aiming,
        std::optional<pack::AdsCurve> const& curve, double elapsedSeconds);
    float base() const { return effectiveBase; }
    Phase phase() const { return stage; }
private:
    AimDynamics dynamics{.5f, 1.2f, .5f};
    bool initialized=false;
    Phase stage=Phase::Hip;
    float frozen=70, effectiveBase=70, rendered=70;
    double recoverySeconds=0, handoffSeconds=0;
};

// Rigid translation interpolation + relative-quaternion slerp, not matrix element lerp.
glm::mat4 blendAimViews(glm::mat4 const& idleInverse, glm::mat4 const& ironInverse, float progress);

// Java FirstPersonRenderGunEvent.SWITCH_VIEW_DYNAMICS (0.35, 1.2, 0.3) scope view switcher.
class ScopeViewSwitcher {
public:
    void reset();
    int activeViewIndex(int targetViewIndex) const { return initialized ? currentViewIndex : targetViewIndex; }
    glm::mat4 update(int targetViewIndex, glm::mat4 const& currentTargetMatrix, double elapsedSeconds);
private:
    AimDynamics dynamics{0.35f, 1.2f, 0.3f};
    bool initialized = false;
    int currentViewIndex = -1;
    float oldViewIndex = 0.f;
    glm::mat4 oldAimingViewMatrix{1};
};
glm::mat4 firstPersonAimTransform(glm::mat4 const& idleInverse, glm::mat4 const& ironInverse, float progress);
glm::mat4 firstPersonAimTransform(glm::mat4 const& idleInverse, glm::mat4 const& ironInverse, float progress,
    std::optional<pack::AdsPath> const& path);
float modelAimFov(float idleFov,float zoomFov,float progress,std::optional<pack::AdsCurve> const& curve);
float worldAimFov(float baseFov,float zoom,float progress,std::optional<pack::AdsCurve> const& curve);
// Only edits a valid perspective projection, retaining aspect, depth and off-centre terms.
float projectionFov(glm::mat4 const& projection);
glm::mat4 withModelFov(glm::mat4 projection, float degrees);

} // namespace tacz::model
