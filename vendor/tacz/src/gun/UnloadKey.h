#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace tacz::gun::unload {
enum Modifier : unsigned { Alt = 1, Ctrl = 2, Shift = 4 };

inline constexpr std::array<std::pair<std::string_view, int>, 25> NamedKeys{{
    {"Tab", 0x09},
    {"Enter", 0x0D},
    {"CapsLock", 0x14},
    {"Space", 0x20},
    {"PageUp", 0x21},
    {"PageDown", 0x22},
    {"End", 0x23},
    {"Home", 0x24},
    {"Left", 0x25},
    {"Up", 0x26},
    {"Right", 0x27},
    {"Down", 0x28},
    {"Insert", 0x2D},
    {"Delete", 0x2E},
    {"Semicolon", 0xBA},
    {"Equal", 0xBB},
    {"Comma", 0xBC},
    {"Minus", 0xBD},
    {"Period", 0xBE},
    {"Slash", 0xBF},
    {"Grave", 0xC0},
    {"BracketLeft", 0xDB},
    {"Backslash", 0xDC},
    {"BracketRight", 0xDD},
    {"Quote", 0xDE},
}};

struct KeyBinding {
    int key = 'R';
    unsigned modifiers = Alt;
    bool matches(int code, unsigned held) const { return code == key && held == modifiers; }
    std::string text() const {
        std::string out;
        if (modifiers & Ctrl) out += "Ctrl+";
        if (modifiers & Alt) out += "Alt+";
        if (modifiers & Shift) out += "Shift+";
        if (key >= 0x70 && key <= 0x7b) out += "F" + std::to_string(key - 0x70 + 1);
        else {
            std::string_view named;
            for (auto const& [name, code] : NamedKeys) {
                if (code == key) { named = name; break; }
            }
            if (!named.empty()) out += named;
            else if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) out += char(key);
            else if (key > 0) out += "VK_" + std::to_string(key);
        }
        return out;
    }
};
inline std::optional<KeyBinding> parseKey(std::string_view text) {
    KeyBinding result{0, 0};
    for (auto plus = text.find('+'); plus != std::string_view::npos; plus = text.find('+')) {
        auto part = text.substr(0, plus);
        unsigned bit = part == "Alt" ? Alt : part == "Ctrl" ? Ctrl : part == "Shift" ? Shift : 0;
        if (!bit || (result.modifiers & bit)) return {};
        result.modifiers |= bit;
        text.remove_prefix(plus + 1);
    }
    if (text.size() == 1 && ((text[0] >= 'A' && text[0] <= 'Z') || (text[0] >= '0' && text[0] <= '9'))) {
        result.key = text[0];
    } else {
        for (auto const& [name, code] : NamedKeys) {
            if (text == name) { result.key = code; break; }
        }
        if (!result.key) {
            for (int n = 1; n <= 12; ++n) if (text == "F" + std::to_string(n)) result.key = 0x70 + n - 1;
        }
        if (!result.key && text.starts_with("VK_") && text.size() > 3) {
            int val = 0;
            bool ok = true;
            for (char ch : text.substr(3)) {
                if (ch < '0' || ch > '9') { ok = false; break; }
                val = val * 10 + (ch - '0');
                if (val > 255) { ok = false; break; }
            }
            if (ok && val > 0) result.key = val;
        }
    }
    if (!result.key) return {};
    return result;
}
inline bool ordinaryReload(int key, unsigned modifiers, KeyBinding const& unload) {
    return key == 'R' && !(modifiers & Alt) && !unload.matches(key, modifiers);
}
}
