#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tacz::model::settings_ui {

namespace utf8 {

inline size_t prevCodepoint(std::string_view s, size_t pos) {
    pos = std::min(pos, s.size());
    if (pos == 0) return 0;
    --pos;
    while (pos > 0 && (static_cast<unsigned char>(s[pos]) & 0xC0u) == 0x80u) {
        --pos;
    }
    return pos;
}

inline size_t nextCodepoint(std::string_view s, size_t pos) {
    pos = std::min(pos, s.size());
    if (pos >= s.size()) return s.size();
    ++pos;
    while (pos < s.size() && (static_cast<unsigned char>(s[pos]) & 0xC0u) == 0x80u) {
        ++pos;
    }
    return pos;
}

inline bool isWordByte(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c >= 0x80u;
}

inline int utf16Length(std::string_view s) {
    int units = 0;
    for (size_t i = 0; i < s.size();) {
        auto const b = static_cast<unsigned char>(s[i]);
        if (b < 0x80u) {
            ++i;
            ++units;
        } else if ((b & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            i += 2;
            ++units;
        } else if ((b & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            i += 3;
            ++units;
        } else if ((b & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            i += 4;
            units += 2;
        } else {
            ++i;
            ++units;
        }
    }
    return units;
}

inline size_t byteOffsetForUtf16Index(std::string_view s, int utf16Index) {
    if (utf16Index <= 0) return 0;
    int units = 0;
    for (size_t i = 0; i < s.size();) {
        if (units >= utf16Index) return i;
        auto const b     = static_cast<unsigned char>(s[i]);
        size_t     next  = i + 1;
        int        width = 1;
        if (b < 0x80u) {
            next  = i + 1;
            width = 1;
        } else if ((b & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            next  = i + 2;
            width = 1;
        } else if ((b & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            next  = i + 3;
            width = 1;
        } else if ((b & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            next  = i + 4;
            width = 2;
        }
        if (units + width > utf16Index) return i;
        units += width;
        i = next;
    }
    return s.size();
}

inline std::string sanitizeAndTruncate(std::string_view s, size_t maxBytes) {
    std::string out;
    out.reserve(std::min(s.size(), maxBytes));
    for (size_t i = 0; i < s.size();) {
        size_t const next = nextCodepoint(s, i);
        auto const   b    = static_cast<unsigned char>(s[i]);
        if (b >= 0x20u && b != 0x7Fu) {
            size_t const len = next - i;
            if (out.size() + len > maxBytes) break;
            out.append(s.substr(i, len));
        }
        i = next;
    }
    return out;
}

} // namespace utf8

struct TextEdit {
    std::string text;
    size_t      caret       = 0;
    bool        allSelected = false;

    [[nodiscard]] std::string const& value() const { return text; }
    [[nodiscard]] bool               empty() const { return text.empty(); }

    void clear() {
        text.clear();
        caret       = 0;
        allSelected = false;
    }

    void set(std::string value) {
        text        = std::move(value);
        caret       = text.size();
        allSelected = false;
    }

    void selectAll() {
        caret       = text.size();
        allSelected = !text.empty();
    }

    void home() {
        caret       = 0;
        allSelected = false;
    }

    void end() {
        caret       = text.size();
        allSelected = false;
    }

    void setCaretAt(size_t bytePos) {
        caret       = std::min(bytePos, text.size());
        allSelected = false;
    }

    void left(bool ctrl) {
        if (allSelected) {
            caret       = 0;
            allSelected = false;
            return;
        }
        if (!ctrl) {
            caret = utf8::prevCodepoint(text, caret);
            return;
        }
        size_t pos = caret;
        while (pos > 0) {
            size_t const prev = utf8::prevCodepoint(text, pos);
            if (utf8::isWordByte(static_cast<unsigned char>(text[prev]))) break;
            pos = prev;
        }
        while (pos > 0) {
            size_t const prev = utf8::prevCodepoint(text, pos);
            if (!utf8::isWordByte(static_cast<unsigned char>(text[prev]))) break;
            pos = prev;
        }
        caret = pos;
    }

    void right(bool ctrl) {
        if (allSelected) {
            caret       = text.size();
            allSelected = false;
            return;
        }
        if (!ctrl) {
            caret = utf8::nextCodepoint(text, caret);
            return;
        }
        size_t pos = caret;
        while (pos < text.size()) {
            if (!utf8::isWordByte(static_cast<unsigned char>(text[pos]))) break;
            pos = utf8::nextCodepoint(text, pos);
        }
        while (pos < text.size()) {
            if (utf8::isWordByte(static_cast<unsigned char>(text[pos]))) break;
            pos = utf8::nextCodepoint(text, pos);
        }
        caret = pos;
    }

    bool type(std::string_view utf8Text, size_t maxLen = 64) {
        bool   changed  = false;
        size_t runStart = 0;
        auto   flushRun = [&](size_t end) {
            if (end <= runStart) return;
            std::string_view const seg = utf8Text.substr(runStart, end - runStart);
            std::string            clean;
            clean.reserve(seg.size());
            for (size_t j = 0; j < seg.size();) {
                size_t const next = utf8::nextCodepoint(seg, j);
                auto const   b    = static_cast<unsigned char>(seg[j]);
                if (b >= 0x20u && b != 0x7Fu) {
                    clean.append(seg.substr(j, next - j));
                }
                j = next;
            }
            if (clean.empty()) return;

            if (allSelected) {
                text.clear();
                caret       = 0;
                allSelected = false;
            }
            if (text.size() >= maxLen) return;
            size_t const room = maxLen - text.size();
            if (clean.size() > room) {
                size_t cut = 0;
                while (cut < clean.size()) {
                    size_t const next = utf8::nextCodepoint(clean, cut);
                    if (next > room) break;
                    cut = next;
                }
                clean.resize(cut);
            }
            if (clean.empty()) return;
            caret = std::min(caret, text.size());
            text.insert(caret, clean);
            caret += clean.size();
            changed = true;
        };

        for (size_t i = 0; i < utf8Text.size();) {
            size_t const next = utf8::nextCodepoint(utf8Text, i);
            if (static_cast<unsigned char>(utf8Text[i]) == 0x08u) {
                flushRun(i);
                if (backspace()) changed = true;
                runStart = next;
            }
            i = next;
        }
        flushRun(utf8Text.size());
        return changed;
    }

    bool paste(std::string_view utf8Text, size_t maxLen = 64) { return type(utf8Text, maxLen); }

    bool backspace() {
        if (allSelected) {
            if (text.empty()) {
                allSelected = false;
                return false;
            }
            clear();
            return true;
        }
        if (caret == 0 || text.empty()) return false;
        caret            = std::min(caret, text.size());
        size_t const prev = utf8::prevCodepoint(text, caret);
        text.erase(prev, caret - prev);
        caret = prev;
        return true;
    }

    bool erase() {
        if (allSelected) {
            if (text.empty()) {
                allSelected = false;
                return false;
            }
            clear();
            return true;
        }
        if (caret >= text.size()) return false;
        size_t const next = utf8::nextCodepoint(text, caret);
        text.erase(caret, next - caret);
        return true;
    }
};

struct NumberInput : TextEdit {
    std::string origin;
    bool        clampOut    = false;
    bool        integerOnly = false;

    static std::string formatValue(double value, int decimals, bool integer) {
        if (!std::isfinite(value)) return "0";
        if (integer || decimals <= 0) {
            return std::to_string(static_cast<long long>(std::llround(value)));
        }
        char buf[64]{};
        auto const res = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::fixed, decimals);
        if (res.ec != std::errc{}) return "0";
        std::string s(buf, res.ptr);
        if (auto dot = s.find('.'); dot != std::string::npos) {
            while (!s.empty() && s.back() == '0') s.pop_back();
            if (!s.empty() && s.back() == '.') s.pop_back();
        }
        if (s == "-0") s = "0";
        return s;
    }

    void begin(double value, int decimals, bool integer) {
        integerOnly = integer;
        clampOut    = false;
        origin      = formatValue(value, decimals, integer);
        set(origin);
        selectAll();
    }

    void restore() { set(origin); }

    bool typeNumeric(std::string_view utf8Text, bool allowNegative) {
        std::string filtered;
        filtered.reserve(utf8Text.size());
        bool hasDot = !allSelected && text.find('.') != std::string::npos;
        bool atZero = allSelected || (caret == 0 && (text.empty() || text.front() != '-'));
        for (char ch : utf8Text) {
            if (ch >= '0' && ch <= '9') {
                filtered.push_back(ch);
                atZero = false;
            } else if (ch == '-' && allowNegative && atZero && filtered.empty()) {
                filtered.push_back(ch);
                atZero = false;
            } else if (ch == '.' && !integerOnly && !hasDot) {
                filtered.push_back(ch);
                hasDot = true;
            }
        }
        if (filtered.empty()) return false;
        return type(filtered, 24);
    }

    bool digitKey(int code, bool allowNegative = true) {
        if (code >= '0' && code <= '9') return typeNumeric(std::string(1, static_cast<char>(code)), allowNegative);
        if (code >= 0x60 && code <= 0x69) {
            return typeNumeric(std::string(1, static_cast<char>('0' + (code - 0x60))), allowNegative);
        }
        if (code == 0xBD || code == 0x6D) return typeNumeric("-", allowNegative);
        if ((code == 0xBE || code == 0x6E) && !integerOnly) return typeNumeric(".", allowNegative);
        if (code == 0x08) return backspace();
        return false;
    }

    [[nodiscard]] std::optional<double> parsed(double minimum, double maximum) const {
        if (text.empty() || text == "-" || text.front() == '.' || text.back() == '.') return std::nullopt;
        if (text.size() >= 2 && text[0] == '-' && text[1] == '.') return std::nullopt;
        double     result = 0.0;
        auto const conv   = std::from_chars(text.data(), text.data() + text.size(), result);
        if (conv.ec != std::errc{} || conv.ptr != text.data() + text.size() || !std::isfinite(result)) {
            return std::nullopt;
        }
        if (integerOnly && std::trunc(result) != result) return std::nullopt;
        if (result < minimum || result > maximum) {
            if (!clampOut) return std::nullopt;
            result = std::clamp(result, minimum, maximum);
        }
        return result;
    }

    std::optional<double> committed(double minimum, double maximum) {
        clampOut  = true;
        auto val  = parsed(minimum, maximum);
        clampOut  = false;
        return val;
    }
};

inline constexpr float ScrollBarReach = 1.f;
inline constexpr float RowBarGutter   = 4.f;

struct ScrollBar {
    float x     = 0.f;
    float top   = 0.f;
    float track = 0.f;
    float thumb = 0.f;
    float range = 0.f;
    float pos   = 0.f;

    [[nodiscard]] bool scrolls() const { return range > 0.f && track > thumb; }

    [[nodiscard]] float thumbTop() const {
        return scrolls() ? top + (track - thumb) * std::clamp(pos / range, 0.f, 1.f) : top;
    }

    [[nodiscard]] bool hit(float px, float py) const {
        return scrolls() && px >= x - ScrollBarReach && px < x + 3.f && py >= top && py < top + track;
    }

    [[nodiscard]] float grabAt(float py) const {
        float const t = thumbTop();
        return (py >= t && py <= t + thumb) ? (py - t) : (thumb * 0.5f);
    }

    [[nodiscard]] float posAt(float py, float grab) const {
        float const room = track - thumb;
        if (!(room > 0.f) || !(range > 0.f)) return 0.f;
        return std::clamp((py - grab - top) / room, 0.f, 1.f) * range;
    }
};

inline ScrollBar rowScrollBar(float x, float top, float track, int count, int visible, int first, float minThumb = 8.f) {
    ScrollBar b{x, top, track, track, 0.f, 0.f};
    if (count > visible && visible > 0 && track > 0.f) {
        b.thumb = std::min(track, std::max(minThumb, track * static_cast<float>(visible) / static_cast<float>(count)));
        b.range = static_cast<float>(count - visible);
        b.pos   = static_cast<float>(first);
    }
    return b;
}

struct PressOrder {
    bool pressQueued = false;
    bool releaseLast = false;

    void pressed() {
        pressQueued = true;
        releaseLast = false;
    }
    void released() { releaseLast = pressQueued; }
    void clear() { *this = {}; }
    bool takeReleaseAfterPress() {
        bool const after = releaseLast;
        clear();
        return after;
    }
};

struct SettingsTableLayout {
    static constexpr float headerHeight          = 20.f;
    static constexpr float theadHeight           = 12.f;
    static constexpr float rowHeight             = 14.f;
    static constexpr float footerHeight          = 44.f;
    static constexpr float navItemHeight         = 14.f;
    static constexpr float sidebarWidth          = 112.f;
    static constexpr float pad                   = 6.f;
    static constexpr float gap                   = 6.f;
    static constexpr float stateWidth            = 24.f;
    static constexpr float closeWidth            = 58.f;
    static constexpr float descriptionLineHeight = 12.f;
    static constexpr int   descriptionLines      = 2;
    static constexpr float minNavStep            = 11.f;
    static constexpr float minWidth              = 440.f;
    static constexpr float margin                = 16.f;
    static constexpr float marginY               = 12.f;
    static constexpr float headActionWidth       = 84.f;
    static constexpr float captureButtonWidth    = 40.f;
    static constexpr float captureButtonGap      = 3.f;
    static constexpr float stepperColumnWidth    = 96.f;
    static constexpr float arrowWidth            = 11.f;
    static constexpr float sliderValueWidth      = 50.f;
    static constexpr float footerButtonWidth     = 50.f;
    static constexpr float footerButtonHeight    = 11.f;
    static constexpr int   pinnedItems           = 2;

    enum class Zone { None, Search, Close, Nav, Row, Footer, Version };
    enum class Column { Name, State, Key };
    struct Hit {
        Zone   zone   = Zone::None;
        int    index  = -1;
        Column column = Column::Name;
        float  x      = 0.f;
        float  y      = 0.f;
    };

    float left{}, top{}, width{}, height{};
    float searchX{}, searchWidth{}, closeX{};
    float navTop{}, navBottom{};
    float navStep = navItemHeight;
    float tableLeft{}, tableWidth{}, theadTop{}, rowsTop{}, footerTop{};
    float nameX{}, stateX{}, keyX{}, keyWidth{};
    float versionX{}, versionWidth{};
    int   first{}, visible{}, count{}, navCount{};

    static float minHeight(int navItems) {
        return std::max(230.f, footerHeight + headerHeight + 12.f + static_cast<float>(std::max(navItems, 0)) * minNavStep);
    }

    static float scaleFor(float screenWidth, float screenHeight, int navItems) {
        if (!(screenWidth > 0.f) || !(screenHeight > 0.f) || !std::isfinite(screenWidth) || !std::isfinite(screenHeight)) {
            return 1.f;
        }
        float const scale = std::min({1.f, screenWidth / (minWidth + margin), screenHeight / (minHeight(navItems) + marginY)});
        return scale < 1.f ? scale * 0.999f : 1.f;
    }

    static int clampFirst(int firstRow, int totalRows, int visibleRows) {
        return std::clamp(firstRow, 0, std::max(0, totalRows - visibleRows));
    }

    static int reveal(int firstRow, int row, int visibleRows) {
        if (visibleRows <= 0 || row < 0) return firstRow;
        if (row < firstRow) return row;
        if (row >= firstRow + visibleRows) return row - visibleRows + 1;
        return firstRow;
    }

    static SettingsTableLayout fit(float screenWidth, float screenHeight, int totalRows, int firstRow, int navItems) {
        SettingsTableLayout t;
        t.navCount = std::max(navItems, 0);
        if (!std::isfinite(screenWidth) || !std::isfinite(screenHeight) || screenWidth < minWidth + margin
            || screenHeight < minHeight(navItems) + marginY) {
            return t;
        }
        t.count  = std::max(totalRows, 0);
        t.width  = std::min(640.f, screenWidth - margin);
        t.height = std::min(380.f, screenHeight - marginY);
        t.left   = std::round((screenWidth - t.width) * 0.5f);
        t.top    = std::round((screenHeight - t.height) * 0.5f);
        if (navItems > 0) {
            float const room = t.height - footerHeight - headerHeight - 12.f;
            t.navStep        = std::max(minNavStep, std::min(navItemHeight, std::floor(room / static_cast<float>(navItems))));
        }
        t.closeX      = t.left + t.width - pad - closeWidth;
        t.searchWidth = std::min(170.f, t.width * 0.4f);
        t.searchX     = t.closeX - gap - t.searchWidth;
        t.footerTop   = t.top + t.height - footerHeight;
        float const body = t.top + headerHeight;
        t.navTop      = body;
        t.navBottom   = t.footerTop;
        t.tableLeft   = t.left + sidebarWidth;
        t.tableWidth  = t.width - sidebarWidth;
        t.theadTop    = body;
        t.rowsTop     = body + theadHeight;
        t.keyWidth    = t.tableWidth < 380.f ? 70.f : std::clamp(t.tableWidth * 0.28f, 88.f, 150.f);
        t.nameX       = t.tableLeft + pad;
        t.visible     = std::max(0, static_cast<int>((t.footerTop - t.rowsTop - 2.f) / rowHeight));
        t.keyX        = t.tableLeft + t.contentWidth() - pad - t.keyWidth;
        t.stateX      = t.keyX - gap - stateWidth;
        t.first       = clampFirst(firstRow, t.count, t.visible);
        return t;
    }

    void placeVersion(float titleWidth, float verWidth) {
        versionX     = left + pad + titleWidth + 4.f;
        versionWidth = usable() && verWidth > 0.f && versionX + verWidth <= searchX - gap ? verWidth : 0.f;
    }

    [[nodiscard]] bool  usable() const { return visible > 0; }
    [[nodiscard]] float rowsRight() const { return tableLeft + tableWidth; }
    [[nodiscard]] float contentWidth() const { return tableWidth - (count > visible ? RowBarGutter : 0.f); }
    [[nodiscard]] float rowWidth() const { return contentWidth() - 2.f; }
    [[nodiscard]] float rowY(int index) const { return rowsTop + static_cast<float>(index - first) * rowHeight; }
    [[nodiscard]] float controlX() const { return stateX; }
    [[nodiscard]] float controlWidth() const { return keyX + keyWidth - stateX; }

    [[nodiscard]] float navItemY(int index) const { return navTop + 4.f + static_cast<float>(index) * navStep; }
    [[nodiscard]] float pinnedItemY(int k) const {
        return navBottom - 4.f - static_cast<float>(pinnedItems - k) * navStep;
    }

    [[nodiscard]] float headActionX(bool hotkeys) const {
        return (hotkeys ? keyX : stateX - 6.f) - gap - headActionWidth;
    }
    [[nodiscard]] bool headAction(float x, float y, bool hotkeys) const {
        float const ax = headActionX(hotkeys);
        return usable() && y >= theadTop && y < rowsTop && x >= ax && x < ax + headActionWidth;
    }

    [[nodiscard]] float captureButtonX(int index, int btnCount) const {
        return keyX - gap - static_cast<float>(btnCount - index) * (captureButtonWidth + captureButtonGap)
             + captureButtonGap;
    }
    [[nodiscard]] int captureButton(float x, float y, float rowTop, int btnCount) const {
        if (y < rowTop + 1.5f || y >= rowTop + 1.5f + footerButtonHeight) return -1;
        for (int i = 0; i < btnCount; ++i) {
            float const bx = captureButtonX(i, btnCount);
            if (x >= bx && x < bx + captureButtonWidth) return i;
        }
        return -1;
    }

    [[nodiscard]] bool onListScrollbar(float x, float y) const {
        return count > visible && x >= rowsRight() - 3.f - ScrollBarReach && x < rowsRight() && y >= rowsTop
            && y < rowsTop + static_cast<float>(visible) * rowHeight;
    }

    [[nodiscard]] bool onDescriptionScrollbar(float x, float y, int lines) const {
        float const right = left + width;
        return lines > descriptionLines && x >= right - pad - 2.f && x < right && y >= footerTop + 3.f
            && y < footerTop + 3.f + static_cast<float>(descriptionLines) * descriptionLineHeight;
    }

    [[nodiscard]] float stepperWidth() const { return stepperColumnWidth; }
    [[nodiscard]] float stepperX() const { return keyX + keyWidth - stepperColumnWidth; }
    [[nodiscard]] int   stepperPart(float x) const {
        float const sx = stepperX();
        float const sw = stepperWidth();
        if (x < sx || x >= sx + sw) return 2;
        if (x < sx + arrowWidth) return -1;
        if (x >= sx + sw - arrowWidth) return 1;
        return 0;
    }

    [[nodiscard]] float sliderX() const { return controlX(); }
    [[nodiscard]] float sliderWidth() const { return std::max(0.f, controlWidth() - sliderValueWidth - 4.f); }
    [[nodiscard]] float sliderValueX() const { return controlX() + controlWidth() - sliderValueWidth; }

    [[nodiscard]] float sliderFraction(float x) const {
        if (x >= sliderValueX()) return -1.f;
        float const usableTrack = sliderWidth() - 6.f;
        if (!(usableTrack > 0.f)) return 0.f;
        return std::clamp((x - sliderX() - 3.f) / usableTrack, 0.f, 1.f);
    }

    static double sliderValue(float fraction, double minimum, double maximum, double step) {
        double value = minimum + (maximum - minimum) * static_cast<double>(std::clamp(fraction, 0.f, 1.f));
        if (step > 0.0) {
            value = minimum + std::round((value - minimum) / step) * step;
        }
        return std::clamp(value, minimum, maximum);
    }

    static float sliderPosition(double value, double minimum, double maximum) {
        if (!(maximum > minimum) || !std::isfinite(value)) return 0.f;
        return static_cast<float>(std::clamp((value - minimum) / (maximum - minimum), 0.0, 1.0));
    }

    [[nodiscard]] float descriptionHintY() const { return footerTop + 30.f; }

    [[nodiscard]] ScrollBar listBar() const {
        return rowScrollBar(rowsRight() - 3.f, rowsTop, static_cast<float>(visible) * rowHeight, count, visible, first);
    }

    [[nodiscard]] ScrollBar descriptionBar(int lineCount, int descFirst) const {
        return rowScrollBar(
            left + width - pad,
            footerTop + 3.f,
            static_cast<float>(descriptionLines) * descriptionLineHeight,
            lineCount,
            descriptionLines,
            descFirst,
            4.f
        );
    }

    [[nodiscard]] Hit hit(float x, float y, int navItems) const {
        auto h = hitZone(x, y, navItems);
        h.x    = x;
        h.y    = y;
        return h;
    }

    [[nodiscard]] Hit hitZone(float x, float y, int navItems) const {
        if (!usable() || !std::isfinite(x) || !std::isfinite(y)) return {};
        if (x < left || x >= left + width || y < top || y >= top + height) return {};
        if (y < top + headerHeight) {
            if (x >= closeX && x < closeX + closeWidth) return {Zone::Close};
            if (x >= searchX && x < searchX + searchWidth) return {Zone::Search};
            if (versionWidth > 0.f && x >= versionX && x < versionX + versionWidth) return {Zone::Version};
            return {};
        }
        if (y >= footerTop) return {Zone::Footer};
        if (x < tableLeft) {
            int const pinnedStart = std::max(0, navItems - pinnedItems);
            for (int k = 0; k < pinnedItems && pinnedStart + k < navItems; ++k) {
                float const itemTop = pinnedItemY(k);
                if (y >= itemTop && y < itemTop + navStep) return {Zone::Nav, pinnedStart + k};
            }
            int const idx = static_cast<int>(std::floor((y - navTop - 4.f) / navStep));
            return (idx >= 0 && idx < pinnedStart) ? Hit{Zone::Nav, idx} : Hit{};
        }
        if (y < rowsTop || onListScrollbar(x, y)) return {};
        int const offset = static_cast<int>((y - rowsTop) / rowHeight);
        int const row    = first + offset;
        if (offset >= visible || row >= count) return {};
        Column const col = x >= keyX ? Column::Key : (x >= stateX ? Column::State : Column::Name);
        return {Zone::Row, row, col};
    }
};

template <typename Measure>
std::string fitLabel(std::string_view text, float maxWidth, Measure&& measure) {
    if (text.empty() || maxWidth <= 0.f) return {};
    if (measure(text) <= maxWidth) return std::string(text);
    std::string_view const ell = "...";
    float const            ew  = measure(ell);
    if (ew >= maxWidth) return {};
    size_t keep = 0;
    size_t pos  = 0;
    while (pos < text.size()) {
        size_t const next = utf8::nextCodepoint(text, pos);
        std::string  cand = std::string(text.substr(0, next)) + "...";
        if (measure(cand) > maxWidth) break;
        keep = next;
        pos  = next;
    }
    return std::string(text.substr(0, keep)) + "...";
}

template <typename Measure>
std::vector<std::string> wrapFullText(std::string_view text, float maxWidth, Measure&& measure) {
    std::vector<std::string> out;
    if (text.empty() || maxWidth <= 8.f) return out;
    size_t lineStart = 0;
    while (lineStart <= text.size()) {
        size_t nl = text.find('\n', lineStart);
        std::string_view para =
            (nl == std::string_view::npos) ? text.substr(lineStart) : text.substr(lineStart, nl - lineStart);
        if (para.empty()) {
            out.emplace_back();
        } else {
            size_t pos = 0;
            while (pos < para.size()) {
                size_t bestEnd    = pos;
                size_t lastSpace  = std::string_view::npos;
                size_t scan       = pos;
                while (scan < para.size()) {
                    size_t const next = utf8::nextCodepoint(para, scan);
                    if (measure(para.substr(pos, next - pos)) > maxWidth) {
                        break;
                    }
                    bestEnd = next;
                    if (para[scan] == ' ') lastSpace = scan;
                    scan = next;
                }
                if (bestEnd == pos) {
                    bestEnd = utf8::nextCodepoint(para, pos);
                } else if (scan < para.size() && lastSpace != std::string_view::npos && lastSpace > pos) {
                    bestEnd = lastSpace + 1;
                }
                std::string chunk(para.substr(pos, bestEnd - pos));
                while (!chunk.empty() && chunk.back() == ' ') chunk.pop_back();
                out.push_back(std::move(chunk));
                pos = bestEnd;
                while (pos < para.size() && para[pos] == ' ') ++pos;
            }
        }
        if (nl == std::string_view::npos) break;
        lineStart = nl + 1;
    }
    return out;
}

inline std::string trimListToken(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return std::string(s.substr(start, end - start));
}

inline std::string formatListSummary(std::vector<std::string> const& items, size_t maxShown = 3) {
    if (items.empty()) return "空列表";
    std::string out;
    size_t const shown = std::min(items.size(), std::max<size_t>(1, maxShown));
    for (size_t i = 0; i < shown; ++i) {
        if (i > 0) out += ", ";
        out += items[i];
    }
    if (items.size() > shown) {
        out += " ... 等 " + std::to_string(items.size()) + " 项";
    }
    return out;
}

} // namespace tacz::model::settings_ui
