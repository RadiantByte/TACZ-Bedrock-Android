#pragma once

#include "model/ArmSkinRules.h"
#include "model/SkinBindingRules.h"

namespace tacz::model {

// Evidence only. JSON contents and engine types never enter the policy.
struct SkinMetadataFields {
    bool persona = true;
    bool imagesEmpty = false, piecesEmpty = false, animationEmpty = false;
    bool geometryEmpty = false, mutableEmpty = false;
    uint8_t geometryType = 255, mutableType = 255;
    uint32_t geometrySize = 0, mutableSize = 0;
    bool operator==(SkinMetadataFields const&) const = default;
};

struct SkinMetadataDecision {
    bool allowed = false, relaxed = false;
    bool operator==(SkinMetadataDecision const&) const = default;
};

inline SkinMetadataDecision classicSkinMetadata(SkinMetadataFields const& fields,
    std::string_view geometry, uint32_t width, uint32_t height, bool strict) {
    if (!classicArmWidth(SkinArmSize::Unknown, geometry).has_value()
        || fields.persona || !fields.imagesEmpty || !fields.piecesEmpty || !fields.animationEmpty
        || !classicSkinTextureSize(width, height)) return {};
    bool nonempty = !fields.geometryEmpty || !fields.mutableEmpty;
    if (strict && nonempty) return {};
    return {true, nonempty};
}

inline char const* classicSkinWidthSource(std::string_view geometry) {
    auto width = classicArmWidth(SkinArmSize::Unknown, geometry);
    if (!width) return "default-steve-unknown-geometry";
    return *width ? "geometry-customslim" : "geometry-custom";
}

inline char const* skinMetadataRelaxation(SkinMetadataDecision decision) {
    return decision.relaxed ? "geometry-json-nonempty-classic-name" : "none";
}

} // namespace tacz::model
