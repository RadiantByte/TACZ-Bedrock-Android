#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace tacz::model::killamount {

inline constexpr double DefaultDurationSeconds = 3.0;
inline constexpr double MinDurationSeconds     = 0.1;
inline constexpr double MaxDurationSeconds     = 60.0;
inline constexpr float  ColorMaxKills          = 30.0f;

inline double clampDurationSeconds(double seconds) {
    if (!std::isfinite(seconds)) return DefaultDurationSeconds;
    return std::clamp(seconds, MinDurationSeconds, MaxDurationSeconds);
}

inline int64_t durationMsFromSeconds(double seconds) {
    return static_cast<int64_t>(clampDurationSeconds(seconds) * 1000.0);
}

inline uint32_t hsvToRgb24(float hue, float saturation, float value) {
    float const wrapped = hue - std::floor(hue);
    int const   i       = static_cast<int>(wrapped * 6.0f) % 6;
    float const f       = wrapped * 6.0f - static_cast<float>(i);
    float const p       = value * (1.0f - saturation);
    float const q       = value * (1.0f - f * saturation);
    float const t       = value * (1.0f - (1.0f - f) * saturation);
    float       r       = 0.f;
    float       g       = 0.f;
    float       b       = 0.f;
    switch (i) {
    case 0: r = value; g = t; b = p; break;
    case 1: r = q; g = value; b = p; break;
    case 2: r = p; g = value; b = t; break;
    case 3: r = p; g = q; b = value; break;
    case 4: r = t; g = p; b = value; break;
    case 5: r = value; g = p; b = q; break;
    default: break;
    }
    auto const channel = [](float c) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(static_cast<int>(c * 255.0f), 0, 255));
    };
    return (channel(r) << 16) | (channel(g) << 8) | channel(b);
}

struct KillAmountSample {
    bool        visible = false;
    std::string text;
    uint32_t    rgb24   = 0xFFFFFF;
    float       alpha   = 0.f;
};

struct KillAmountState {
    bool    active     = false;
    int64_t lastKillMs = -1;
    int     count      = 0;

    void reset() {
        active     = false;
        lastKillMs = -1;
        count      = 0;
    }

    void markKill(int64_t nowMs, int64_t timeoutMs) {
        if (!active || timeoutMs <= 0 || nowMs < lastKillMs || (nowMs - lastKillMs) > timeoutMs) {
            count = 0;
        }
        active     = true;
        lastKillMs = nowMs;
        ++count;
    }

    [[nodiscard]] KillAmountSample sample(int64_t nowMs, int64_t timeoutMs) const {
        if (!active || count <= 0 || timeoutMs <= 0 || nowMs < lastKillMs) {
            return {};
        }
        int64_t const remainTime = nowMs - lastKillMs;
        if (remainTime > timeoutMs) {
            return {};
        }
        std::string text = count < 10
            ? ("\xE2\x98\xA0 x 0" + std::to_string(count))
            : ("\xE2\x98\xA0 x " + std::to_string(count));
        float const    hue   = (1.0f - std::min(static_cast<float>(count) / ColorMaxKills, 1.0f)) * 0.15f;
        uint32_t const rgb24 = hsvToRgb24(hue, 0.75f, 1.0f);

        double const fadeOutTime = static_cast<double>(timeoutMs) / 3.0 * 2.0;
        float        alpha       = 1.0f;
        if (static_cast<double>(remainTime) > fadeOutTime) {
            double const denom = static_cast<double>(timeoutMs) - fadeOutTime;
            double const t     = denom > 0.0
                ? std::clamp((static_cast<double>(remainTime) - fadeOutTime) / denom, 0.0, 1.0)
                : 1.0;
            alpha              = static_cast<float>(1.0 - t * (240.0 / 255.0));
        }
        return {true, std::move(text), rgb24, alpha};
    }
};

} // namespace tacz::model::killamount
