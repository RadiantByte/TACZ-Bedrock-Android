#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include "gun/RecoilPush.h"

namespace tacz::gun::recoilmotion {
// Behavior switch, independent of the default-off diagnostic switches.
inline std::atomic_bool enabled{true};

enum class Notification { Skip, Legacy, Explicit };
inline Notification notification(double strength, bool player, bool passenger,
    bool alive, bool dead, bool connected, bool sameDimension, bool explicitEnabled) {
    if (!std::isfinite(strength) || strength <= 0 || !player || passenger
        || !alive || dead || !connected || !sameDimension) return Notification::Skip;
    return explicitEnabled ? Notification::Explicit : Notification::Legacy;
}

struct TickSelection {
    uint64_t value;
    char const* source;
    uint64_t native;
    std::optional<uint64_t> replay;
};
// Native typed API is preferred. At pre-native-subTick a different replay tick
// is the processed-frame candidate already observed by 0.4.48 diagnostics.
// Never substitute Level/shot/last-received tick or apply a +/-1 adjustment.
inline TickSelection selectTick(uint64_t native, std::optional<uint64_t> replay) {
    if (replay && *replay != native) return {*replay, "replayCurrentTick", native, replay};
    return {native, "PlayerInputTick", native, replay};
}

// Compare with the float vector actually written to lerpMotion, including its
// rounding. A mismatch is diagnostic only; the packet retains the written total.
inline bool readbackMatches(glm::dvec3 requested, glm::dvec3 readback) {
    return finiteRecoilVector(requested) && finiteRecoilVector(readback)
        && readback.x == static_cast<float>(requested.x)
        && readback.y == static_cast<float>(requested.y)
        && readback.z == static_cast<float>(requested.z);
}
} // namespace tacz::gun::recoilmotion
