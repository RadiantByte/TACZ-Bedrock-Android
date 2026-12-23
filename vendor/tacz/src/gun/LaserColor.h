#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>
#include "gun/AttachmentRules.h"

// Laser colour rules of Java TACZ: LaserColorUtil, HSVSliderGroup, LaserConfig, and the
// "LaserColor" IntTag of AttachmentItemDataAccessor / GunItemDataAccessor.
// A colour is a Java int. The slider writes Color.HSBtoRGB(hue, saturation, 1) = 0xFFRRGGBB;
// consumers mask 0xFFFFFF. Absent tag = no custom colour, default red 0xFF0000.
namespace tacz::gun::laser {

inline constexpr int FallbackColor = 0xFF0000; // LaserColorUtil / accessors when nothing else is known
inline constexpr double SliderStep = 0.01;     // HSVSliderGroup ForgeSlider(min 0, max 1, step 0.01)

// ForgeSlider value of a requested slider position.
inline double sliderValue(double value) {
    if (!(value == value)) return 0;
    value = value < 0 ? 0 : value > 1 ? 1 : value;
    value = SliderStep * std::floor(value / SliderStep + 0.5);
    return value < 0 ? 0 : value > 1 ? 1 : value;
}

// java.awt.Color.HSBtoRGB, float arithmetic as in the JDK.
inline int hsbToRgb(float hue, float saturation, float brightness) {
    int r = 0, g = 0, b = 0;
    if (saturation == 0) {
        r = g = b = static_cast<int>(brightness * 255.0f + 0.5f);
    } else {
        float h = (hue - std::floor(hue)) * 6.0f;
        float f = h - std::floor(h);
        float p = brightness * (1.0f - saturation);
        float q = brightness * (1.0f - saturation * f);
        float t = brightness * (1.0f - (saturation * (1.0f - f)));
        auto c = [](float v) { return static_cast<int>(v * 255.0f + 0.5f); };
        switch (static_cast<int>(h)) {
        case 0: r = c(brightness); g = c(t); b = c(p); break;
        case 1: r = c(q); g = c(brightness); b = c(p); break;
        case 2: r = c(p); g = c(brightness); b = c(t); break;
        case 3: r = c(p); g = c(q); b = c(brightness); break;
        case 4: r = c(t); g = c(p); b = c(brightness); break;
        case 5: r = c(brightness); g = c(p); b = c(q); break;
        }
    }
    return static_cast<int>(0xff000000u | (static_cast<unsigned>(r) << 16) | (static_cast<unsigned>(g) << 8) | static_cast<unsigned>(b));
}

struct Hsb { float hue = 0, saturation = 0, brightness = 0; };

// java.awt.Color.RGBtoHSB.
inline Hsb rgbToHsb(int r, int g, int b) {
    int cmax = r > g ? r : g; if (b > cmax) cmax = b;
    int cmin = r < g ? r : g; if (b < cmin) cmin = b;
    Hsb out;
    out.brightness = static_cast<float>(cmax) / 255.0f;
    out.saturation = cmax != 0 ? static_cast<float>(cmax - cmin) / static_cast<float>(cmax) : 0.0f;
    if (out.saturation != 0) {
        float redc = static_cast<float>(cmax - r) / static_cast<float>(cmax - cmin);
        float greenc = static_cast<float>(cmax - g) / static_cast<float>(cmax - cmin);
        float bluec = static_cast<float>(cmax - b) / static_cast<float>(cmax - cmin);
        float hue;
        if (r == cmax) hue = bluec - greenc;
        else if (g == cmax) hue = 2.0f + redc - bluec;
        else hue = 4.0f + greenc - redc;
        hue = hue / 6.0f;
        if (hue < 0) hue = hue + 1.0f;
        out.hue = hue;
    }
    return out;
}

// What HSVSliderGroup stores for the two slider positions.
inline int encode(double hue, double saturation) {
    return hsbToRgb(static_cast<float>(sliderValue(hue)), static_cast<float>(sliderValue(saturation)), 1.0f);
}
// Slider positions HSVSliderGroup starts from for a stored colour (Color.RGBtoHSB of its RGB bytes).
inline Hsb decode(int color) {
    auto u = static_cast<unsigned>(color);
    return rgbToHsb(static_cast<int>((u >> 16) & 0xFF), static_cast<int>((u >> 8) & 0xFF), static_cast<int>(u & 0xFF));
}
// The server keeps the colour exactly as the slider would write it: opaque, 24 colour bits.
inline int normalize(int color) { return static_cast<int>(0xff000000u | (static_cast<unsigned>(color) & 0xFFFFFFu)); }
inline int rgb(int color) { return static_cast<int>(static_cast<unsigned>(color) & 0xFFFFFFu); }

// Integer.decode on "#hex" / "0xhex" / "0octal" / decimal, with optional sign.
inline std::optional<int> decodeInteger(std::string_view text) {
    bool negative = false;
    size_t i = 0;
    if (text.empty()) return std::nullopt;
    if (text[0] == '-') { negative = true; ++i; } else if (text[0] == '+') ++i;
    int radix = 10;
    if (text.substr(i, 2) == "0x" || text.substr(i, 2) == "0X") { radix = 16; i += 2; }
    else if (text.substr(i, 1) == "#") { radix = 16; i += 1; }
    else if (text.substr(i, 1) == "0" && text.size() > i + 1) { radix = 8; i += 1; }
    if (i >= text.size() || text[i] == '-' || text[i] == '+') return std::nullopt;
    long long value = 0;
    for (; i < text.size(); ++i) {
        char c = text[i];
        int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
        if (digit >= radix) return std::nullopt;
        value = value * radix + digit;
        if (value > 2147483648LL) return std::nullopt;
    }
    if (negative) value = -value;
    if (value > 2147483647LL || value < -2147483648LL) return std::nullopt;
    return static_cast<int>(value);
}

// LaserConfig of a gun or attachment display ("laser" object): default "#FF0000", editable by default.
struct Config {
    int defaultColor = static_cast<int>(0xFFFF0000u);
    bool canEdit = true;
    int length = 25;
    float width = 0.008f;
    float thirdPersonLength = 2.f;
    float thirdPersonWidth = 0.008f;
};
// nullopt when the display has no "laser" object (Java: laserConfig == null).
inline std::optional<Config> configOf(nlohmann::json const& display) {
    if (!display.is_object()) return std::nullopt;
    auto it = display.find("laser");
    if (it == display.end() || !it->is_object()) return std::nullopt;
    Config config;
    if (auto value = it->find("default_color"); value != it->end() && value->is_string()) {
        // Color.decode keeps the low 24 bits opaque; a bad string is Color.WHITE.
        auto decoded = decodeInteger(value->get<std::string>());
        config.defaultColor = decoded ? normalize(*decoded) : static_cast<int>(0xFFFFFFFFu);
    }
    if (auto value = it->find("can_edit"); value != it->end() && !value->is_null()) {
        if (value->is_boolean()) config.canEdit = value->get<bool>();
        else if (value->is_string()) config.canEdit = value->get<std::string>() == "true";
    }
    auto number = [&](char const* key, double fallback) {
        auto value = it->find(key);
        if (value == it->end() || !value->is_number()) return fallback;
        auto result = value->get<double>();
        return std::isfinite(result) ? result : 0.0;
    };
    auto dimension = [&](char const* key, float fallback) {
        auto value = number(key, fallback);
        return std::abs(value) <= std::numeric_limits<float>::max() ? static_cast<float>(value) : 0.f;
    };
    config.length = static_cast<int>(std::clamp(number("length", config.length), 0.0,
        static_cast<double>(std::numeric_limits<int>::max())));
    config.width = dimension("width", config.width);
    config.thirdPersonLength = dimension("third_person_length", config.thirdPersonLength);
    config.thirdPersonWidth = dimension("third_person_width", config.thirdPersonWidth);
    return config;
}

// hasCustomLaserColor / getLaserColor: the "LaserColor" IntTag (tag type 3). type is a slot constant for the
// attachment installed there ("Attachment<TYPE>/tag/LaserColor"), or empty for the gun's own root tag.
inline std::optional<int> stored(NbtReader const& read, std::string_view type) {
    if (!read) return std::nullopt;
    std::vector<std::string> path;
    if (!type.empty()) {
        std::string key = "Attachment" + std::string(type);
        if (read({}, key, 0) != 10 || read({key}, "tag", 0) != 10) return std::nullopt;
        path = {key, "tag"};
    }
    if (read(path, "LaserColor", 0) != 3) return std::nullopt;
    auto value = read(path, "LaserColor", 1);
    if (!value.is_number_integer()) return std::nullopt;
    return static_cast<int>(value.get<int64_t>());
}

inline std::optional<int> readGunColor(NbtReader const& read) {
    return stored(read, {});
}

inline std::optional<int> readAttachmentColor(NbtReader const& read, std::string_view type) {
    return stored(read, type);
}

// LaserColorUtil.getLaserColor(stack): the stored colour, else the display default, else red.
inline int resolve(std::optional<int> stored, std::optional<Config> const& config) {
    if (stored) return *stored;
    return config ? config->defaultColor : FallbackColor;
}

} // namespace tacz::gun::laser
