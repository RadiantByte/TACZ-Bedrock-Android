#pragma once
#include <algorithm>
#include <array>
#include <limits>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "pack/AttachmentData.h"
#include "pack/GunData.h"

namespace tacz::gun {
inline nlohmann::json const* effectField(nlohmann::json const& raw,std::string_view key) {
    if (!raw.is_object()) return nullptr;
    auto it=raw.find(std::string(key)); return it==raw.end() ? nullptr : &*it;
}
inline double effectNumber(nlohmann::json const* raw,double fallback) {
    if (!raw || !raw->is_number()) return fallback;
    auto value=raw->get<double>(); return std::isfinite(value) ? value : fallback;
}
// Runs one modifier "function" (AttachmentScriptManager.CompiledScript.eval): (script, current value, default value).
// Installed once by the Lua layer; without it (pack tools) a script leaves the value alone.
using ModifierScriptEval=double (*)(std::string_view,double,double);
inline ModifierScriptEval& modifierScriptEval() { static ModifierScriptEval eval=nullptr; return eval; }
struct StaticModifier {
    double addend=0,percent=0,multiplier=1;
    bool scripted=false;
    std::string function; // Lua source, empty when the modifier has none
};
inline StaticModifier staticModifier(nlohmann::json const* raw) {
    if (!raw || !raw->is_object()) return {};
    auto function=effectField(*raw,"function");
    bool scripted=function && function->is_string() && !function->get_ref<std::string const&>().empty();
    return {effectNumber(effectField(*raw,"addend"),0),effectNumber(effectField(*raw,"percent"),0),
        effectNumber(effectField(*raw,"multiplier"),1),scripted,scripted ? function->get<std::string>() : std::string{}};
}
// AttachmentPropertyManager.eval(List<Modifier>, defaultValue) and ParameterizedCache.eval: the arithmetic
// part, then each modifier's function in order with the default value as r.
inline double evaluateModifiers(double base,std::vector<StaticModifier> const& modifiers) {
    if (modifiers.empty()) return base; // preserve the old value bit-for-bit
    double addend=base,percent=1,multiplier=1;
    for (auto const& value:modifiers) {
        addend+=value.addend; percent+=value.percent; multiplier*=std::max(value.multiplier,0.);
    }
    auto value=addend*std::max(percent,0.)*multiplier;
    if (auto eval=modifierScriptEval())
        for (auto const& modifier:modifiers) if (modifier.scripted) value=eval(modifier.function,value,base);
    return std::isfinite(value) ? value : base;
}
// (int) Math.round(double): ties go up, NaN is 0, Math.round saturates to a long and the (int) cast keeps its low 32 bits.
inline int roundToInt(double value) {
    if (std::isnan(value)) return 0;
    auto floor=std::floor(value);
    auto rounded=floor+(value-floor>=0.5 ? 1 : 0);
    int64_t wide=rounded>=9223372036854775807.0 ? std::numeric_limits<int64_t>::max()
        : rounded<=-9223372036854775808.0 ? std::numeric_limits<int64_t>::min() : static_cast<int64_t>(rounded);
    return static_cast<int>(static_cast<uint32_t>(static_cast<uint64_t>(wide)));
}
// Legacy addend is used only when the modern object is absent/null.
inline StaticModifier propertyModifier(nlohmann::json const& raw,std::string_view key,std::string_view legacy={}) {
    auto modern=effectField(raw,key);
    if (modern && !modern->is_null()) return staticModifier(modern);
    return {legacy.empty() ? 0 : effectNumber(effectField(raw,legacy),0),0,1,false};
}
inline constexpr int DefaultGunFireSoundDistance = 64;
inline constexpr int DefaultGunSilenceSoundDistance = 16;
inline constexpr int DefaultGunOtherSoundDistance = 16;

inline bool useSilenceSound(nlohmann::json const* raw) {
    if (!raw) return false;
    auto silence=effectField(*raw,"silence");
    auto use=silence ? effectField(*silence,"use_silence_sound") : nullptr;
    return use && *use==true;
}
inline StaticModifier silenceDistanceModifier(nlohmann::json const* raw) {
    if (!raw) return {};
    auto silence = effectField(*raw, "silence");
    if (!silence || !silence->is_object()) return {};
    return propertyModifier(*silence, "distance", "distance_addend");
}
inline constexpr char const* shootSoundKey(bool silenced,bool thirdPerson=false) {
    if (thirdPerson) return silenced ? "silence_3p" : "shoot_3p";
    return silenced ? "silence" : "shoot";
}
inline constexpr float shootSoundVolume(bool silenced) {
    return silenced ? 0.36f : 0.64f;
}
inline float muzzleFlashScale(nlohmann::json const* muzzle) {
    if (!muzzle) return 1;
    auto hider=effectField(*muzzle,"flash_hider");
    if (hider && hider->is_number()) return static_cast<float>(std::max(0.,effectNumber(hider,1)));
    return useSilenceSound(muzzle) ? 0.f : 1.f;
}
struct ScopeView { float zoom = 1.f, modelFov = 70.f; int viewIndex = 1; };
inline ScopeView scopeView(pack::AttachmentDisplay const* scope, float ironZoom, float gunFov, int zoomNumber = 0) {
    if (!scope) return {ironZoom, gunFov, 1};
    int const safeZoom = zoomNumber >= 0 ? zoomNumber : 0;
    float zoom = (scope->zoom && !scope->zoom->empty())
        ? (*scope->zoom)[static_cast<size_t>(safeZoom) % scope->zoom->size()] : 1.f;
    float fov = (scope->viewsFov && !scope->viewsFov->empty())
        ? (*scope->viewsFov)[static_cast<size_t>(safeZoom) % scope->viewsFov->size()] : scope->fov;
    int viewIndex = (scope->views && !scope->views->empty())
        ? std::max(1, (*scope->views)[static_cast<size_t>(safeZoom) % scope->views->size()]) : 1;
    return {
        std::isfinite(zoom) && zoom >= 1.f ? zoom : 1.f,
        std::isfinite(fov) && fov > 0.f && fov < 180.f ? fov : gunFov,
        viewIndex
    };
}
// Java AttachmentDataUtils: capacity is a replacement, never an addend.
inline int extendedMagLevel(int level) { return std::clamp(level,0,3); }
inline int attachmentCapacity(pack::GunData const& data,int level) {
    level=extendedMagLevel(level);
    if (!level || !data.extendedMagAmmoAmount || data.extendedMagAmmoAmount->size()<static_cast<size_t>(level))
        return data.ammoAmount;
    return (*data.extendedMagAmmoAmount)[level-1];
}
struct MagazineExchange {
    int magazine=0,returned=0;
    std::optional<int> dummy;
};
inline MagazineExchange exchangeMagazine(int current,int capacity,bool creative,std::optional<pack::FeedType> feed,
    std::optional<int> dummy,std::optional<int> maxDummy={}) {
    MagazineExchange out{std::max(0,current),0,dummy};
    if (feed==pack::FeedType::Inventory) return out;
    if (creative) { out.magazine=capacity; return out; }
    if (current<=0) return out;
    out.magazine=0;
    if (feed==pack::FeedType::Fuel) return out;
    if (dummy) {
        auto sum=static_cast<int64_t>(std::max(0,*dummy))+std::max(0,current);
        out.dummy=static_cast<int>(std::min<int64_t>(sum,maxDummy ? std::max(0,*maxDummy) : std::numeric_limits<int>::max()));
    } else out.returned=std::max(0,current);
    return out;
}
} // namespace tacz::gun
