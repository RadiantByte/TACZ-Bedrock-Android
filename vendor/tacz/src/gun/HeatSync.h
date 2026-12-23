#pragma once

#include "gun/HeatRules.h"
#include "pack/ResourceId.h"

namespace tacz::gun {
// Value identity only, never a stack/actor pointer. Prevent a previous slot/gun's
// heat projection from being applied during a draw before the next server tick.
inline int64_t heatIdentity(pack::ResourceId const& gun, int slot) {
    uint64_t value = 14695981039346656037ull;
    for (unsigned char c : gun.toString()) { value ^= c; value *= 1099511628211ull; }
    value ^= static_cast<uint32_t>(slot); value *= 1099511628211ull;
    return std::bit_cast<int64_t>(value);
}
} // namespace tacz::gun
