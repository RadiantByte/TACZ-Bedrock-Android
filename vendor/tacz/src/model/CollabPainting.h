#pragma once

#include <string_view>

namespace tacz::model::painting {

inline constexpr std::string_view BloodStrikeMotifName   = "blood_strike_1";
inline constexpr std::string_view BloodStrikeVariantId   = "tacz:blood_strike_1";
inline constexpr std::string_view BloodStrikeItemNameKey = "item.tacz.painting.blood_strike_1";
inline constexpr int              BloodStrikeBlocksW     = 2;
inline constexpr int              BloodStrikeBlocksH     = 2;

constexpr bool isBloodStrikeVariant(std::string_view variant) {
    return variant == BloodStrikeVariantId;
}

constexpr bool isBloodStrikeMotif(std::string_view motifName) {
    return motifName == BloodStrikeMotifName;
}

} // namespace tacz::model::painting
