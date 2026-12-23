#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

// Game-independent logic of the self-drawn refit screen: Java GunRefitScreen geometry in GUI units,
// hit testing, sprite UVs, paging, the installable-attachment filter and ordering, and the open /
// auto-close decisions. The screen fills the plain structs from the game and draws the result.
namespace tacz::model::refit {

inline constexpr int SlotCount = 6;   // SCOPE..EXTENDED_MAG, the first six gun::AttachmentTypes (also Java's visual order)
inline constexpr int PerPage = 8;     // Java INVENTORY_ATTACHMENT_SLOT_COUNT
inline constexpr int PendingTimeoutMs = 3000;

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool operator==(Rect const&) const = default;
};

inline Rect inset(Rect r, float d) { return {r.x + d, r.y + d, std::max(0.f, r.w - 2 * d), std::max(0.f, r.h - 2 * d)}; }

// Java reference sizes (GunRefitScreen, RefitUnloadButton, RefitTurnPageButton).
inline constexpr float SlotSize = 18;
inline constexpr float SlotRowY = 10;
inline constexpr float SlotRowRight = 30;       // first slot x = width - 30
inline constexpr float ListTop = 50;            // INVENTORY_ATTACHMENT_START_Y
inline constexpr float UnloadSize = 8;
inline constexpr float PagerW = 18, PagerH = 8;
inline constexpr float ReferenceWidth = SlotRowRight + SlotSize * (SlotCount - 1);                       // row reaches x = 0
inline constexpr float ReferenceHeight = ListTop + SlotSize * PerPage + 2 + PagerH;                      // lower pager bottom

struct Layout {
    float scale = 0; // 1 on any window the Java layout fits; smaller windows shrink every length by this factor
    std::array<Rect, SlotCount> slots, unloadButtons; // an unload button exists per slot, only the selected one is live
    std::array<Rect, PerPage> entries;
    Rect pageUp, pageDown;
    Rect message; // bottom left, for the status line (centred)
};

namespace detail {
inline float clampf(float v, float lo, float hi) { return std::max(lo, std::min(v, hi)); }
inline float snap(float v) { return std::floor(v + 1e-3f); } // whole GUI units; the epsilon absorbs float noise at exact fits
}

// Top-right slot row (first slot at width-30, each next 18 further left), unload button under each slot,
// entry column from y=50, pagers above and below it. Shrinks uniformly instead of leaving the window.
inline Layout layout(float width, float height) {
    using detail::clampf;
    using detail::snap;
    width = std::max(0.f, width); height = std::max(0.f, height);
    float k = clampf(std::min(width / ReferenceWidth, height / ReferenceHeight), 0, 1);
    Layout l;
    l.scale = k;
    // One whole-unit step keeps the spacing exact; every length floors, so nothing grows past the Java layout.
    float step = snap(SlotSize * k), unload = snap(UnloadSize * k), pagerH = snap(PagerH * k);
    float column = std::max(snap(width - SlotRowRight * k), step * (SlotCount - 1));
    float top = snap(SlotRowY * k), listTop = snap(ListTop * k);
    for (int i = 0; i < SlotCount; ++i) {
        l.slots[i] = {column - step * i, top, step, step};
        l.unloadButtons[i] = {l.slots[i].x + snap(5 * k), top + step + snap(2 * k), unload, unload};
    }
    for (int i = 0; i < PerPage; ++i) l.entries[i] = {column, listTop + step * i, step, step};
    l.pageUp = {column, listTop - snap(10 * k), step, pagerH};
    l.pageDown = {column, listTop + step * PerPage + snap(2 * k), step, pagerH};
    float left = std::max(0.f, column - snap(4 * k));
    l.message = {0, std::max(0.f, snap(height - 56 * k)), left, snap(12 * k)};
    return l;
}

inline int pageCount(int total) { return std::max(1, (std::max(0, total) + PerPage - 1) / PerPage); }
inline int clampPage(int page, int total) { return std::clamp(page, 0, pageCount(total) - 1); }
inline int pageBegin(int page, int total) { return clampPage(page, total) * PerPage; }
inline int pageSize(int page, int total) {
    return std::clamp(std::max(0, total) - pageBegin(page, total), 0, PerPage);
}

enum class HitKind { None, Slot, Unload, Entry, PageUp, PageDown };
struct Hit {
    HitKind kind = HitKind::None;
    int index = -1; // slot, or entry on the current page
    bool operator==(Hit const&) const = default;
};
struct HitState {
    std::array<bool, SlotCount> allowed{}, installed{};
    int selected = -1;
    int page = 0, total = 0; // total = installable entries for the selected slot
};

