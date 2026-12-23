#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace tacz::model::ammobox {

inline constexpr int32_t          IronLevel          = 0;
inline constexpr int32_t          GoldLevel          = 1;
inline constexpr int32_t          DiamondLevel       = 2;
inline constexpr int32_t          BaseStacksPerLevel = 3;
inline constexpr uint32_t         DefaultColor       = 0x727D6B;
inline constexpr std::string_view EmptyAmmoId        = "tacz:empty";

struct AmmoBoxState {
    std::string            ammoId;
    int32_t                ammoCount       = 0;
    int32_t                level           = IronLevel;
    bool                   creative        = false;
    bool                   allTypeCreative = false;
    std::optional<int32_t> color;

    bool operator==(AmmoBoxState const&) const = default;
};

constexpr bool isEmptyAmmoId(std::string_view ammoId) {
    return ammoId.empty() || ammoId == EmptyAmmoId;
}

constexpr int32_t clampLevel(int32_t level) {
    return std::clamp(level, IronLevel, DiamondLevel);
}

constexpr int32_t maxCapacity(int32_t stackSize, int32_t level, int32_t stacksPerLevel = BaseStacksPerLevel) {
    int64_t const safeStack  = static_cast<int64_t>(std::max<int32_t>(1, stackSize));
    int64_t const safeStacks = static_cast<int64_t>(std::max<int32_t>(1, stacksPerLevel));
    int64_t const multiplier = static_cast<int64_t>(clampLevel(level) + 1);
    int64_t const total      = safeStack * safeStacks * multiplier;
    return static_cast<int32_t>(std::min<int64_t>(total, std::numeric_limits<int32_t>::max()));
}

inline int32_t statueIndex(AmmoBoxState const& state) {
    if (state.allTypeCreative) {
        return 8;
    }
    bool const idEmpty = isEmptyAmmoId(state.ammoId);
    if (state.creative) {
        return idEmpty ? 6 : 7;
    }
    int32_t const openStatue = (idEmpty || state.ammoCount <= 0) ? 0 : 1;
    return openStatue + 2 * clampLevel(state.level);
}

inline float fillFraction(AmmoBoxState const& state, int32_t stackSize, int32_t stacksPerLevel = BaseStacksPerLevel) {
    if (state.allTypeCreative) {
        return 1.0f;
    }
    if (isEmptyAmmoId(state.ammoId)) {
        return 0.0f;
    }
    if (state.creative) {
        return 1.0f;
    }
    if (state.ammoCount <= 0) {
        return 0.0f;
    }
    int32_t const cap = maxCapacity(stackSize, state.level, stacksPerLevel);
    return std::clamp(static_cast<float>(state.ammoCount) / static_cast<float>(cap), 0.0f, 1.0f);
}

inline uint32_t effectiveColor(AmmoBoxState const& state) {
    if (state.color) {
        return static_cast<uint32_t>(*state.color) & 0xFFFFFFu;
    }
    return DefaultColor;
}

inline bool canExtractToEmptySlot(AmmoBoxState const& state) {
    return !state.allTypeCreative && !state.creative && !isEmptyAmmoId(state.ammoId) && state.ammoCount > 0;
}

inline bool canDepositAmmoType(AmmoBoxState const& state, std::string_view slotAmmoId) {
    if (state.allTypeCreative || isEmptyAmmoId(slotAmmoId)) {
        return false;
    }
    return isEmptyAmmoId(state.ammoId) || state.ammoId == slotAmmoId;
}

struct BoxSlotActionResult {
    bool    applied          = false;
    int32_t extractedToSlot  = 0;
    int32_t consumedFromSlot = 0;
};

// Matches Java AmmoBoxItem.overrideStackedOnOther on an empty slot.
inline BoxSlotActionResult applyRightClickEmptySlot(AmmoBoxState& state, int32_t stackSize) {
    if (!canExtractToEmptySlot(state)) {
        return {};
    }
    int32_t const safeStack = std::max<int32_t>(1, stackSize);
    int32_t const take      = std::min(safeStack, state.ammoCount);
    if (take <= 0) {
        return {};
    }
    state.ammoCount -= take;
    if (state.ammoCount <= 0) {
        state.ammoCount = 0;
        state.ammoId.clear();
    }
    return {true, take, 0};
}

// Matches Java AmmoBoxItem.overrideStackedOnOther on a tacz:ammo slot.
inline BoxSlotActionResult applyRightClickAmmoSlot(
    AmmoBoxState&    state,
    std::string_view slotAmmoId,
    int32_t          slotCount,
    int32_t          stackSize,
    int32_t          stacksPerLevel = BaseStacksPerLevel
) {
    if (slotCount <= 0 || !canDepositAmmoType(state, slotAmmoId)) {
        return {};
    }
    if (isEmptyAmmoId(state.ammoId)) {
        state.ammoId = std::string(slotAmmoId);
    }
    if (state.creative) {
        state.ammoCount = std::numeric_limits<int32_t>::max();
        return {true, 0, 0};
    }
    int32_t const cap  = maxCapacity(stackSize, state.level, stacksPerLevel);
    int32_t const need = std::max<int32_t>(0, cap - std::max<int32_t>(0, state.ammoCount));
    int32_t const take = std::min(slotCount, need);
    if (take <= 0) {
        return {};
    }
    state.ammoCount = std::max<int32_t>(0, state.ammoCount) + take;
    return {true, 0, take};
}

} // namespace tacz::model::ammobox
