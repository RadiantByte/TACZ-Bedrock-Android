#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "pack/GunPackLoader.h"
#include "pack/PackItems.h"

namespace tacz::pack {

struct CreativeCatalogItem {
    ItemIdentity   identity;
    nlohmann::json userData;
    int            sort     = 0;
    std::string    itemName;
    bool           isBlock  = false;
};

struct CreativeCatalogGroup {
    std::string                      name;     // Bedrock itemGroup.name.* identifier
    ItemKind                         kind;     // Gun / Attachment / Ammo (or Gun fallback for workbench block group)
    std::string                      category; // Gun/attachment type key, "other", "ammo", or "workbench"
    CreativeCatalogItem              icon;     // Preferred representative item, or items.front()
    std::vector<CreativeCatalogItem> items;    // Sorted, always non-empty
    bool                             isWorkbenchGroup = false;
};

struct CreativeCatalog {
    std::vector<CreativeCatalogGroup> groups;
    size_t                            gunCount        = 0;
    size_t                            attachmentCount = 0;
    size_t                            ammoCount       = 0;
    size_t                            workbenchCount  = 0;
};

struct CreativeGroupSpec {
    std::string_view typeKey;
    std::string_view groupName;
    std::string_view preferredIconNs;
    std::string_view preferredIconPath;
};

inline constexpr std::array<CreativeGroupSpec, 8> CreativeGunGroups{{
    {"pistol",  "itemGroup.name.tacz_pistol",  "tacz", "glock_17"},
    {"sniper",  "itemGroup.name.tacz_sniper",  "tacz", "ai_awp"},
    {"dmr",     "itemGroup.name.tacz_dmr",     "tacz", "mk14"},
    {"rifle",   "itemGroup.name.tacz_rifle",   "tacz", "ak47"},
    {"shotgun", "itemGroup.name.tacz_shotgun", "tacz", "db_short"},
    {"smg",     "itemGroup.name.tacz_smg",     "tacz", "hk_mp5a5"},
    {"rpg",     "itemGroup.name.tacz_rpg",     "tacz", "rpg7"},
    {"mg",      "itemGroup.name.tacz_mg",      "tacz", "m249"},
}};

inline constexpr CreativeGroupSpec CreativeGunFallbackGroup{
    "other", "itemGroup.name.tacz_gun_other", "", ""
};

inline constexpr std::array<CreativeGroupSpec, 6> CreativeAttachmentGroups{{
    {"scope",        "itemGroup.name.tacz_scope",        "tacz", "scope_acog_ta31"},
    {"muzzle",       "itemGroup.name.tacz_muzzle",       "tacz", "muzzle_compensator_trident"},
    {"stock",        "itemGroup.name.tacz_stock",        "tacz", "stock_militech_b5"},
    {"grip",         "itemGroup.name.tacz_grip",         "tacz", "grip_magpul_afg_2"},
    {"extended_mag", "itemGroup.name.tacz_extended_mag", "tacz", "extended_mag_3"},
    {"laser",        "itemGroup.name.tacz_laser",        "tacz", "laser_compact"},
}};

inline constexpr CreativeGroupSpec CreativeAttachmentFallbackGroup{
    "other", "itemGroup.name.tacz_attachment_other", "", ""
};

inline constexpr CreativeGroupSpec CreativeAmmoGroup{
    "ammo", "itemGroup.name.tacz_ammo", "tacz", "762x39"
};

inline constexpr CreativeGroupSpec CreativeWorkbenchGroup{
    "workbench", "itemGroup.name.tacz_workbench", "tacz", "gun_smith_table"
};

inline constexpr CreativeGroupSpec CreativeBlocksGroup{
    "blocks", "itemGroup.name.tacz_blocks", "tacz", "target"
};

namespace detail {

inline std::string creativeAsciiLower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c));
    }
    return out;
}

