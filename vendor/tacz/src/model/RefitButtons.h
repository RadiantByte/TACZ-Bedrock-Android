#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <vector>
#include "gun/AttachmentVariants.h"
#include "gun/LaserColor.h"
#include "model/RefitScreenModel.h"

// Game-independent logic of the refit screen's variant, slot adapter and laser colour controls
// (Java GunRefitScreen.addVariantButtons / addSlotAdapterButtons and HSVSliderGroup): button columns,
// labels, hit testing, the two slider tracks, drag mapping and the pending laser colour edits.
//
// Placement rules (GUI units, every length scaled by the screen layout's uniform scale k):
//  - Adapter column: x = column - w - gap, y = list top (Java: width-30-78-4, 50). `column` is the first slot's x.
//  - Variant column: y = 42. x = adapter x - w - gap when the gun has adapters for the slot type (shown or not),
//    else the selected slot's right edge - w (Java: startX+18-78). The right edge never passes `column`, so the
//    first slot's column ends where the attachment list begins instead of covering it (Java lets them overlap).
//  - Sliders: 120x16, hue on top, saturation 2 below, bottom block at height-64, right edge width-20. When that
//    block would cover the attachment list (short window) the right edge moves to `column`.
//  - A column whose left edge would be off the window is skipped. Rows that would end below the window or touch
//    the sliders are dropped from the end of the column. Sliders are skipped when they do not fit in the window.
//  - What is drawn on top takes the click: buttons and sliders are tested before the slots and entries.
namespace tacz::model::refitbuttons {

namespace gr = tacz::gun::refit;
namespace laser = tacz::gun::laser;
using refit::Rect;

inline constexpr float ButtonW = 78, ButtonH = 12, ButtonPitch = 13, ColumnGap = 4, VariantTop = 42;
inline constexpr float SliderW = 120, SliderH = 16, SliderGap = 2, SliderRightMargin = 20, SliderBottomMargin = 64;
inline constexpr int GunTarget = refit::SlotCount; // laser target of the gun itself, equal to the protocol's LaserGunTarget
static_assert(GunTarget == gr::LaserGunTarget);

enum class Target { Variant, Adapter };
enum class Slider { None, Hue, Saturation };

// One choice of a column. `label` carries the "> " marker, `tooltipKey` is a lang key (empty = none).
struct Choice {
    std::string id, label, tooltipKey; // id empty = Standard / None
    bool selected = false, enabled = true;
};
struct Group { std::vector<Choice> choices; }; // choices[0] = Standard / None; empty = no column

inline std::string marked(bool selected, std::string const& name) { return selected ? "> " + name : name; }

inline Group variantGroup(gr::VariantList const& list, std::string const& standard) {
    Group g;
    if (list.choices.empty()) return g;
    g.choices.push_back({"", marked(list.standardSelected, standard), "", list.standardSelected, true});
    for (auto const& c : list.choices) g.choices.push_back({c.id, marked(c.selected, c.name), c.tooltipKey, c.selected, true});
    return g;
}

// A disabled button shows the reason instead of the pack's tooltip.
inline Group adapterGroup(gr::AdapterList const& list, std::string const& none) {
    Group g;
    if (list.choices.empty()) return g;
    auto reason = [](bool enabled, std::string const& key) { return enabled ? std::string() : key.empty() ? std::string(gr::AdapterRequiresUnloadKey) : key; };
    g.choices.push_back({"", marked(list.noneSelected, none), reason(list.noneEnabled, list.noneDisabledReasonKey), list.noneSelected, list.noneEnabled});
    for (auto const& c : list.choices)
        g.choices.push_back({c.id, marked(c.selected, c.name), c.enabled ? c.tooltipKey : reason(false, c.disabledReasonKey), c.selected, c.enabled});
    return g;
}

struct Inputs {
    int slot = -1;            // selected slot (refit slot index) or -1
    bool hasAdapters = false; // adapters exist for (gun, slot type): moves the variant column even when the adapter column is hidden
    Group variants, adapters;
    bool sliders = false;     // an editable laser colour is on screen
};

struct Button {
    Target target = Target::Variant;
    int choice = 0; // index into the group
    Rect rect;
    std::string id, label, tooltipKey;
    bool selected = false, enabled = true;
};

struct Panel {
    int slot = -1; // the selected slot the buttons act on
    std::vector<Button> buttons;
    bool slidersShown = false;
    Rect hue, saturation;
};

inline bool intersects(Rect a, Rect b) { return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom(); }

inline Panel build(refit::Layout const& l, float width, float height, Inputs const& in) {
    Panel p;
    float const k = l.scale;
    if (!(k > 0)) return p;
    using refit::detail::snap;
    p.slot = in.slot;
    float const column = l.slots[0].x;
    Rect block; // both sliders; buttons never run into it
    if (in.sliders) {
        float const sw = snap(SliderW * k), sh = snap(SliderH * k), sg = snap(SliderGap * k);
        float const y = height - snap(SliderBottomMargin * k);
        float right = width - snap(SliderRightMargin * k);
        // Java lets the sliders cover the attachment list on a short window; keep them left of it instead.
        Rect const list{column, l.pageUp.y, l.entries[0].w, l.pageDown.bottom() - l.pageUp.y};
        if (intersects(Rect{right - sw, y, sw, sh * 2 + sg}, list)) right = std::min(right, column);
        Rect hue{right - sw, y, sw, sh}, saturation{right - sw, y + sh + sg, sw, sh};
        if (sw >= 1 && sh >= 1 && hue.x >= 0 && y >= 0 && saturation.bottom() <= height) {
            p.slidersShown = true; p.hue = hue; p.saturation = saturation;
            block = {hue.x, hue.y, sw, saturation.bottom() - hue.y};
        }
    }
    float const w = snap(ButtonW * k), pitch = snap(ButtonPitch * k), gap = snap(ColumnGap * k);
    float const h = std::max(1.f, std::min(snap(ButtonH * k), pitch - 1));
    auto place = [&](Target target, Group const& group, float x, float y) {
        if (x < 0) return;
        for (size_t i = 0; i < group.choices.size(); ++i) {
            Rect r{x, y + pitch * static_cast<float>(i), w, h};
            if (r.bottom() > height || (p.slidersShown && intersects(r, block))) break;
            auto const& c = group.choices[i];
            p.buttons.push_back({target, static_cast<int>(i), r, c.id, c.label, c.tooltipKey, c.selected, c.enabled});
        }
    };
    if (in.slot >= 0 && in.slot < refit::SlotCount && w >= 1 && pitch >= 1) {
        float const adapterX = column - w - gap;
        float const variantX = in.hasAdapters ? adapterX - w - gap : std::min(l.slots[static_cast<size_t>(in.slot)].right(), column) - w;
        place(Target::Variant, in.variants, variantX, snap(VariantTop * k));
        place(Target::Adapter, in.adapters, adapterX, l.entries[0].y);
    }
    return p;
}

enum class HitKind { None, Button, Hue, Saturation };
struct Hit {
    HitKind kind = HitKind::None;
    int button = -1; // index into Panel::buttons
};
inline Hit hit(Panel const& p, float x, float y) {
    for (size_t i = 0; i < p.buttons.size(); ++i)
        if (p.buttons[i].rect.contains(x, y)) return {HitKind::Button, static_cast<int>(i)};
    if (p.slidersShown) {
        if (p.hue.contains(x, y)) return {HitKind::Hue, -1};
        if (p.saturation.contains(x, y)) return {HitKind::Saturation, -1};
    }
    return {};
}

// Slider geometry: the thumb is 2*pad wide and its centre travels between pad and width-pad.
inline float sliderPad(Rect track) { return std::max(1.f, std::floor(track.h / 8)); }
// Value of a pointer x, clamped to 0..1 and snapped to the 0.01 step of Java's ForgeSlider.
inline double valueAt(Rect track, float x) {
    float const span = track.w - 2 * sliderPad(track);
    if (!(span > 0)) return 0;
    return laser::sliderValue((x - track.x - sliderPad(track)) / span);
}
inline Rect thumbRect(Rect track, double value) {
    float const pad = sliderPad(track), span = std::max(0.f, track.w - 2 * pad);
    float const centre = track.x + pad + static_cast<float>(laser::sliderValue(value)) * span;
    return {centre - pad, track.y, 2 * pad, track.h};
}
// Colour (0xFFRRGGBB) of the track at fraction t: the full hue range, or white to the current hue.
inline int trackColor(Slider which, double hue, double t) {
    t = std::clamp(t, 0.0, 1.0);
    return which == Slider::Hue ? laser::hsbToRgb(static_cast<float>(t), 1.f, 1.f)
                                : laser::hsbToRgb(static_cast<float>(hue), static_cast<float>(t), 1.f);
}

// A press on a slider starts a drag; the value follows the pointer until the button is released.
struct Drag {
    Slider active = Slider::None;
    bool begin(Panel const& p, float x, float y) {
        auto h = hit(p, x, y);
        active = h.kind == HitKind::Hue ? Slider::Hue : h.kind == HitKind::Saturation ? Slider::Saturation : Slider::None;
        return active != Slider::None;
    }
    std::optional<double> value(Panel const& p, float x) const {
        if (active == Slider::None || !p.slidersShown) return std::nullopt;
        return valueAt(active == Slider::Hue ? p.hue : p.saturation, x);
    }
    void end() { active = Slider::None; }
};

struct Upload {
    int target = -1; // slot index, or GunTarget
    double hue = 0, saturation = 0;
};

// Slider positions being edited, per target. An entry belongs to the id installed there (or the gun id) and is
// dropped when that changes. Edits are uploaded once: when another target is shown, or when the screen closes.
class LaserEditor {
public:
    struct Entry {
        int target = -1;
        std::string owner;
        double hue = 0, saturation = 0;
        bool dirty = false;
        int seen = 0; // stored colour (24 bit) last read from the item
        bool awaitingItemColor = false; // keep previewing an uploaded edit while the item still has the old colour
    };

