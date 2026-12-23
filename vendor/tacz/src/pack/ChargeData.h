#pragma once

#include <optional>

namespace tacz::pack {

enum class ChargeType { Auto, Hold, Delay };

// ChargeData.java defaults. Amounts are charge units per 20 Hz tick, not seconds.
struct ChargeData {
    std::optional<ChargeType> type = ChargeType::Auto;
    float increasePerTick = .2f;
    float decreasePerTick = .5f;
    float decreaseOnFire = 0;
    float maxCharge = 1;
    float fireThreshold = .6f;
    bool chargeDuringCooldown = true;
};

} // namespace tacz::pack