inline bool creativeItemLess(CreativeCatalogItem const& a, CreativeCatalogItem const& b) {
    bool const aTacz = (a.identity.id.ns == "tacz");
    bool const bTacz = (b.identity.id.ns == "tacz");
    if (aTacz != bTacz) return aTacz;
    if (a.identity.id.ns != b.identity.id.ns) return a.identity.id.ns < b.identity.id.ns;
    if (a.sort != b.sort) return a.sort < b.sort;
    return a.identity.id.path < b.identity.id.path;
}

inline void finalizeCreativeGroup(
    CreativeCatalog&                 catalog,
    CreativeGroupSpec const&         spec,
    ItemKind                         kind,
    std::vector<CreativeCatalogItem> items,
    bool                             isWorkbenchGroup = false
) {
    if (items.empty()) return;
    std::sort(items.begin(), items.end(), creativeItemLess);

    CreativeCatalogItem icon = items.front();
    if (!spec.preferredIconNs.empty() && !spec.preferredIconPath.empty()) {
        for (auto const& item : items) {
            if (item.identity.id.ns == spec.preferredIconNs && item.identity.id.path == spec.preferredIconPath) {
                icon = item;
                break;
            }
        }
    }

    if (isWorkbenchGroup) catalog.workbenchCount += items.size();
    else if (kind == ItemKind::Gun) catalog.gunCount += items.size();
    else if (kind == ItemKind::Attachment) catalog.attachmentCount += items.size();
    else catalog.ammoCount += items.size();

    catalog.groups.push_back(CreativeCatalogGroup{
        std::string(spec.groupName),
        kind,
        std::string(spec.typeKey),
        std::move(icon),
        std::move(items),
        isWorkbenchGroup,
    });
}

inline std::string workbenchCreativeBaseBlockName(BlockEntry const& entry) {
    std::string const id = entry.index.id.toString();
    if (id == "tacz:workbench_a" || id == "tacz:workbench_b" || id == "tacz:workbench_c") {
        return id;
    }
    return "tacz:gun_smith_table";
}

} // namespace detail

inline CreativeCatalog buildCreativeCatalog(GunPackRegistry const& packs) {
    CreativeCatalog catalog;

    std::array<std::vector<CreativeCatalogItem>, CreativeGunGroups.size()> gunBuckets;
    std::vector<CreativeCatalogItem>                                       gunFallback;
    for (auto const& [id, entry] : packs.guns()) {
        ItemIdentity const identity{ItemKind::Gun, id};
        CreativeCatalogItem item{identity, itemUserData(identity, &entry.data), entry.index.sort};
        auto const type = detail::creativeAsciiLower(entry.index.type);
        bool matched    = false;
        for (size_t i = 0; i < CreativeGunGroups.size(); ++i) {
            if (type == CreativeGunGroups[i].typeKey) {
                gunBuckets[i].push_back(std::move(item));
                matched = true;
                break;
            }
        }
        if (!matched) gunFallback.push_back(std::move(item));
    }

    for (size_t i = 0; i < CreativeGunGroups.size(); ++i) {
        detail::finalizeCreativeGroup(catalog, CreativeGunGroups[i], ItemKind::Gun, std::move(gunBuckets[i]));
    }
    detail::finalizeCreativeGroup(catalog, CreativeGunFallbackGroup, ItemKind::Gun, std::move(gunFallback));

    std::array<std::vector<CreativeCatalogItem>, CreativeAttachmentGroups.size()> attachmentBuckets;
    std::vector<CreativeCatalogItem>                                              attachmentFallback;
    for (auto const& [id, entry] : packs.attachments()) {
        if (entry.index.hidden) continue;
        ItemIdentity const identity{ItemKind::Attachment, id};
        CreativeCatalogItem item{identity, itemUserData(identity), entry.index.sort};
        auto const type = detail::creativeAsciiLower(entry.index.type);
        bool matched    = false;
        for (size_t i = 0; i < CreativeAttachmentGroups.size(); ++i) {
            if (type == CreativeAttachmentGroups[i].typeKey) {
                attachmentBuckets[i].push_back(std::move(item));
                matched = true;
                break;
            }
        }
        if (!matched) attachmentFallback.push_back(std::move(item));
    }

    for (size_t i = 0; i < CreativeAttachmentGroups.size(); ++i) {
        detail::finalizeCreativeGroup(
            catalog,
            CreativeAttachmentGroups[i],
            ItemKind::Attachment,
            std::move(attachmentBuckets[i])
        );
    }
    detail::finalizeCreativeGroup(
        catalog,
        CreativeAttachmentFallbackGroup,
        ItemKind::Attachment,
        std::move(attachmentFallback)
    );

    std::vector<CreativeCatalogItem> ammoItems;
    ammoItems.reserve(packs.ammos().size());
    for (auto const& [id, entry] : packs.ammos()) {
        ItemIdentity const identity{ItemKind::Ammo, id};
        ammoItems.push_back(CreativeCatalogItem{identity, itemUserData(identity), entry.index.sort});
    }
    detail::finalizeCreativeGroup(catalog, CreativeAmmoGroup, ItemKind::Ammo, std::move(ammoItems));

    std::vector<CreativeCatalogItem> workbenchItems;
    workbenchItems.reserve(packs.blocks().size());
    for (auto const& [id, entry] : packs.blocks()) {
        ItemIdentity const identity{ItemKind::Gun, id};
        workbenchItems.push_back(CreativeCatalogItem{
            identity,
            nlohmann::json{{"BlockId", id.toString()}},
            entry.index.sort,
            detail::workbenchCreativeBaseBlockName(entry),
            true,
        });
    }
    detail::finalizeCreativeGroup(
        catalog,
        CreativeWorkbenchGroup,
        ItemKind::Gun,
        std::move(workbenchItems),
        true
    );

    return catalog;
}

