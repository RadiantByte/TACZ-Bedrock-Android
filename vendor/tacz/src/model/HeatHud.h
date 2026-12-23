#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace tacz::model::heatHud {
inline float scale(float previous, float progress) {
    float target = progress / 8.f + .75f;
    if (previous < target) previous += .05f;
    if (previous > target) previous -= .025f;
    if (previous > target - .03f && previous < target + .055f) previous = target;
    return previous;
}
inline uint32_t color(float progress, bool locked, int tick) {
    if (locked) return tick % 20 < 10 ? 0xFF0000 : 0xFFFF00;
    if (progress < .4f) return 0xFFFFFF;
    if (progress <= .65f) return 0xFFFF00 | static_cast<uint32_t>(255 * (1 - (progress * 4 - 1.6f)));
    auto green = static_cast<uint32_t>(255 * (1 - std::clamp((progress - .65f) / .35f, 0.f, 1.f)));
    return 0xFF0000 | (green << 8);
}
// Java HeatBarOverlay.renderOverheat sets pGraphics.setColor(1, 0.1f, 0.1f, 1) / (1, 1, 0.1f, 1) on HEATBASE.
inline uint32_t frameColor(bool locked, int tick) {
    if (!locked) return 0xFFFFFF;
    return tick % 20 < 10 ? 0xFF1A1A : 0xFFFF1A;
}
struct CenterPos {
    float x = 0.f;
    float y = 0.f;
    bool operator==(CenterPos const&) const = default;
};
// Java passes (int)(width / heatScale) / 2 into poseStack.scale(heatScale), creating +-1px truncation wobble on cooldown.
inline CenterPos centerPos(float screenWidth, float screenHeight, float scale) {
    if (scale <= 0.f || !std::isfinite(scale)) return {screenWidth * 0.5f, screenHeight * 0.5f};
    return {
        static_cast<float>(static_cast<int>(screenWidth / scale) / 2) * scale,
        static_cast<float>(static_cast<int>(screenHeight / scale) / 2) * scale
    };
}
inline std::string label(float progress, bool locked) {
    if (locked) return "!OVERHEAT!";
    int tenths = static_cast<int>(std::round(std::clamp(progress, 0.f, 1.f) * 1000));
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "%";
}
} // namespace tacz::model::heatHud
