#pragma once

#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace tacz::pack {

enum class TextAlign { Left, Center, Right };

struct RangefinderConfig {
    float maxDistance = 512.0f;
    int refreshTick = 2;
    bool showImpactPrediction = false;
    uint32_t impactPredictionColor = 0xFFFFFFFFu;
    float impactPredictionScale = 1.0f;
};

struct TextShowConfig {
    float scale = 1.0f;
    TextAlign align = TextAlign::Center;
    bool shadow = false;
    uint32_t color = 0xFFFFFFu;
    int textLight = 15;
    std::string textKey;
    std::optional<RangefinderConfig> rangefinder;
};

inline uint32_t parseHexColorRgb(std::string_view text, uint32_t fallback = 0xFFFFFFu) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    if (text.starts_with('#')) text.remove_prefix(1);
    else if (text.starts_with("0x") || text.starts_with("0X")) text.remove_prefix(2);
    if (text.size() != 6 && text.size() != 8) return fallback;
    uint32_t value = 0;
    for (char c : text) {
        int digit = -1;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') digit = 10 + (c - 'A');
        else return fallback;
        value = (value << 4) | static_cast<uint32_t>(digit);
    }
    return value & 0xFFFFFFu;
}

} // namespace tacz::pack