inline std::vector<CreativeCatalogItem> builtinDecorationCreativeItems() {
    static constexpr std::array<std::string_view, 9> BlockPaths{{
        "target",
        "statue",
        "gun_pegboard",
        "glow_gun_pegboard",
        "ammo_storage",
        "ammo_storage_gold",
        "ammo_storage_diamond",
        "gun_display_case",
        "target_minecart",
    }};
    std::vector<CreativeCatalogItem> items;
    items.reserve(BlockPaths.size());
    for (size_t i = 0; i < BlockPaths.size(); ++i) {
        std::string path(BlockPaths[i]);
        std::string fullName = "tacz:" + path;
        items.push_back(CreativeCatalogItem{
            ItemIdentity{ItemKind::Gun, ResourceId{"tacz", std::move(path)}},
            nlohmann::json::object(),
            1000 + static_cast<int>(i),
            std::move(fullName),
            true,
        });
    }
    return items;
}

inline std::vector<CreativeCatalogItem> builtinAmmoBoxCreativeItems() {
    struct VariantSpec {
        std::string_view path;
        int              sort;
        nlohmann::json   userData;
    };
    static std::array<VariantSpec, 5> const Variants{{
        {"ammo_box_iron", -100, nlohmann::json{{"Level", 0}}},
        {"ammo_box_gold", -99, nlohmann::json{{"Level", 1}}},
        {"ammo_box_diamond", -98, nlohmann::json{{"Level", 2}}},
        {"ammo_box_creative", -97, nlohmann::json{{"Level", 0}, {"Creative", true}}},
        {"ammo_box_all_type_creative", -96, nlohmann::json{{"Level", 0}, {"AllTypeCreative", true}}},
    }};
    std::vector<CreativeCatalogItem> items;
    items.reserve(Variants.size());
    for (auto const& v : Variants) {
        items.push_back(CreativeCatalogItem{
            ItemIdentity{ItemKind::Ammo, ResourceId{"tacz", std::string(v.path)}},
            v.userData,
            v.sort,
            "tacz:ammo_box",
            true,
        });
    }
    return items;
}

} // namespace tacz::pack