    // Positions to show for `target`. A new entry starts from the stored colour. A clean entry follows the item
    // when its stored colour changes (unless the new colour is what these positions already encode).
    Entry show(int target, std::string const& owner, int storedColor, laser::Hsb start) {
        int const seen = laser::rgb(storedColor);
        auto* e = find(target);
        if (e && e->owner != owner) { drop(target); e = nullptr; }
        if (!e) {
            entries_.push_back({target, owner, laser::sliderValue(start.hue), laser::sliderValue(start.saturation), false, seen});
            return entries_.back();
        }
        if (!e->dirty && e->seen != seen) {
            e->seen = seen;
            e->awaitingItemColor = false;
            if (laser::rgb(laser::encode(e->hue, e->saturation)) != seen) {
                e->hue = laser::sliderValue(start.hue);
                e->saturation = laser::sliderValue(start.saturation);
            }
        }
        return *e;
    }
    std::optional<Entry> get(int target) const {
        for (auto const& e : entries_) if (e.target == target) return e;
        return std::nullopt;
    }
    void set(int target, Slider which, double value) {
        auto* e = find(target);
        if (!e || which == Slider::None) return;
        double& slot = which == Slider::Hue ? e->hue : e->saturation;
        value = laser::sliderValue(value);
        if (value == slot) return;
        slot = value;
        e->dirty = true;
    }
    // owners[i]: id installed in slot i ("" when empty), owners[GunTarget]: the gun id.
    void reconcile(std::array<std::string, refit::SlotCount + 1> const& owners) {
        std::erase_if(entries_, [&](Entry const& e) {
            return e.target < 0 || e.target > GunTarget || e.owner != owners[static_cast<size_t>(e.target)];
        });
    }
    // Dirty entries of every target except `keep` (-1 = all); they become clean.
    std::vector<Upload> takeDirty(int keep) {
        std::vector<Upload> out;
        for (auto& e : entries_) {
            if (!e.dirty || e.target == keep) continue;
            e.dirty = false;
            e.awaitingItemColor = laser::rgb(laser::encode(e.hue, e.saturation)) != e.seen;
            out.push_back({e.target, e.hue, e.saturation});
        }
        return out;
    }
    bool anyDirty() const { return std::any_of(entries_.begin(), entries_.end(), [](Entry const& e) { return e.dirty; }); }
    void clear() { entries_.clear(); }

private:
    Entry* find(int target) {
        for (auto& e : entries_) if (e.target == target) return &e;
        return nullptr;
    }
    void drop(int target) { std::erase_if(entries_, [&](Entry const& e) { return e.target == target; }); }
    std::vector<Entry> entries_;
};

} // namespace tacz::model::refitbuttons
