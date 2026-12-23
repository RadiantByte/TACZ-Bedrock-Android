#pragma once

#include <string>
#include <vector>
#include "gun/AttachmentRules.h"
#include "gun/LaserColor.h"
#include "gun/RefitProtocol.h"
#include "pack/GunPackLoader.h"

// What the refit screen needs for variants, slot adapters and laser colour, as plain data.
// Everything is computed from the registry plus an NbtReader over the held gun stack's tag
// (nbt::readNbt on item.mUserData); nothing here touches the game. The server re-checks every
// request, so these lists only decide what the screen offers and how it labels it.
namespace tacz::gun::refit {

inline constexpr char const* AdapterRequiresUnloadKey = "gui.tacz.refit.adapter_requires_unload"; // Java lang key
inline constexpr char const* VariantDefaultKey = "gui.tacz.refit.variant_default";
inline constexpr char const* AdapterNoneKey = "gui.tacz.refit.adapter_none";

struct VariantChoice {
    std::string id, nameKey, name, tooltipKey; // name is localized; tooltipKey empty if the pack has none
    bool selected = false;
};
struct VariantList {
    std::vector<VariantChoice> choices; // sorted by sort; empty = hide the variant column
    bool standardSelected = true;       // no valid stored variant: "Standard" gets the "> " marker
};
struct AdapterChoice {
    std::string id, nameKey, name, tooltipKey;
    bool selected = false;
    bool enabled = true;                // false: the installed attachment would not be allowed (needs unloading first)
    std::string disabledReasonKey;      // AdapterRequiresUnloadKey when !enabled
};
struct AdapterList {
    std::vector<AdapterChoice> choices; // in the gun's tag order; empty = hide the adapter column
    bool noneSelected = true;
    bool noneEnabled = true;            // false: the gun's own list does not allow the installed attachment
    std::string noneDisabledReasonKey;
};
struct LaserState {
    bool available = false;  // the target exists and its display has an editable laser config
    int color = laser::FallbackColor; // stored colour, else the display default, else red (24 bit RGB for the sliders)
    laser::Hsb hsb;          // starting slider positions (hue, saturation) for `color`
};

// The type constant of a refit slot index (0..5), empty when out of range.
inline std::string slotType(int index) { return std::string(typeOf(index).value_or(std::string_view{})); }

// Variants offered for the attachment installed in `type`. `installedId` is the real installed attachment id.
// The stored variant counts as selected only while it still applies (Java getClientAttachmentVariantIndex).
inline VariantList listVariants(pack::GunPackRegistry const& packs, std::string const& installedId, std::string const& type,
                                NbtReader const& read, std::string const& locale) {
    VariantList list;
    auto attachment = pack::ResourceId::parse(installedId);
    if (!attachment) return list;
    auto stored = variant::stored(read, type);
    for (auto const* entry : packs.variantsFor(*attachment)) {
        VariantChoice choice;
        choice.id = entry->id.toString();
        choice.nameKey = entry->index.name;
        choice.name = entry->index.name.empty() ? choice.id : packs.localize(entry->index.name, locale);
        choice.tooltipKey = entry->index.tooltip.value_or("");
        choice.selected = stored && *stored == choice.id;
        list.standardSelected = list.standardSelected && !choice.selected;
        list.choices.push_back(std::move(choice));
    }
    return list;
}

// Adapters offered for slot `type` of this gun, with the state each button needs. `installedId` empty = slot is empty.
inline AdapterList listAdapters(pack::GunPackRegistry const& packs, pack::ResourceId const& gunId, std::string const& type,
                                std::string const& installedId, NbtReader const& read, std::string const& locale) {
    AdapterList list;
    auto offered = packs.slotAdaptersFor(gunId, type);
    if (offered.empty()) return list;
    std::vector<std::string> offeredIds;
    for (auto const* entry : offered) offeredIds.push_back(entry->id.toString());
    auto selected = adapter::selected(adapter::stored(read, type), offeredIds);
    list.noneSelected = !selected;
    if (!installedId.empty()) {
        list.noneEnabled = allowsDirectAttachment(gunId.toString(), installedId, packs.ruleTags());
        if (!list.noneEnabled) list.noneDisabledReasonKey = AdapterRequiresUnloadKey;
    }
    for (auto const* entry : offered) {
        AdapterChoice choice;
        choice.id = entry->id.toString();
        choice.nameKey = entry->index.name;
        choice.name = entry->index.name.empty() ? choice.id : packs.localize(entry->index.name, locale);
        choice.tooltipKey = entry->index.tooltip.value_or("");
        choice.selected = selected && *selected == choice.id;
        auto rule = packs.adapterRules().find(choice.id);
        if (!installedId.empty() && (rule == packs.adapterRules().end() || !adapter::allows(rule->second, installedId, packs.ruleTags()))) {
            choice.enabled = false;
            choice.disabledReasonKey = AdapterRequiresUnloadKey;
        }
        list.choices.push_back(std::move(choice));
    }
    return list;
}

// Laser colour of the gun itself (type empty) or of the attachment installed in `type`.
// `display` is that gun display or attachment display's raw JSON; pass null when the target is missing.
inline LaserState laserState(nlohmann::json const* display, NbtReader const& read, std::string const& type) {
    LaserState state;
    if (!display) return state;
    auto config = laser::configOf(*display);
    state.available = config && config->canEdit;
    state.color = laser::rgb(laser::resolve(laser::stored(read, type), config));
    state.hsb = laser::decode(state.color);
    return state;
}

// Request builders. `type` is the slot constant; empty laserTarget type = the gun's own colour.
// variantId / adapterId empty clear the choice. The caller supplies the next sequence number.
inline Request variantRequest(uint64_t sequence, int gunSlot, std::string const& gunId, std::string const& type, std::string const& variantId) {
    return setVariantRequest(sequence, gunSlot, gunId, typeIndex(type).value_or(-1), variantId);
}
inline Request adapterRequest(uint64_t sequence, int gunSlot, std::string const& gunId, std::string const& type, std::string const& adapterId) {
    return setAdapterRequest(sequence, gunSlot, gunId, typeIndex(type).value_or(-1), adapterId);
}
// hue and saturation are slider positions 0..1; the colour is laser::encode(hue, saturation).
inline Request laserColorRequest(uint64_t sequence, int gunSlot, std::string const& gunId, std::string const& type,
                                 double hue, double saturation) {
    return setLaserColorRequest(sequence, gunSlot, gunId, type.empty() ? LaserGunTarget : typeIndex(type).value_or(-1),
                                laser::encode(hue, saturation));
}

} // namespace tacz::gun::refit