// The slot under the point whether or not the gun allows it (Java still highlights and labels those).
inline int slotAt(Layout const& l, float x, float y) {
    for (int i = 0; i < SlotCount; ++i) if (l.slots[i].contains(x, y)) return i;
    return -1;
}

// Java GunRefitScreen opens at AttachmentType.NONE (-1) and resets to -1 when clicking the active slot or a disallowed slot.
inline int nextSlotSelection(int current, int clicked, bool clickedAllowed) {
    if (clicked < 0 || clicked >= SlotCount || !clickedAllowed) return -1;
    return current == clicked ? -1 : clicked;
}

inline Hit hit(Layout const& l, HitState const& s, float x, float y) {
    int sel = s.selected;
    if (sel >= 0 && sel < SlotCount && s.allowed[sel] && s.installed[sel] && l.unloadButtons[sel].contains(x, y)) return {HitKind::Unload, sel};
    for (int i = 0; i < SlotCount; ++i)
        if (s.allowed[i] && l.slots[i].contains(x, y)) return {HitKind::Slot, i};
    int page = clampPage(s.page, s.total), rows = pageSize(page, s.total);
    for (int i = 0; i < rows; ++i)
        if (l.entries[i].contains(x, y)) return {HitKind::Entry, i};
    if (pageCount(s.total) > 1) {
        if (page > 0 && l.pageUp.contains(x, y)) return {HitKind::PageUp, -1};
        if (page + 1 < pageCount(s.total) && l.pageDown.contains(x, y)) return {HitKind::PageDown, -1};
    }
    return {};
}

// Where the hovered slot's type name goes: centred under the button, lower when the unload button sits there.
struct Anchor { float x = 0, y = 0; };
inline Anchor labelAnchor(Layout const& l, int slot, bool selectedWithAttachment) {
    auto const& r = l.slots[static_cast<size_t>(std::clamp(slot, 0, SlotCount - 1))];
    return {r.x + r.w / 2, r.y + (selectedWithAttachment ? 30.f : 20.f) * l.scale};
}

// Dark box of the cursor tooltip: below and right of the pointer like the HUD tooltip, kept inside the window.
inline Rect tooltipBox(float pointerX, float pointerY, float textW, float textH, float width, float height) {
    constexpr float Pad = 4, OffsetX = 12, OffsetY = 8;
    float w = std::max(0.f, textW) + 2 * Pad, h = std::max(0.f, textH) + 2 * Pad;
    return {detail::clampf(pointerX + OffsetX, 0, std::max(0.f, width - w)), detail::clampf(pointerY + OffsetY, 0, std::max(0.f, height - h)), w, h};
}

// UV rectangles are normalised 0..1 (position and span), as MinecraftUIRenderContext::drawImage takes them.
struct Sprite {
    float u = 0, v = 0, du = 1, dv = 1;
    bool operator==(Sprite const&) const = default;
};

// refit_slot.png (18x18): hovered or selected = whole frame, otherwise the frame inset by one unit.
inline Sprite slotFrameSprite(bool full) { return full ? Sprite{0, 0, 1, 1} : Sprite{1.f / 18, 1.f / 18, 16.f / 18, 16.f / 18}; }
inline Rect slotFrameRect(Rect slot, bool full, float scale) { return full ? slot : inset(slot, scale); }
inline Rect slotItemRect(Rect slot, float scale) { return inset(slot, scale); }       // 16x16 item icon
inline Rect slotTypeIconRect(Rect slot, float scale) { return inset(slot, 2 * scale); } // 14x14 type icon

// refit_slot_icons.png: seven 32x32 cells (224x32). Java getSlotTextureXOffset:
// GRIP 0, LASER 1, MUZZLE 2, SCOPE 3, STOCK 4, EXTENDED_MAG 5, slot not allowed 6.
inline constexpr int IconCells = 7;
inline constexpr int IconNotAllowed = 6;
inline int iconCell(int slot, bool allowed) { // slot = gun::AttachmentTypes index
    constexpr std::array<int, SlotCount> cells{3, 2, 4, 0, 1, 5}; // SCOPE MUZZLE STOCK GRIP LASER EXTENDED_MAG
    if (!allowed || slot < 0 || slot >= SlotCount) return IconNotAllowed;
    return cells[static_cast<size_t>(slot)];
}
inline Sprite iconSprite(int cell) {
    cell = std::clamp(cell, 0, IconCells - 1);
    return {static_cast<float>(cell) / IconCells, 0, 1.f / IconCells, 1};
}

// refit_unload.png (160x80): two 80x80 states, hovered at u 0, normal at u 80.
inline Sprite unloadSprite(bool hovered) { return {hovered ? 0.f : 0.5f, 0, 0.5f, 1}; }

