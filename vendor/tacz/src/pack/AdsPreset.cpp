#include "pack/AdsPreset.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>

namespace tacz::pack {
std::optional<AdsEase> parseAdsEase(std::string_view name) {
    static constexpr std::array names={"linear","smoothstep",
        "ease_in_sine","ease_out_sine","ease_in_out_sine",
        "ease_in_quad","ease_out_quad","ease_in_out_quad",
        "ease_in_cubic","ease_out_cubic","ease_in_out_cubic",
        "ease_in_quart","ease_out_quart","ease_in_out_quart",
        "ease_in_quint","ease_out_quint","ease_in_out_quint",
        "ease_in_expo","ease_out_expo","ease_in_out_expo",
        "ease_in_circ","ease_out_circ","ease_in_out_circ",
        "ease_in_back","ease_out_back","ease_in_out_back"};
    for (size_t i=0;i<names.size();++i) {
        std::string camel;
        bool upper=false;
        for (char c:std::string_view(names[i])) {
            if (c=='_') { upper=true; continue; }
            camel+=upper ? static_cast<char>(c-'a'+'A') : c;
            upper=false;
        }
        if (name==names[i] || name==camel) return static_cast<AdsEase>(i);
    }
    return {};
}
bool AdsCurve::valid() const {
    return std::isfinite(start) && std::isfinite(end) && start>=0 && end<=1 && start<end && ease.has_value();
}
float AdsCurve::evaluate(float progress) const {
    if (!valid() || !std::isfinite(progress)) return std::isfinite(progress) ? progress : 0.f;
    float t=(progress-start)/(end-start);
    if (clamp) t=std::clamp(t,0.f,1.f);
    auto pow=[](double x,int n) { return static_cast<float>(std::pow(x,n)); };
    constexpr double pi=std::numbers::pi;
    switch (*ease) {
    case AdsEase::Linear: return t;
    case AdsEase::Smoothstep: return t*t*(3-2*t);
    case AdsEase::InQuad: return t*t;
    case AdsEase::OutQuad: return 1-(1-t)*(1-t);
    case AdsEase::InOutQuad: return t<.5f ? 2*t*t : 1-pow(-2*t+2,2)/2;
    case AdsEase::InCubic: return t*t*t;
    case AdsEase::OutCubic: return 1-(1-t)*(1-t)*(1-t);
    case AdsEase::InOutCubic: return t<.5f ? 4*t*t*t : 1-pow(-2*t+2,3)/2;
    case AdsEase::InQuart: return pow(t,4);
    case AdsEase::OutQuart: return 1-pow(1-t,4);
    case AdsEase::InOutQuart: return t<.5f ? 8*pow(t,4) : 1-pow(-2*t+2,4)/2;
    case AdsEase::InQuint: return pow(t,5);
    case AdsEase::OutQuint: return 1-pow(1-t,5);
    case AdsEase::InOutQuint: return t<.5f ? 16*pow(t,5) : 1-pow(-2*t+2,5)/2;
    case AdsEase::InSine: return static_cast<float>(1-std::cos(t*pi/2));
    case AdsEase::OutSine: return static_cast<float>(std::sin(t*pi/2));
    case AdsEase::InOutSine: return static_cast<float>((1-std::cos(t*pi))/2);
    case AdsEase::InExpo: return t<=0 ? 0 : t>=1 ? 1 : static_cast<float>(std::pow(2,10.0*t-10));
    case AdsEase::OutExpo: return t<=0 ? 0 : t>=1 ? 1 : static_cast<float>(1-std::pow(2,-10.0*t));
    case AdsEase::InOutExpo: return t<=0 ? 0 : t>=1 ? 1 : t<.5f
        ? static_cast<float>(std::pow(2,20.0*t-10))/2 : static_cast<float>(2-std::pow(2,-20.0*t+10))/2;
    case AdsEase::InCirc: return 1-static_cast<float>(std::sqrt(1-std::pow(std::clamp(t,0.f,1.f),2)));
    case AdsEase::OutCirc: return static_cast<float>(std::sqrt(1-std::pow(std::clamp(t,0.f,1.f)-1,2)));
    case AdsEase::InOutCirc: {
        float u=std::clamp(t,0.f,1.f);
        return u<.5f ? (1-static_cast<float>(std::sqrt(1-std::pow(2*u,2))))/2
            : (static_cast<float>(std::sqrt(1-std::pow(-2*u+2,2)))+1)/2;
    }
    case AdsEase::InBack: return static_cast<float>(2.70158*t*t*t-1.70158*t*t);
    case AdsEase::OutBack: return static_cast<float>(1+2.70158*std::pow(t-1,3)+1.70158*std::pow(t-1,2));
    case AdsEase::InOutBack: return t<.5f
        ? static_cast<float>(std::pow(2*t,2)*((1.70158*1.525+1)*2*t-1.70158*1.525)/2)
        : static_cast<float>(std::pow(2*t-2,2)*((1.70158*1.525+1)*(2*t-2)+1.70158*1.525)/2+1);
    }
    return t;
}
bool AdsPath::valid() const { return x.valid() && y.valid() && z.valid() && rotation.valid(); }
AdsPreset legacyAdsPreset() {
    AdsPath path;
    path.x.clamp=path.y.clamp=path.z.clamp=path.rotation.clamp=false;
    AdsCurve fov;
    fov.ease=AdsEase::InExpo;
    fov.smooth=true;
    return {path,AdsFov{fov,fov}};
}
float adsFovProgress(std::optional<AdsCurve> const& curve,float progress) {
    return curve && curve->valid() ? curve->evaluate(progress) : legacyAdsPreset().fov->model->evaluate(progress);
}
bool adsFovSmooth(std::optional<AdsCurve> const& curve) {
    return !curve || !curve->valid() || curve->smooth.value_or(true);
}
AdsPreset resolveAdsPreset(AdsPreset const& preset,AdsPreset const& overrides) {
    auto result=preset;
    if (overrides.path) result.path=overrides.path;
    if (result.path && !result.path->valid()) result.path.reset();
    // Java GunDisplayInstance.getAdsFov: replace the entire group, never merge channels.
    if (overrides.fov) result.fov=overrides.fov;
    return result;
}
} // namespace tacz::pack
