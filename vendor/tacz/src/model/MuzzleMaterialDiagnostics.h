#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace tacz::model::muzzle {
inline constexpr char BackgroundMaterial[]="entity_alphablend";
inline constexpr char EnergyMaterial[]="charged_creeper";
inline constexpr char MaterialGroupName[]="switchable";
// Entity definitions are in fancy/sad.json, not common.json. Share the actual
// group selection with synthetic tests without depending on native SDK types.
template<class Groups> decltype(auto) materialGroup() { return Groups::switchable(); }
inline char const* materialName(bool glow) { return glow ? EnergyMaterial : BackgroundMaterial; }
// Native UV_ANIM = (offsetU,offsetV,scaleU,scaleV). TACZ requests Java's fixed
// energySwirl(texture,1,1), not the vanilla creeper's time-scrolling animation.
inline std::array<float,4> uvAnimation(bool glow) {
    return {glow ? 1.f : 0.f,glow ? 1.f : 0.f,1.f,1.f};
}
inline constexpr uint8_t EnergyAlphaCutoff = 26; // Java rendertype_energy_swirl.fsh (alpha < 0.1) discard cutoff
inline void premultiplyEnergyRgba(std::span<uint8_t> rgba) {
    for (size_t i = 0; i + 4 <= rgba.size(); i += 4) {
        unsigned a = rgba[i + 3];
        if (a < EnergyAlphaCutoff) {
            rgba[i] = rgba[i + 1] = rgba[i + 2] = rgba[i + 3] = 0;
        } else {
            rgba[i]     = static_cast<uint8_t>((unsigned(rgba[i])     * a + 127u) / 255u);
            rgba[i + 1] = static_cast<uint8_t>((unsigned(rgba[i + 1]) * a + 127u) / 255u);
            rgba[i + 2] = static_cast<uint8_t>((unsigned(rgba[i + 2]) * a + 127u) / 255u);
        }
    }
}
enum class DiagnosticLayer { Both,Background,Energy };
inline std::optional<DiagnosticLayer> parseDiagnosticLayer(std::string_view value) {
    if (value=="both") return DiagnosticLayer::Both;
    if (value=="background") return DiagnosticLayer::Background;
    if (value=="energy") return DiagnosticLayer::Energy;
    return {};
}
inline std::string_view diagnosticLayerName(DiagnosticLayer layer) {
    switch (layer) {
    case DiagnosticLayer::Both: return "both";
    case DiagnosticLayer::Background: return "background";
    case DiagnosticLayer::Energy: return "energy";
    }
    return "invalid";
}
// Client-local draw selection only; independent of shot state and GPU-resource reloads.
struct LayerDiagnostic {
    DiagnosticLayer layer=DiagnosticLayer::Both;
    bool draws(bool glow) const {
        return layer==DiagnosticLayer::Both || layer==(glow ? DiagnosticLayer::Energy : DiagnosticLayer::Background);
    }
    bool reset() {
        bool changed=layer!=DiagnosticLayer::Both;
        layer=DiagnosticLayer::Both;
        return changed;
    }
};
inline constexpr int RtxCutoutMaterialIndex=6; // moving-block RenderlayerAlphatest
inline bool usesRtxCutout(int lighting) { return lighting==1; }
inline std::array<float,4> drawUvAnimation(int lighting,bool glow) {
    // RTX uses the accepted block-cutout setup on both layers. Other backends
    // retain the original entity background/energy constants.
    return uvAnimation(!usesRtxCutout(lighting) && glow);
}
enum class MaterialResolution { MissingInfo,MissingNative,Resolved };
inline MaterialResolution materialResolution(bool info,bool native) {
    return !info ? MaterialResolution::MissingInfo : !native ? MaterialResolution::MissingNative : MaterialResolution::Resolved;
}
inline std::string_view resolutionName(MaterialResolution resolution) {
    switch (resolution) {
    case MaterialResolution::MissingInfo: return "missing-info";
    case MaterialResolution::MissingNative: return "missing-native";
    case MaterialResolution::Resolved: return "resolved";
    }
    return "invalid";
}
// Three results are emitted together once per world, not per gun, frame or resource
// reload. Backend-specific failures still use the separate backend-open diagnostic.
class ResolutionDiagnostic {
    uint64_t reportedWorld=0;
public:
    bool take(uint64_t world) {
        if (!world || world==reportedWorld) return false;
        reportedWorld=world;
        return true;
    }
};
} // namespace tacz::model::muzzle