// refit_turn_page.png (180x160): up arrow at v 0, down arrow at v 80; hovered = whole 180x80 cell,
// otherwise inset by 10 texels on every side and drawn one unit smaller.
inline Sprite turnPageSprite(bool up, bool hovered) {
    float v = up ? 0.f : 80.f;
    return hovered ? Sprite{0, v / 160, 1, 80.f / 160} : Sprite{10.f / 180, (v + 10) / 160, 160.f / 180, 60.f / 160};
}
inline Rect turnPageRect(Rect button, bool hovered, float scale) { return hovered ? button : inset(button, scale); }

// One inventory stack as the screen reads it. `allowed` is gun::allowAttachment for the gun and the
// stack's attachment id; `type` is the gun::AttachmentTypes constant (e.g. "SCOPE") of that attachment.
struct InventoryEntry {
    int slot = -1;
    int count = 0;
    bool isAttachment = false;
    std::string type;
    bool allowed = false;
    int sort = 0;
    bool virtualOem = false;
    bool builtinOem = false;
    std::string id; // attachment resource id, e.g. "tacz:scope_acog_ta31"
    std::string name;
    std::string icon; // flat slot PNG asset path, empty when the attachment has none
};

inline bool installable(InventoryEntry const& e, std::string_view selectedType, int gunSlot) {
    if (!e.isAttachment || !e.allowed || e.type != selectedType) return false;
    return e.virtualOem || (e.count == 1 && e.slot >= 0 && e.slot != gunSlot);
}

// Ordered by builtin OEM first, then AttachmentIndexData::sort, then name; equal keys keep inventory order.
inline std::vector<InventoryEntry> installableList(std::vector<InventoryEntry> const& all, std::string_view selectedType, int gunSlot) {
    std::vector<InventoryEntry> out;
    for (auto const& e : all) if (installable(e, selectedType, gunSlot)) out.push_back(e);
    std::stable_sort(out.begin(), out.end(), [](InventoryEntry const& a, InventoryEntry const& b) {
        if (a.builtinOem != b.builtinOem) return a.builtinOem;
        return a.sort != b.sort ? a.sort < b.sort : a.name < b.name;
    });
    return out;
}

// Shortens `text` with "..." until measure(text) <= maxWidth. Cuts on UTF-8 code point boundaries.
template <class Measure>
std::string fitText(std::string text, float maxWidth, Measure measure) {
    if (measure(text) <= maxWidth) return text;
    constexpr std::string_view Ellipsis = "...";
    while (!text.empty()) {
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
        if (!text.empty()) text.pop_back();
        if (measure(text + std::string(Ellipsis)) <= maxWidth) return text + std::string(Ellipsis);
    }
    return measure(std::string(Ellipsis)) <= maxWidth ? std::string(Ellipsis) : std::string();
}

enum class OpenRefusal { None, NoPlayer, NotHud, Spectator, NoGun, Locked, Charging };
struct OpenInputs {
    bool player = false, hud = false, spectator = false, gun = false, locked = false, charging = false;
};
inline OpenRefusal openRefusal(OpenInputs const& in) {
    if (!in.player) return OpenRefusal::NoPlayer;
    if (!in.hud) return OpenRefusal::NotHud;
    if (in.spectator) return OpenRefusal::Spectator;
    if (!in.gun) return OpenRefusal::NoGun;
    if (in.locked) return OpenRefusal::Locked;
    if (in.charging) return OpenRefusal::Charging;
    return OpenRefusal::None;
}
inline char const* openRefusalName(OpenRefusal r) {
    switch (r) {
    case OpenRefusal::NoPlayer: return "no-player";
    case OpenRefusal::NotHud: return "not-hud";
    case OpenRefusal::Spectator: return "spectator";
    case OpenRefusal::NoGun: return "no-gun";
    case OpenRefusal::Locked: return "locked";
    case OpenRefusal::Charging: return "charging";
    default: return "none";
    }
}

enum class CloseReason { None, PlayerGone, Dead, SlotChanged, GunChanged };
struct CloseInputs {
    bool player = true, alive = true, gun = true;
    int openedSlot = -1, slot = -1;
    bool sameGun = true;
};
inline CloseReason closeReason(CloseInputs const& in) {
    if (!in.player) return CloseReason::PlayerGone;
    if (!in.alive) return CloseReason::Dead;
    if (in.slot != in.openedSlot) return CloseReason::SlotChanged;
    if (!in.gun || !in.sameGun) return CloseReason::GunChanged;
    return CloseReason::None;
}
inline char const* closeReasonName(CloseReason r) {
    switch (r) {
    case CloseReason::PlayerGone: return "player-gone";
    case CloseReason::Dead: return "dead";
    case CloseReason::SlotChanged: return "slot-changed";
    case CloseReason::GunChanged: return "gun-changed";
    default: return "none";
    }
}

} // namespace tacz::model::refit
