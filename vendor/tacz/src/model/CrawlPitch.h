#pragma once

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace tacz::model {

struct CrawlPitchLimits {
    float up = 45.f, down = 30.f;
};

inline float crawlPitchLimit(nlohmann::json const& config, char const* key, float fallback) {
    auto it = config.find(key);
    if (it == config.end() || !it->is_number()) return fallback;
    auto value = it->get<double>();
    return std::isfinite(value) ? static_cast<float>(std::clamp(value, 0., 90.)) : fallback;
}

inline CrawlPitchLimits crawlPitchLimits(nlohmann::json const& config) {
    return {crawlPitchLimit(config, "crawlPitchUp", 45.f), crawlPitchLimit(config, "crawlPitchDown", 30.f)};
}

// Input is an ACTUAL pitch change in degrees: negative up, positive down.
// Include zero in the allowed interval so an already-outside view can recover
// inward without snapping or forcing a minimum correction on small mouse turns.
inline double crawlPitchDegrees(double delta, double current, CrawlPitchLimits limits) {
    if (!std::isfinite(current) || !std::isfinite(delta)) return delta;
    return std::clamp(delta, std::min(0., -limits.up - current), std::max(0., limits.down - current));
}

// Java MouseHandlerMixin:83-88 reference in Entity.turn input units. Java's
// 0.15F is promoted to double in the division; it is not another sensitivity
// factor to apply at the Bedrock hook. Kept offline-testable beside the adapter.
inline double javaCrawlPitchInput(double input, double current, CrawlPitchLimits limits) {
    return std::clamp(input, std::min(0., (-limits.up-current)/double(.15f)),
        std::max(0., (limits.down-current)/double(.15f)));
}

struct MouseTurn {
    float pitch, yaw; // native _applyTurnDelta: actual pitch = -pitch, yaw = +yaw, degrees
};

inline MouseTurn crawlMouseTurn(MouseTurn input, float sensitivity, double currentPitch,
    CrawlPitchLimits limits, bool gunHeld, bool crawling, bool programmatic = false) {
    if (!gunHeld || programmatic) return input;
    MouseTurn applied{input.pitch * sensitivity, input.yaw * sensitivity};
    if (crawling) applied.pitch = static_cast<float>(-crawlPitchDegrees(-applied.pitch, currentPitch, limits));
    return applied;
}

} // namespace tacz::model
