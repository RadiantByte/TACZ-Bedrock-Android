#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gun/ConfigListMatcher.h"
#include "gun/UnloadKey.h"
#include "gun/WorkbenchCraft.h"

namespace tacz::gun::interact {

struct InteractConfig {
    bool                     enabled        = true;
    unload::KeyBinding       key{'O', 0};
    bool                     disableHudText = false;
    std::vector<std::string> whitelistBlocks;
    std::vector<std::string> blacklistBlocks;
    std::vector<std::string> whitelistEntities;
    std::vector<std::string> blacklistEntities;

    [[nodiscard]] std::string keyText() const { return enabled ? key.text() : "Disabled"; }
};

inline std::optional<unload::KeyBinding> parseInteractKey(std::string_view text) {
    return unload::parseKey(text);
}

inline std::string normalizeIdentifier(std::string_view id) {
    if (id.empty()) return {};
    std::string out;
    out.reserve(id.size() + 10);
    bool hasColon = false;
    for (char ch : id) {
        if (ch == ':') hasColon = true;
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (!hasColon) {
        out.insert(0, "minecraft:");
    }
    return out;
}

inline bool listContainsId(std::vector<std::string> const& list, std::string_view normalizedId) {
    for (auto const& entry : list) {
        if (normalizeIdentifier(entry) == normalizedId) return true;
    }
    return false;
}

inline std::vector<std::string> readStringArray(nlohmann::json const& obj, char const* field) {
    std::vector<std::string> out;
    if (!obj.is_object()) return out;
    auto it = obj.find(field);
    if (it == obj.end() || !it->is_array()) return out;
    for (auto const& item : *it) {
        if (item.is_string()) {
            auto const& s = item.get_ref<std::string const&>();
            if (!s.empty()) out.push_back(s);
        }
    }
    return out;
}

inline InteractConfig loadInteractConfig(nlohmann::json const& config) {
    InteractConfig out;
    if (config.is_object()) {
        if (auto it = config.find("interactKey"); it != config.end() && it->is_string()) {
            auto const& s = it->get_ref<std::string const&>();
            if (s == "Disabled") {
                out.enabled = false;
                out.key     = {'O', 0};
            } else if (auto parsed = parseInteractKey(s)) {
                out.enabled = true;
                out.key     = *parsed;
            }
        }
        if (auto it = config.find("disableInteractHudText"); it != config.end() && it->is_boolean()) {
            out.disableHudText = it->get<bool>();
        }
        out.whitelistBlocks   = readStringArray(config, "interactKeyWhitelistBlocks");
        out.blacklistBlocks   = readStringArray(config, "interactKeyBlacklistBlocks");
        out.whitelistEntities = readStringArray(config, "interactKeyWhitelistEntities");
        out.blacklistEntities = readStringArray(config, "interactKeyBlacklistEntities");
    }
    return out;
}

inline void saveInteractConfig(nlohmann::json& config, InteractConfig const& cfg) {
    config["interactKey"]            = cfg.keyText();
    config["disableInteractHudText"] = cfg.disableHudText;
    if (!cfg.whitelistBlocks.empty()) config["interactKeyWhitelistBlocks"] = cfg.whitelistBlocks;
    if (!cfg.blacklistBlocks.empty()) config["interactKeyBlacklistBlocks"] = cfg.blacklistBlocks;
    if (!cfg.whitelistEntities.empty()) config["interactKeyWhitelistEntities"] = cfg.whitelistEntities;
    if (!cfg.blacklistEntities.empty()) config["interactKeyBlacklistEntities"] = cfg.blacklistEntities;
}

inline constexpr std::array<std::string_view, 41> DefaultInteractBlockIds = {
    "minecraft:barrel",
    "minecraft:beacon",
    "minecraft:bell",
    "minecraft:blast_furnace",
    "minecraft:lit_blast_furnace",
    "minecraft:brewing_stand",
    "minecraft:cartography_table",
    "minecraft:chest",
    "minecraft:crafting_table",
    "minecraft:enchanting_table",
    "minecraft:ender_chest",
    "minecraft:furnace",
    "minecraft:lit_furnace",
    "minecraft:grindstone",
    "minecraft:hopper",
    "minecraft:loom",
    "minecraft:smithing_table",
    "minecraft:smoker",
    "minecraft:lit_smoker",
    "minecraft:stonecutter_block",
    "minecraft:stonecutter",
    "minecraft:lever",
    "minecraft:trapped_chest",
    "minecraft:bed",
    "minecraft:anvil",
    "minecraft:frame",
    "minecraft:glow_frame",
    "minecraft:fence_gate",
    "minecraft:trapdoor",
    "minecraft:wooden_door",
    "tacz:gun_smith_table",
    "tacz:workbench_a",
    "tacz:workbench_b",
    "tacz:workbench_c",
    "tacz:statue",
    "tacz:gun_pegboard",
    "tacz:glow_gun_pegboard",
    "tacz:gun_display_case",
    "tacz:ammo_storage",
    "tacz:ammo_storage_gold",
    "tacz:ammo_storage_diamond",
};

enum class InteractTargetKind : uint8_t {
    None,
    Generic,
    Workbench,
    AmmoStorage,
    DisplayCase,
};

inline constexpr InteractTargetKind classifyInteractBlock(std::string_view normalizedId) {
    if (normalizedId.empty()) return InteractTargetKind::None;
    if (workbench::isWorkbenchBlockName(normalizedId)) return InteractTargetKind::Workbench;
    if (normalizedId == "tacz:ammo_storage" || normalizedId == "tacz:ammo_storage_gold"
        || normalizedId == "tacz:ammo_storage_diamond") {
        return InteractTargetKind::AmmoStorage;
    }
    if (normalizedId == "tacz:gun_display_case") return InteractTargetKind::DisplayCase;
    return InteractTargetKind::Generic;
}

inline bool isDefaultInteractBlockNormalized(std::string_view id) {
    for (auto entry : DefaultInteractBlockIds) {
        if (entry == id) return true;
    }
    if (!id.starts_with("minecraft:")) return false;
    auto const path = id.substr(std::string_view("minecraft:").size());
    if (path == "shulker_box" || path == "undyed_shulker_box" || path.ends_with("_shulker_box")) return true;
    if (path.ends_with("_button")) return true;
    if (path.ends_with("_fence_gate")) return true;
    if (path.ends_with("_sign")) return true;
    if (path.ends_with("_door") && path != "iron_door") return true;
    if (path.ends_with("_trapdoor") && path != "iron_trapdoor") return true;
    return false;
}

template <class TagCheckFn>
inline bool canInteractBlock(std::string_view rawBlockId, InteractConfig const& cfg, TagCheckFn const& hasNativeTag) {
    auto const id = normalizeIdentifier(rawBlockId);
    if (id.empty()) return false;
    if (configlist::matchesBlockList(id, hasNativeTag, cfg.blacklistBlocks)) return false;
    if (configlist::matchesBlockList(id, hasNativeTag, cfg.whitelistBlocks)) return true;
    return isDefaultInteractBlockNormalized(id);
}

inline bool canInteractBlock(std::string_view rawBlockId, InteractConfig const& cfg) {
    return canInteractBlock(rawBlockId, cfg, [](std::string_view) { return false; });
}

inline constexpr std::array<std::string_view, 13> DefaultInteractEntityIds = {
    "minecraft:camel",
    "minecraft:minecart",
    "minecraft:chest_minecart",
    "minecraft:item_frame",
    "minecraft:glow_item_frame",
    "minecraft:interaction",
    "minecraft:boat",
    "minecraft:chest_boat",
    "minecraft:mule",
    "minecraft:villager",
    "minecraft:villager_v2",
    "minecraft:wandering_trader",
    "minecraft:horse",
};

template <class TagCheckFn>
inline bool canInteractEntity(std::string_view rawEntityId, InteractConfig const& cfg, TagCheckFn const& hasFamilyOrTag) {
    auto const id = normalizeIdentifier(rawEntityId);
    if (id.empty()) return false;
    if (configlist::matchesEntityList(id, hasFamilyOrTag, cfg.blacklistEntities)) return false;
    if (configlist::matchesEntityList(id, hasFamilyOrTag, cfg.whitelistEntities)) return true;
    for (auto entry : DefaultInteractEntityIds) {
        if (entry == id) return true;
    }
    return false;
}

inline bool canInteractEntity(std::string_view rawEntityId, InteractConfig const& cfg) {
    return canInteractEntity(rawEntityId, cfg, [](std::string_view) { return false; });
}

inline std::string formatInteractPrompt(std::string_view pattern, std::string_view keyText) {
    std::string out(pattern);
    if (auto pos = out.find("%1$s"); pos != std::string::npos) {
        out.replace(pos, 4, keyText);
        return out;
    }
    if (auto pos = out.find("%s"); pos != std::string::npos) {
        out.replace(pos, 2, keyText);
    }
    return out;
}

} // namespace tacz::gun::interact
