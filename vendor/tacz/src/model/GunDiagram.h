#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>
#include "model/RefitScreenModel.h"

// Game-independent half of the refit screen's gun property diagram (Java GunPropertyDiagrams,
// FlatColorButton and the S / hide buttons of GunRefitScreen): geometry in GUI units, hit testing,
// bar lengths and the Java String.format rules the value texts depend on. All Java coordinates below
// are absolute (the panel sits at 11,11); a window too small for them shrinks every length by one factor.
namespace tacz::model::gundiagram {

using refit::Rect;

enum class Tint { Normal, Green, Red };

inline constexpr float PanelX = 11, PanelY = 11, PanelW = 288;
inline constexpr float FireX = 14, FireY = 14, FireSize = 12;
inline constexpr float ShowH = 16, HideH = 12;
inline constexpr int NameX = 16, FireTextX = 28, BarX = 94, ValueX = 221, BarW = 120;
inline constexpr int LineY0 = 16, LineStep = 10, BarTop = 2, BarBottom = 6;
inline constexpr int FixedLines = 3;     // fire mode, ammo capacity, sprint time
inline constexpr int ModifierLines = 16; // sum of getDiagramsDataSize() over AttachmentPropertyManager.getModifiers()
inline constexpr int Lines = FixedLines + ModifierLines;
inline constexpr int HideY = 49 + 10 * ModifierLines; // getHidePropertyButtonYOffset()
inline constexpr float MinScale = .5f;                // below this the panel would be unreadable: nothing is drawn
inline constexpr bool DefaultHidden = true;           // Java GunRefitScreen.HIDE_GUN_PROPERTY_DIAGRAMS

struct Layout {
    bool visible = false, hidden = true;
    float scale = 0;
    Rect panel, fireButton, toggleButton; // panel and fireButton are empty while hidden; toggleButton is the show or hide button
    float snap(float javaValue) const { return std::floor(javaValue * scale + 1e-3f); }
};

inline Layout layout(float width, float height, float rightLimit, bool hidden) {
    Layout l;
    l.hidden = hidden;
    float limit = std::min(width, rightLimit);
    float k = std::min({1.f, limit / (PanelX + PanelW), height / (HideY + HideH)});
    if (!(k >= MinScale)) return l;
    l.visible = true;
    l.scale = k;
    auto box = [&](float x, float y, float w, float h) {
        return Rect{l.snap(x), l.snap(y), l.snap(x + w) - l.snap(x), l.snap(y + h) - l.snap(y)};
    };
    if (hidden) {
        l.toggleButton = box(PanelX, PanelY, PanelW, ShowH);
        return l;
    }
    l.panel = box(PanelX, PanelY, PanelW, HideY - PanelY);
    l.fireButton = box(FireX, FireY, FireSize, FireSize);
    l.toggleButton = box(PanelX, HideY, PanelW, HideH);
    return l;
}

// line 0 = fire mode, 1 = ammo capacity, 2 = sprint time, then one line per modifier data entry.
inline float textY(Layout const& l, int line) { return l.snap(static_cast<float>(LineY0 + LineStep * line)); }
inline float nameX(Layout const& l) { return l.snap(NameX); }
inline float fireTextX(Layout const& l) { return l.snap(FireTextX); }
inline float valueX(Layout const& l) { return l.snap(ValueX); }

// Bar columns from..to in 0..BarW of a line's 4 unit tall strip.
inline Rect barRect(Layout const& l, int line, int from, int to) {
    if (from > to) std::swap(from, to);
    float top = static_cast<float>(LineY0 + LineStep * line + BarTop), bottom = static_cast<float>(LineY0 + LineStep * line + BarBottom);
    float x0 = l.snap(static_cast<float>(BarX + std::clamp(from, 0, BarW))), x1 = l.snap(static_cast<float>(BarX + std::clamp(to, 0, BarW)));
    return {x0, l.snap(top), std::max(0.f, x1 - x0), std::max(0.f, l.snap(bottom) - l.snap(top))};
}

// AbstractWidget.renderScrollingString: (minY + maxY - 9) / 2 + 1 for a Java button of this height.
inline float buttonTextY(Layout const& l, Rect const& button) {
    float javaHeight = l.scale > 0 ? std::round(button.h / l.scale) : 0;
    return button.y + l.snap((std::floor((javaHeight - 9) / 2) + 1));
}

// FlatColorButton hover frame: left, top, right and bottom 1 unit lines.
inline std::array<Rect, 4> borderRects(Rect const& r) {
    return {Rect{r.x, r.y + 1, 1, std::max(0.f, r.h - 2)}, Rect{r.x, r.y, r.w, 1},
        Rect{r.x + r.w - 1, r.y + 1, 1, std::max(0.f, r.h - 2)}, Rect{r.x, r.y + r.h - 1, r.w, 1}};
}

enum class Target { None, FireSelect, Toggle };

inline Target hit(Layout const& l, float x, float y) {
    if (!l.visible) return Target::None;
    if (!l.hidden && l.fireButton.contains(x, y)) return Target::FireSelect;
    if (l.toggleButton.contains(x, y)) return Target::Toggle;
    return Target::None;
}

// ---- Java number handling -------------------------------------------------------------------------------

// (int) cast: toward zero, NaN is 0, out of range saturates.
inline int javaInt(double v) {
    if (std::isnan(v)) return 0;
    if (v >= 2147483647.0) return INT_MAX;
    if (v <= -2147483648.0) return INT_MIN;
    return static_cast<int>(v);
}

// Math.round: ties go up, so -2.5 -> -2 (std::round would give -3).
inline int javaRound(double v) {
    if (std::isnan(v)) return 0;
    double floor = std::floor(v);
    return javaInt(floor + (v - floor >= .5 ? 1 : 0));
}

// String.format("%.<decimals>f"): the shortest round-trip digits of the double, rounded half up.
// 2.675 gives 2.68 and 1.005 gives 1.01 here, where printf would give 2.67 and 1.00.
inline std::string fixed(double value, int decimals) {
    if (std::isnan(value)) return "NaN";
    bool negative = std::signbit(value);
    if (std::isinf(value)) return negative ? "-Infinity" : "Infinity";
    char buffer[64];
    std::string text(buffer, std::to_chars(buffer, buffer + sizeof buffer, std::fabs(value), std::chars_format::scientific).ptr);
    auto e = text.find('e');
    int pointAt = std::stoi(text.substr(e + 1)) + 1; // digits before the decimal point
    std::string digits;
    for (char c : text.substr(0, e)) if (c != '.') digits += c;
    std::string whole, fraction;
    if (pointAt > 0) {
        if (digits.size() < static_cast<size_t>(pointAt)) digits.append(static_cast<size_t>(pointAt) - digits.size(), '0');
        whole = digits.substr(0, static_cast<size_t>(pointAt));
        fraction = digits.substr(static_cast<size_t>(pointAt));
    } else {
        whole = "0";
        fraction = std::string(static_cast<size_t>(-pointAt), '0') + digits;
    }
    size_t places = static_cast<size_t>(std::max(decimals, 0));
    bool up = fraction.size() > places && fraction[places] >= '5';
    fraction.resize(places, '0');
    std::string number = whole + fraction;
    if (up) {
        size_t i = number.size();
        while (i > 0 && number[i - 1] == '9') number[--i] = '0';
        if (i == 0) number.insert(number.begin(), '1');
        else ++number[i - 1];
    }
    std::string out = negative ? "-" : "";
    out += number.substr(0, number.size() - places);
    if (places > 0) out += "." + number.substr(number.size() - places);
    return out;
}

// Minecraft colour codes inside a value text: only the two Java uses (a = green, c = red), r or anything else resets.
inline constexpr char GreenCode[] = "\xC2\xA7" "a";
inline constexpr char RedCode[] = "\xC2\xA7" "c";

struct Piece {
    std::string text;
    Tint tint = Tint::Normal;
    bool operator==(Piece const&) const = default;
};

inline std::vector<Piece> pieces(std::string_view value) {
    constexpr std::string_view Code = "\xC2\xA7";
    std::vector<Piece> out;
    Tint tint = Tint::Normal;
    std::string run;
    auto flush = [&] {
        if (!run.empty()) out.push_back({std::move(run), tint});
        run.clear();
    };
    for (size_t i = 0; i < value.size();) {
        if (value.compare(i, 2, Code) == 0 && i + 2 < value.size()) {
            flush();
            char c = value[i + 2];
            tint = c == 'a' ? Tint::Green : c == 'c' ? Tint::Red : Tint::Normal;
            i += 3;
            continue;
        }
        run.push_back(value[i++]);
    }
    flush();
    return out;
}

// ---- Bars and rows --------------------------------------------------------------------------------------

// Columns in 0..BarW: white 0..base, then the coloured modifier part from..to (empty when from == to).
struct Bar {
    int base = 0, from = 0, to = 0;
    Tint tint = Tint::Normal;
    bool operator==(Bar const&) const = default;
};

// IAttachmentModifier.DiagramsData with the three texts Java prepares.
struct Data {
    double defaultPercent = 0, modifierPercent = 0, modifier = 0;
    std::string titleKey, positively, negatively, plain;
    bool positivelyBetter = true;
};

struct Row {
    std::string titleKey;
    Bar bar;
    std::string value; // Java string, colour codes included
};

// Java computes (int)(barStartX + 120 * percent) with the absolute start x, which is always 94 here.
inline int barLength(double percent) {
    percent = std::clamp(percent, 0., 1.);
    return std::clamp(javaInt(BarX + BarW * percent) - BarX, 0, BarW);
}

// The per-entry loop body of GunPropertyDiagrams.draw.
inline Row row(Data const& d) {
    Row r;
    r.titleKey = d.titleKey;
    int base = barLength(d.defaultPercent);
    int modifierLength = std::clamp(base + javaInt(BarW * d.modifierPercent), 0, BarW);
    r.bar.base = base;
    r.value = d.plain;
    if (d.modifier > 0) {
        r.bar.from = std::min(base, modifierLength); r.bar.to = std::max(base, modifierLength);
        r.bar.tint = d.positivelyBetter ? Tint::Green : Tint::Red;
        r.value = d.positively;
    } else if (d.modifier < 0) {
        r.bar.from = std::min(base, modifierLength); r.bar.to = std::max(base, modifierLength);
        r.bar.tint = d.positivelyBetter ? Tint::Red : Tint::Green;
        r.value = d.negatively;
    }
    return r;
}

// ---- The panel's lines ---------------------------------------------------------------------------------

enum class Mode { Auto, Semi, Burst, Unknown };

// Base value and the value with the installed attachments applied. Java keeps these as floats; so do we,
// because the printed digits and the sign of the difference depend on float rounding.
struct Stat {
    float base = 0, modified = 0;
};

// Everything the panel prints. The pack/gun side fills it (src/pack/GunDiagramInputs.h), this side only formats.
struct Inputs {
    Mode mode = Mode::Unknown;
    bool inventoryAmmo = false;
    int ammoAmount = 0;    // pack magazine size, plus the chambered round for closed-bolt guns
    int maxAmmoCount = 0;  // magazine size with the installed extended mag, plus the chambered round
    float sprintTime = 0;
    float globalBulletSpeed = 2.f; // AmmoConfig.GLOBAL_BULLET_SPEED_MODIFIER
    Stat ads, ammoSpeed, armorIgnore, damage, effectiveRange, headShot;
    Stat hipfire, sneak, lie, aim; // raw inaccuracy values, aim is converted to a percentage below
    Stat knockback, pierce, pitch, yaw, rpm, weight;
};

struct Panel {
    std::string fireTitleKey = "gui.tacz.gun_refit.property_diagrams.fire_mode", fireModeKey;
    std::vector<Row> rows; // ammo capacity, sprint time, then the 16 modifier lines
};

inline constexpr char KeyPrefix[] = "gui.tacz.gun_refit.property_diagrams.";

inline std::string modeKey(Mode mode) {
    switch (mode) {
    case Mode::Auto: return std::string(KeyPrefix) + "auto";
    case Mode::Semi: return std::string(KeyPrefix) + "semi";
    case Mode::Burst: return std::string(KeyPrefix) + "burst";
    }
    return std::string(KeyPrefix) + "unknown";
}

inline std::string whole(long long v) { return std::to_string(v); }

// One DiagramsData the way every Java modifier builds it: "<value> <colour>(+<delta>)" when the value went up,
// "<value> <colour>(<delta>)" when it went down. The colour is green for an improvement and red otherwise.
inline Row modifierRow(char const* key, double percent, double modifierPercent, double modifier,
    std::string const& value, std::string const& delta, bool positivelyBetter) {
    Data d;
    d.defaultPercent = percent; d.modifierPercent = modifierPercent; d.modifier = modifier;
    d.titleKey = std::string(KeyPrefix) + key;
    d.positivelyBetter = positivelyBetter;
    d.plain = value;
    d.positively = value + " " + (positivelyBetter ? GreenCode : RedCode) + "(+" + delta + ")";
    d.negatively = value + " " + (positivelyBetter ? RedCode : GreenCode) + "(" + delta + ")";
    return row(d);
}

inline double clamp01(double v) { return std::clamp(v, 0., 1.); }

inline Panel panel(Inputs const& in) {
    Panel p;
    p.fireModeKey = modeKey(in.mode);
    auto& rows = p.rows;

    // Ammo capacity: white up to the pack size, green for what the extended mag adds.
    {
        Row r;
        r.titleKey = std::string(KeyPrefix) + "ammo_capacity";
        if (in.inventoryAmmo) {
            r.bar.base = BarW;
            r.value = "INV";
        } else {
            int base = javaInt(BarW * std::min(in.ammoAmount / 100.0, 1.));
            int add = std::max(in.maxAmmoCount - in.ammoAmount, 0);
            r.bar.base = base;
            if (add > 0) {
                r.bar.from = base;
                r.bar.to = std::min(base + javaInt(BarW * add / 100.0), static_cast<int>(BarW));
                r.bar.tint = Tint::Green;
                r.value = whole(in.ammoAmount) + " " + GreenCode + "(+" + whole(add) + ")";
            } else r.value = whole(in.ammoAmount);
        }
        rows.push_back(std::move(r));
    }
    // Sprint time.
    {
        Row r;
        r.titleKey = std::string(KeyPrefix) + "sprint_time";
        r.bar.base = barLength(in.sprintTime / 0.5);
        r.value = fixed(in.sprintTime, 2) + "s";
        rows.push_back(std::move(r));
    }

    auto delta = [](Stat s) { return static_cast<float>(s.modified - s.base); };
    auto f2 = [](double v) { return fixed(v, 2); };
    auto f1 = [](double v) { return fixed(v, 1); };

    { // ads
        float d = delta(in.ads);
        rows.push_back(modifierRow("ads", std::min(in.ads.base / 0.5, 1.), std::min(d / 0.5, 1.), d,
            f2(in.ads.modified) + "s", f2(d), false));
    }
    { // ammo_speed, shown in blocks per second after the global modifier
        float g = in.globalBulletSpeed;
        float base = in.ammoSpeed.base * g, modified = in.ammoSpeed.modified * g;
        float d = delta(in.ammoSpeed) * g, maxSpeed = 600.f * g;
        rows.push_back(modifierRow("ammo_speed", std::min(base / maxSpeed, 1.f), std::min(d / maxSpeed, 1.f), d,
            whole(javaRound(modified)) + "m/s", whole(javaRound(d)), true));
    }
    { // armor_ignore
        float d = delta(in.armorIgnore);
        rows.push_back(modifierRow("armor_ignore", clamp01(in.armorIgnore.base), clamp01(d), d,
            f1(in.armorIgnore.modified * 100) + "%", f1(d * 100) + "%", true));
    }
    { // damage
        float d = delta(in.damage);
        rows.push_back(modifierRow("damage", std::min(in.damage.base / 50., 1.), std::min(d / 50., 1.), d,
            f2(in.damage.modified), f2(d), true));
    }
    { // effective_range: both sides are capped at 1024 blocks
        float modified = std::min(in.effectiveRange.modified, 1024.f), base = std::min(in.effectiveRange.base, 1024.f);
        float d = modified - base;
        rows.push_back(modifierRow("effective_range", std::min(base / 100., 1.), std::min(d / 100., 1.), d,
            f1(modified) + "m", f1(d), true));
    }
    { // head_shot
        float d = delta(in.headShot);
        rows.push_back(modifierRow("head_shot", clamp01(in.headShot.base / 5.), clamp01(d / 5.), d,
            "x" + f2(in.headShot.modified), f2(d), true));
    }
    for (auto const& [key, stat] : {std::pair{"hipfire_inaccuracy", in.hipfire}, std::pair{"sneak_inaccuracy", in.sneak},
             std::pair{"lie_inaccuracy", in.lie}}) {
        float d = delta(stat);
        rows.push_back(modifierRow(key, std::min(stat.base / 10., 1.), std::min(d / 10., 1.), d,
            f2(stat.modified), f2(d), false));
    }
    { // aim_inaccuracy: shown as accuracy, so more is better
        float base = std::clamp(1.f - in.aim.base, 0.f, 1.f), modified = std::clamp(1.f - in.aim.modified, 0.f, 1.f);
        float d = modified - base;
        rows.push_back(modifierRow("aim_inaccuracy", clamp01(base), clamp01(d), d,
            f1(modified * 100) + "%", f1(d * 100) + "%", true));
    }
    { // knockback
        float d = delta(in.knockback);
        rows.push_back(modifierRow("knockback", clamp01(in.knockback.base), clamp01(d), d,
            f2(in.knockback.modified), f2(d), true));
    }
    { // pierce
        int base = static_cast<int>(in.pierce.base), modified = static_cast<int>(in.pierce.modified), d = modified - base;
        rows.push_back(modifierRow("pierce", std::min(base / 5., 1.), std::min(d / 5., 1.), d,
            whole(modified), whole(d), true));
    }
    for (auto const& [key, stat] : {std::pair{"pitch", in.pitch}, std::pair{"yaw", in.yaw}}) { // recoil
        double d = static_cast<double>(stat.modified) - stat.base;
        rows.push_back(modifierRow(key, std::min(stat.base / 5., 1.), std::min(d / 5., 1.), d,
            f2(stat.modified), f2(d), false));
    }
    { // rpm
        int base = static_cast<int>(in.rpm.base), modified = static_cast<int>(in.rpm.modified), d = modified - base;
        rows.push_back(modifierRow("rpm", std::min(base / 1200., 1.), std::min(d / 1200., 1.), d,
            whole(modified) + "rpm", whole(d), true));
    }
    { // weight
        float d = delta(in.weight);
        rows.push_back(modifierRow("weight", std::min(in.weight.base / 20., 1.), std::min(d / 20., 1.), d,
            f2(in.weight.modified) + "kg", f2(d), false));
    }
    return p;
}

} // namespace tacz::model::gundiagram
