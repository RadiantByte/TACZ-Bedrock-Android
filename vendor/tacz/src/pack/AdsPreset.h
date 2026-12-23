#pragma once

#include <optional>
#include <string_view>

namespace tacz::pack {
enum class AdsEase {
    Linear, Smoothstep,
    InSine, OutSine, InOutSine, InQuad, OutQuad, InOutQuad,
    InCubic, OutCubic, InOutCubic, InQuart, OutQuart, InOutQuart,
    InQuint, OutQuint, InOutQuint, InExpo, OutExpo, InOutExpo,
    InCirc, OutCirc, InOutCirc, InBack, OutBack, InOutBack
};
std::optional<AdsEase> parseAdsEase(std::string_view name);
struct AdsCurve {
    float start=0, end=1;
    std::optional<AdsEase> ease=AdsEase::Linear;
    bool clamp=true;
    std::optional<bool> smooth;
    bool valid() const;
    float evaluate(float progress) const;
};
struct AdsPath {
    AdsCurve x,y,z,rotation;
    bool valid() const;
};
struct AdsFov { std::optional<AdsCurve> model,world; };
struct AdsPreset { std::optional<AdsPath> path; std::optional<AdsFov> fov; };
AdsPreset legacyAdsPreset();
// Missing/invalid FOV channels use Java CameraSetupEvent's easeInExpo fallback.
float adsFovProgress(std::optional<AdsCurve> const& curve,float progress);
bool adsFovSmooth(std::optional<AdsCurve> const& curve);
AdsPreset resolveAdsPreset(AdsPreset const& preset, AdsPreset const& overrides);
} // namespace tacz::pack
