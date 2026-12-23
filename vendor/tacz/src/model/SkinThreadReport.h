#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace tacz::model {

// ThreadOwner's removed thread fields are never sampled by the command.
struct SkinThreadMarkers {
    bool present = false;
    long useCount = 0;
    bool renderObserved = false;
};

inline std::string_view skinThreadState(SkinThreadMarkers const& m) {
    if (!m.present) return "owner-missing";
    return "removed-by-0.4.72";
}

inline std::string_view skinThreadRenderState(SkinThreadMarkers const& m) {
    if (!m.present) return "owner-missing";
    return "removed-by-0.4.72";
}

inline std::string_view skinThreadOwnerRelation(bool bothPresent, bool sameControlBlock, bool samePointer) {
    if (!bothPresent) return "owner-comparison-unavailable";
    if (sameControlBlock && samePointer) return "same-owner-object-as-path1";
    if (sameControlBlock) return "same-control-block-different-pointer";
    if (samePointer) return "same-pointer-different-control-block";
    return "different-owner-object";
}

inline std::string formatSkinThreadMarkers(SkinThreadMarkers const& m) {
    return "implPresent=" + std::to_string(m.present) + " useCount=" + std::to_string(m.useCount)
        + " initialized=removed-by-0.4.72 ownerThreadHash=removed-by-0.4.72"
        + " threadCheckIndex=removed-by-0.4.72 sameCommand=removed-by-0.4.72"
        + " state=" + std::string(skinThreadState(m)) + " renderObserved=" + std::to_string(m.renderObserved)
        + " sameRender=removed-by-0.4.72 renderState=" + std::string(skinThreadRenderState(m));
}

} // namespace tacz::model
