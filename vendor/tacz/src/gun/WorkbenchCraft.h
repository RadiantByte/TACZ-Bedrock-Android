#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "gun/AttachmentCommand.h"
#include "gun/AttachmentRules.h"
#include "gun/SlotAdapters.h"
#include "pack/GunPackLoader.h"
#include "pack/PackItems.h"
#include "pack/WorkbenchData.h"

namespace tacz::gun::workbench {

inline constexpr uint32_t ProtocolRevision      = 1;
inline constexpr size_t   MaxPacketStringLength = 512;
inline constexpr size_t   MaxPacketBytes        = 1024;
inline constexpr double   MaxInteractDistance   = 8.5;

// ---------------------------------------------------------------------------
// Block identity & 2-block-wide orientation helpers
// ---------------------------------------------------------------------------

enum class WorkbenchShape {
    TwoByOneHorizontal,
    OneByOne,
    OneByTwoVertical,
};

inline constexpr std::array<std::string_view, 4> WorkbenchBlockNames = {
    "tacz:gun_smith_table",
    "tacz:workbench_a",
    "tacz:workbench_b",
    "tacz:workbench_c",
};

constexpr bool isWorkbenchBlockName(std::string_view name) {
    return name == "tacz:gun_smith_table" || name == "tacz:workbench_a" || name == "tacz:workbench_b"
        || name == "tacz:workbench_c";
}

constexpr bool isGunSmithTableBlockName(std::string_view name) {
    return isWorkbenchBlockName(name);
}

constexpr WorkbenchShape workbenchShapeForBlockName(std::string_view name) {
    if (name == "tacz:workbench_a") return WorkbenchShape::OneByOne;
    if (name == "tacz:workbench_c") return WorkbenchShape::OneByTwoVertical;
    return WorkbenchShape::TwoByOneHorizontal;
}

inline pack::ResourceId defaultPackBlockIdForBlockName(std::string_view name) {
    if (name == "tacz:workbench_a") return pack::ResourceId{"tacz", "ammo_workbench"};
    if (name == "tacz:workbench_c") return pack::ResourceId{"tacz", "attachment_workbench"};
    return pack::ResourceId{"tacz", "gun_smith_table"};
}

inline std::string_view baseBlockNameForPackBlock(pack::BlockEntry const& entry) {
    std::string const id = entry.index.id.toString();
    if (id == "tacz:workbench_a") return "tacz:workbench_a";
    if (id == "tacz:workbench_b") return "tacz:workbench_b";
    if (id == "tacz:workbench_c") return "tacz:workbench_c";
    return "tacz:gun_smith_table";
}

struct GridOffset {
    int dx = 0;
    int dz = 0;
    constexpr bool operator==(GridOffset const&) const = default;
};

struct GridPos {
    int x = 0;
    int y = 0;
    int z = 0;
    constexpr bool operator==(GridPos const&) const = default;
};

constexpr GridPos offsetByFace(int x, int y, int z, uint8_t face) {
    switch (face) {
    case 0: return {x, y - 1, z};
    case 1: return {x, y + 1, z};
    case 2: return {x, y, z - 1};
    case 3: return {x, y, z + 1};
    case 4: return {x - 1, y, z};
    case 5: return {x + 1, y, z};
    default: return {x, y, z};
    }
}

constexpr GridPos workbenchFootPos(int clickedX, int clickedY, int clickedZ, uint8_t face, bool clickedReplaceable) {
    return clickedReplaceable ? GridPos{clickedX, clickedY, clickedZ}
                              : offsetByFace(clickedX, clickedY, clickedZ, face);
}

// Matches Java GunSmithTableBlockB (FOOT -> HEAD clockwise from player look direction)
// paired with Bedrock minecraft:placement_direction (y_rotation_offset: 180.0).
// cardinal_direction is the direction the table FRONT faces (toward the placer):
//   "north" (placer facing south) -> head at West  (-1,  0)
//   "east"  (placer facing west)  -> head at North ( 0, -1)
//   "south" (placer facing north) -> head at East  (+1,  0)
//   "west"  (placer facing east)  -> head at South ( 0, +1)
constexpr GridOffset footToHeadOffset(std::string_view cardinal) {
    if (cardinal == "north") return {-1, 0};
    if (cardinal == "east")  return {0, -1};
    if (cardinal == "south") return {1, 0};
    if (cardinal == "west")  return {0, 1};
    return {-1, 0};
}

inline std::string_view cardinalFromYaw(float yawDegrees) {
    float y = std::fmod(yawDegrees, 360.f);
    if (y < 0.f) y += 360.f;
    int const quad = static_cast<int>(std::floor((y + 45.f) / 90.f)) & 3;
    switch (quad) {
    case 0: return "north"; // looking south (+Z) -> table faces north (-Z)
    case 1: return "east";  // looking west  (-X) -> table faces east  (+X)
    case 2: return "south"; // looking north (-Z) -> table faces south (+Z)
    default: return "west"; // looking east  (+X) -> table faces west  (-X)
    }
}

// ---------------------------------------------------------------------------
// Java/Forge item & tag -> Bedrock item/tag mapping
// ---------------------------------------------------------------------------

inline std::string toLowerAscii(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline std::string normalizeItemId(std::string_view raw) {
    std::string lower = toLowerAscii(raw);
    if (!lower.empty() && lower.find(':') == std::string::npos) {
        return "minecraft:" + lower;
    }
    return lower;
}

inline std::string mapJavaItemToBedrock(std::string_view raw) {
    std::string id = normalizeItemId(raw);
    static std::map<std::string, std::string, std::less<>> const remaps = {
        {"minecraft:nether_quartz", "minecraft:quartz"},
        {"minecraft:terracotta", "minecraft:hardened_clay"},
        {"minecraft:bricks", "minecraft:brick_block"},
        {"minecraft:nether_bricks", "minecraft:nether_brick"},
        {"minecraft:end_stone_bricks", "minecraft:end_bricks"},
        {"minecraft:slime_block", "minecraft:slime"},
        {"minecraft:note_block", "minecraft:noteblock"},
        {"minecraft:snow_block", "minecraft:snow"},
        {"minecraft:snow", "minecraft:snow_layer"},
        {"minecraft:lily_pad", "minecraft:waterlily"},
        {"minecraft:oak_trapdoor", "minecraft:trapdoor"},
        {"minecraft:oak_button", "minecraft:wooden_button"},
        {"minecraft:oak_pressure_plate", "minecraft:wooden_pressure_plate"},
        {"minecraft:oak_door", "minecraft:wooden_door"},
    };
    if (auto it = remaps.find(id); it != remaps.end()) return it->second;
    return id;
}

struct ResolvedTag {
    std::optional<std::string> nativeTag; // Bedrock ItemTag passed to ItemStackBase::hasTag / lookupByTag
    std::vector<std::string>   items;     // Explicit Bedrock item IDs (matching + icon display)
};

inline ResolvedTag resolveTag(std::string_view rawTag) {
    std::string tag = toLowerAscii(rawTag);
    if (!tag.empty() && tag.front() == '#') tag.erase(tag.begin());
    if (!tag.empty() && tag.find(':') == std::string::npos) tag = "minecraft:" + tag;

    auto makeColors = [](std::string_view suffix) {
        static constexpr std::array<std::string_view, 16> Colors = {
            "white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
            "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black"
        };
        std::vector<std::string> out;
        out.reserve(Colors.size());
        for (auto c : Colors) out.push_back("minecraft:" + std::string(c) + "_" + std::string(suffix));
        return out;
    };

    // Native Bedrock ItemTag passthroughs + explicit item lists for UI cycling / pure tests.
    if (tag == "minecraft:logs" || tag == "minecraft:logs_that_burn" || tag == "forge:logs" || tag == "c:logs") {
        return {"minecraft:logs", {
            "minecraft:oak_log", "minecraft:spruce_log", "minecraft:birch_log", "minecraft:jungle_log",
            "minecraft:acacia_log", "minecraft:dark_oak_log", "minecraft:mangrove_log", "minecraft:cherry_log",
            "minecraft:crimson_stem", "minecraft:warped_stem"
        }};
    }
    if (tag == "minecraft:planks" || tag == "forge:planks" || tag == "c:planks") {
        return {"minecraft:planks", {
            "minecraft:oak_planks", "minecraft:spruce_planks", "minecraft:birch_planks", "minecraft:jungle_planks",
            "minecraft:acacia_planks", "minecraft:dark_oak_planks", "minecraft:mangrove_planks", "minecraft:cherry_planks",
            "minecraft:bamboo_planks", "minecraft:crimson_planks", "minecraft:warped_planks"
        }};
    }
    if (tag == "minecraft:wool" || tag == "forge:wool" || tag == "c:wool") {
        return {"minecraft:wool", makeColors("wool")};
    }

    // Expanded glass / glass panes (Forge + Fabric/NeoForge c:*).
    if (tag == "forge:glass" || tag == "forge:glass/colorless" || tag == "c:glass_blocks" || tag == "c:glass") {
        std::vector<std::string> items = {"minecraft:glass", "minecraft:tinted_glass"};
        auto stained = makeColors("stained_glass");
        items.insert(items.end(), stained.begin(), stained.end());
        return {std::nullopt, std::move(items)};
    }
    if (tag == "forge:glass_panes" || tag == "forge:glass_panes/colorless" || tag == "c:glass_panes") {
        std::vector<std::string> items = {"minecraft:glass_pane"};
        auto stained = makeColors("stained_glass_pane");
        items.insert(items.end(), stained.begin(), stained.end());
        return {std::nullopt, std::move(items)};
    }

    static std::map<std::string, std::vector<std::string>, std::less<>> const table = {
        // Default TACZ pack Forge tags (all 16 in 1.2.0 + ores/netherite_scrap in 1.1.8) + c:* aliases
        {"forge:ingots/iron", {"minecraft:iron_ingot"}},
        {"c:ingots/iron", {"minecraft:iron_ingot"}},
        {"c:iron_ingots", {"minecraft:iron_ingot"}},
        {"forge:ingots/gold", {"minecraft:gold_ingot"}},
        {"c:ingots/gold", {"minecraft:gold_ingot"}},
        {"c:gold_ingots", {"minecraft:gold_ingot"}},
        {"forge:ingots/copper", {"minecraft:copper_ingot"}},
        {"c:ingots/copper", {"minecraft:copper_ingot"}},
        {"c:copper_ingots", {"minecraft:copper_ingot"}},
        {"forge:ingots/netherite", {"minecraft:netherite_ingot"}},
        {"c:ingots/netherite", {"minecraft:netherite_ingot"}},
        {"c:netherite_ingots", {"minecraft:netherite_ingot"}},
        {"forge:nuggets/iron", {"minecraft:iron_nugget"}},
        {"c:nuggets/iron", {"minecraft:iron_nugget"}},
        {"c:iron_nuggets", {"minecraft:iron_nugget"}},
        {"forge:nuggets/gold", {"minecraft:gold_nugget"}},
        {"c:nuggets/gold", {"minecraft:gold_nugget"}},
        {"c:gold_nuggets", {"minecraft:gold_nugget"}},
        {"forge:gems/diamond", {"minecraft:diamond"}},
        {"c:gems/diamond", {"minecraft:diamond"}},
        {"c:diamonds", {"minecraft:diamond"}},
        {"forge:gems/emerald", {"minecraft:emerald"}},
        {"c:gems/emerald", {"minecraft:emerald"}},
        {"c:emeralds", {"minecraft:emerald"}},
        {"forge:gems/amethyst", {"minecraft:amethyst_shard"}},
        {"c:gems/amethyst", {"minecraft:amethyst_shard"}},
        {"c:amethyst_shards", {"minecraft:amethyst_shard"}},
        {"forge:gems/lapis", {"minecraft:lapis_lazuli"}},
        {"c:gems/lapis", {"minecraft:lapis_lazuli"}},
        {"c:lapis", {"minecraft:lapis_lazuli"}},
        {"forge:gems/quartz", {"minecraft:quartz"}},
        {"c:gems/quartz", {"minecraft:quartz"}},
        {"c:quartz", {"minecraft:quartz"}},
        {"forge:dusts/redstone", {"minecraft:redstone"}},
        {"c:dusts/redstone", {"minecraft:redstone"}},
        {"c:redstone_dusts", {"minecraft:redstone"}},
        {"forge:dusts/glowstone", {"minecraft:glowstone_dust"}},
        {"c:dusts/glowstone", {"minecraft:glowstone_dust"}},
        {"c:glowstone_dusts", {"minecraft:glowstone_dust"}},
        {"forge:gunpowder", {"minecraft:gunpowder"}},
        {"c:gunpowders", {"minecraft:gunpowder"}},
        {"forge:leather", {"minecraft:leather"}},
        {"c:leathers", {"minecraft:leather"}},
        {"forge:rods/blaze", {"minecraft:blaze_rod"}},
        {"c:rods/blaze", {"minecraft:blaze_rod"}},
        {"c:blaze_rods", {"minecraft:blaze_rod"}},
        {"forge:rods/wooden", {"minecraft:stick"}},
        {"c:rods/wooden", {"minecraft:stick"}},
        {"c:wooden_rods", {"minecraft:stick"}},
        {"forge:ores/netherite_scrap", {"minecraft:ancient_debris"}},
        {"c:ores/netherite_scrap", {"minecraft:ancient_debris"}},

        // Common extras used by third-party gun packs
        {"forge:ingots/brick", {"minecraft:brick"}},
        {"c:ingots/brick", {"minecraft:brick"}},
        {"forge:ingots/nether_brick", {"minecraft:netherbrick"}},
        {"c:ingots/nether_brick", {"minecraft:netherbrick"}},
        {"forge:storage_blocks/iron", {"minecraft:iron_block"}},
        {"c:storage_blocks/iron", {"minecraft:iron_block"}},
        {"forge:storage_blocks/gold", {"minecraft:gold_block"}},
        {"c:storage_blocks/gold", {"minecraft:gold_block"}},
        {"forge:storage_blocks/copper", {"minecraft:copper_block"}},
        {"c:storage_blocks/copper", {"minecraft:copper_block"}},
        {"forge:storage_blocks/diamond", {"minecraft:diamond_block"}},
        {"c:storage_blocks/diamond", {"minecraft:diamond_block"}},
        {"forge:storage_blocks/emerald", {"minecraft:emerald_block"}},
        {"c:storage_blocks/emerald", {"minecraft:emerald_block"}},
        {"forge:storage_blocks/redstone", {"minecraft:redstone_block"}},
        {"c:storage_blocks/redstone", {"minecraft:redstone_block"}},
        {"forge:storage_blocks/lapis", {"minecraft:lapis_block"}},
        {"c:storage_blocks/lapis", {"minecraft:lapis_block"}},
        {"forge:storage_blocks/quartz", {"minecraft:quartz_block"}},
        {"c:storage_blocks/quartz", {"minecraft:quartz_block"}},
        {"forge:storage_blocks/coal", {"minecraft:coal_block"}},
        {"c:storage_blocks/coal", {"minecraft:coal_block"}},
        {"forge:storage_blocks/netherite", {"minecraft:netherite_block"}},
        {"c:storage_blocks/netherite", {"minecraft:netherite_block"}},
        {"forge:storage_blocks/amethyst", {"minecraft:amethyst_block"}},
        {"c:storage_blocks/amethyst", {"minecraft:amethyst_block"}},
        {"forge:raw_materials/iron", {"minecraft:raw_iron"}},
        {"c:raw_materials/iron", {"minecraft:raw_iron"}},
        {"forge:raw_materials/gold", {"minecraft:raw_gold"}},
        {"c:raw_materials/gold", {"minecraft:raw_gold"}},
        {"forge:raw_materials/copper", {"minecraft:raw_copper"}},
        {"c:raw_materials/copper", {"minecraft:raw_copper"}},
        {"forge:obsidian", {"minecraft:obsidian", "minecraft:crying_obsidian"}},
        {"c:obsidians", {"minecraft:obsidian", "minecraft:crying_obsidian"}},
        {"forge:slimeballs", {"minecraft:slime_ball"}},
        {"c:slimeballs", {"minecraft:slime_ball"}},
        {"forge:string", {"minecraft:string"}},
        {"c:strings", {"minecraft:string"}},
        {"forge:feathers", {"minecraft:feather"}},
        {"c:feathers", {"minecraft:feather"}},
        {"forge:bones", {"minecraft:bone"}},
        {"c:bones", {"minecraft:bone"}},
        {"forge:ender_pearls", {"minecraft:ender_pearl"}},
        {"c:ender_pearls", {"minecraft:ender_pearl"}},
        {"forge:stone", {"minecraft:stone", "minecraft:granite", "minecraft:diorite", "minecraft:andesite", "minecraft:deepslate"}},
        {"c:stones", {"minecraft:stone", "minecraft:granite", "minecraft:diorite", "minecraft:andesite", "minecraft:deepslate"}},
        {"forge:cobblestone", {"minecraft:cobblestone", "minecraft:cobbled_deepslate", "minecraft:blackstone"}},
        {"c:cobblestones", {"minecraft:cobblestone", "minecraft:cobbled_deepslate", "minecraft:blackstone"}},
        {"forge:sand", {"minecraft:sand", "minecraft:red_sand"}},
        {"c:sands", {"minecraft:sand", "minecraft:red_sand"}},
        {"forge:gravel", {"minecraft:gravel"}},
        {"c:gravels", {"minecraft:gravel"}},
        {"forge:chests", {"minecraft:chest", "minecraft:trapped_chest"}},
        {"forge:chests/wooden", {"minecraft:chest", "minecraft:trapped_chest"}},
        {"c:chests", {"minecraft:chest", "minecraft:trapped_chest"}},
        {"forge:barrels", {"minecraft:barrel"}},
        {"forge:barrels/wooden", {"minecraft:barrel"}},
        {"c:barrels", {"minecraft:barrel"}},
        {"forge:nether_stars", {"minecraft:nether_star"}},
        {"c:nether_stars", {"minecraft:nether_star"}},
        {"forge:gems/prismarine", {"minecraft:prismarine_shard"}},
        {"c:gems/prismarine", {"minecraft:prismarine_shard"}},
        {"forge:dusts/prismarine", {"minecraft:prismarine_crystals"}},
        {"c:dusts/prismarine", {"minecraft:prismarine_crystals"}},
        {"forge:paper", {"minecraft:paper"}},
        {"c:papers", {"minecraft:paper"}},
        {"forge:books", {"minecraft:book"}},
        {"c:books", {"minecraft:book"}},
        {"forge:coal", {"minecraft:coal", "minecraft:charcoal"}},
        {"minecraft:coals", {"minecraft:coal", "minecraft:charcoal"}},
        {"forge:flint", {"minecraft:flint"}},
        {"forge:clay", {"minecraft:clay_ball"}},
        {"forge:clay_balls", {"minecraft:clay_ball"}},
        {"forge:dyes/white", {"minecraft:white_dye"}},
        {"forge:dyes/orange", {"minecraft:orange_dye"}},
        {"forge:dyes/magenta", {"minecraft:magenta_dye"}},
        {"forge:dyes/light_blue", {"minecraft:light_blue_dye"}},
        {"forge:dyes/yellow", {"minecraft:yellow_dye"}},
        {"forge:dyes/lime", {"minecraft:lime_dye"}},
        {"forge:dyes/pink", {"minecraft:pink_dye"}},
        {"forge:dyes/gray", {"minecraft:gray_dye"}},
        {"forge:dyes/light_gray", {"minecraft:light_gray_dye"}},
        {"forge:dyes/cyan", {"minecraft:cyan_dye"}},
        {"forge:dyes/purple", {"minecraft:purple_dye"}},
        {"forge:dyes/blue", {"minecraft:blue_dye"}},
        {"forge:dyes/brown", {"minecraft:brown_dye"}},
        {"forge:dyes/green", {"minecraft:green_dye"}},
        {"forge:dyes/red", {"minecraft:red_dye"}},
        {"forge:dyes/black", {"minecraft:black_dye"}},
        {"c:dyes/white", {"minecraft:white_dye"}},
        {"c:dyes/orange", {"minecraft:orange_dye"}},
        {"c:dyes/magenta", {"minecraft:magenta_dye"}},
        {"c:dyes/light_blue", {"minecraft:light_blue_dye"}},
        {"c:dyes/yellow", {"minecraft:yellow_dye"}},
        {"c:dyes/lime", {"minecraft:lime_dye"}},
        {"c:dyes/pink", {"minecraft:pink_dye"}},
        {"c:dyes/gray", {"minecraft:gray_dye"}},
        {"c:dyes/light_gray", {"minecraft:light_gray_dye"}},
        {"c:dyes/cyan", {"minecraft:cyan_dye"}},
        {"c:dyes/purple", {"minecraft:purple_dye"}},
        {"c:dyes/blue", {"minecraft:blue_dye"}},
        {"c:dyes/brown", {"minecraft:brown_dye"}},
        {"c:dyes/green", {"minecraft:green_dye"}},
        {"c:dyes/red", {"minecraft:red_dye"}},
        {"c:dyes/black", {"minecraft:black_dye"}},
    };
    if (auto it = table.find(tag); it != table.end()) {
        std::optional<std::string> native;
        if (tag.starts_with("minecraft:")) native = tag;
        return {std::move(native), it->second};
    }

    // Any other minecraft:* tag passes through natively to Bedrock's ItemTag system.
    if (tag.starts_with("minecraft:")) {
        return {tag, {}};
    }
    return {};
}

template <class HasNativeTagFn>
inline bool matchesIngredientOption(
    pack::RecipeIngredientOption const& opt,
    std::string_view                    itemTypeName,
    HasNativeTagFn&&                    hasNativeTag
) {
    std::string const normItem = normalizeItemId(itemTypeName);
    if (!opt.isTag) {
        return normItem == mapJavaItemToBedrock(opt.id) || normItem == normalizeItemId(opt.id);
    }
    auto resolved = resolveTag(opt.id);
    if (resolved.nativeTag && hasNativeTag(*resolved.nativeTag)) return true;
    for (auto const& candidate : resolved.items) {
        if (normItem == candidate) return true;
    }
    // Also accept native Bedrock tag matching directly against the raw tag string.
    return hasNativeTag(opt.id);
}

template <class HasNativeTagFn>
inline bool matchesMaterial(
    pack::RecipeMaterial const& mat,
    std::string_view            itemTypeName,
    HasNativeTagFn&&            hasNativeTag
) {
    for (auto const& opt : mat.options) {
        if (matchesIngredientOption(opt, itemTypeName, hasNativeTag)) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Two-phase overlapping-material deduction planner (never double-counts stacks)
// ---------------------------------------------------------------------------

struct InventorySlotSummary {
    int slot  = 0;
    int count = 0;
};

struct DeductionStep {
    int slot        = 0;
    int removeCount = 0;
    bool operator==(DeductionStep const&) const = default;
};

struct DeductionPlan {
    bool                       ok                  = false;
    std::vector<DeductionStep> steps;
    int                        failedMaterialIndex = -1;
};

template <class MatchesFn, class NeedFn>
inline DeductionPlan planMaterialDeduction(
    std::vector<InventorySlotSummary> const& slots,
    size_t                                   materialCount,
    MatchesFn&&                              matches,
    NeedFn&&                                 needCount
) {
    auto attempt = [&](std::vector<size_t> const& order) -> DeductionPlan {
        std::vector<int> remaining(slots.size(), 0);
        for (size_t i = 0; i < slots.size(); ++i) remaining[i] = std::max(0, slots[i].count);

        for (size_t m : order) {
            int needed = std::max(0, static_cast<int>(needCount(m)));
            for (size_t i = 0; i < slots.size() && needed > 0; ++i) {
                if (remaining[i] <= 0) continue;
                if (!matches(m, i)) continue;
                int const take = std::min(remaining[i], needed);
                remaining[i] -= take;
                needed -= take;
            }
            if (needed > 0) return {false, {}, static_cast<int>(m)};
        }

        DeductionPlan plan;
        plan.ok = true;
        for (size_t i = 0; i < slots.size(); ++i) {
            int const taken = std::max(0, slots[i].count) - remaining[i];
            if (taken > 0) plan.steps.push_back({slots[i].slot, taken});
        }
        return plan;
    };

    std::vector<size_t> natural(materialCount);
    std::iota(natural.begin(), natural.end(), 0);
    auto first = attempt(natural);
    if (first.ok || materialCount <= 1) return first;

    // Fallback: Most-Constrained-Material first (handles asymmetric overlaps such as
    // {iron|gold} + {iron} when iron appears before gold in the inventory).
    std::vector<int> candidateTotals(materialCount, 0);
    for (size_t m = 0; m < materialCount; ++m) {
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].count > 0 && matches(m, i)) candidateTotals[m] += slots[i].count;
        }
    }
    std::vector<size_t> constrained = natural;
    std::stable_sort(constrained.begin(), constrained.end(), [&](size_t a, size_t b) {
        return candidateTotals[a] < candidateTotals[b];
    });
    auto second = attempt(constrained);
    return second.ok ? second : first;
}

// ---------------------------------------------------------------------------
// Classification, sorting, filtering & By Item In Hand
// ---------------------------------------------------------------------------

inline std::optional<pack::ItemIdentity> recipeResultIdentity(pack::RecipeResult const& res) {
    switch (res.kind) {
    case pack::RecipeResultKind::Gun:        return pack::ItemIdentity{pack::ItemKind::Gun, res.id};
    case pack::RecipeResultKind::Ammo:       return pack::ItemIdentity{pack::ItemKind::Ammo, res.id};
    case pack::RecipeResultKind::Attachment: return pack::ItemIdentity{pack::ItemKind::Attachment, res.id};
    case pack::RecipeResultKind::Custom:     return std::nullopt;
    }
    return std::nullopt;
}

inline bool recipeResultExists(pack::GunPackRegistry const& packs, pack::RecipeResult const& res) {
    switch (res.kind) {
    case pack::RecipeResultKind::Gun:        return packs.gun(res.id) != nullptr;
    case pack::RecipeResultKind::Ammo:       return packs.ammo(res.id) != nullptr;
    case pack::RecipeResultKind::Attachment: return packs.attachment(res.id) != nullptr;
    case pack::RecipeResultKind::Custom:     return !res.id.path.empty();
    }
    return false;
}

inline std::optional<std::string> extractCustomNbtDisplayName(
    pack::GunPackRegistry const&         packs,
    std::optional<nlohmann::json> const& nbt,
    std::string const&                   locale
) {
    if (!nbt || !nbt->is_object()) return std::nullopt;
    auto dispIt = nbt->find("display");
    if (dispIt == nbt->end() || !dispIt->is_object()) return std::nullopt;
    auto nameIt = dispIt->find("Name");
    if (nameIt == dispIt->end()) return std::nullopt;

    auto resolveObj = [&](nlohmann::json const& comp) -> std::optional<std::string> {
        if (!comp.is_object()) return std::nullopt;
        if (auto tr = comp.find("translate"); tr != comp.end() && tr->is_string()) {
            std::string key = tr->get<std::string>();
            std::string val = packs.localize(key, locale);
            if (!val.empty() && val != key) return val;
            return key;
        }
        if (auto txt = comp.find("text"); txt != comp.end() && txt->is_string()) {
            return txt->get<std::string>();
        }
        return std::nullopt;
    };

    if (nameIt->is_string()) {
        std::string const& raw = nameIt->get_ref<std::string const&>();
        if (raw.empty()) return std::nullopt;
        if (raw.front() == '{') {
            auto parsed = nlohmann::json::parse(raw, nullptr, false);
            if (!parsed.is_discarded()) {
                if (auto res = resolveObj(parsed)) return res;
            }
        }
        return raw;
    }
    if (nameIt->is_object()) {
        return resolveObj(*nameIt);
    }
    return std::nullopt;
}

inline std::string recipeResultDisplayName(
    pack::GunPackRegistry const& packs,
    pack::RecipeResult const&    res,
    std::string const&           locale
) {
    if (auto id = recipeResultIdentity(res)) return pack::itemName(packs, *id, locale);
    if (auto custom = extractCustomNbtDisplayName(packs, res.nbt, locale); custom && !custom->empty()) {
        return pack::stripFormatting(*custom);
    }
    return res.id.toString();
}

inline std::string recipeResultFormattedName(
    pack::GunPackRegistry const& packs,
    pack::RecipeResult const&    res,
    std::string const&           locale
) {
    if (auto id = recipeResultIdentity(res)) return pack::formattedItemName(packs, *id, locale);
    if (auto custom = extractCustomNbtDisplayName(packs, res.nbt, locale); custom && !custom->empty()) {
        return *custom;
    }
    return res.id.toString();
}

// Mirrors Java AbstractWidget.renderScrollingString ease/pause ping-pong curve.
inline float scrollingTextOffset(float textWidth, float maxWidth, double timeSeconds) {
    if (!std::isfinite(textWidth) || !std::isfinite(maxWidth) || !std::isfinite(timeSeconds)
        || !(textWidth > maxWidth) || !(maxWidth > 0.f)) return 0.f;
    double const overflow = static_cast<double>(textWidth - maxWidth);
    double const period   = std::max(overflow * 0.5, 3.0);
    constexpr double TwoPi  = 6.28318530717958647692;
    constexpr double HalfPi = 1.57079632679489661923;
    double const t = 0.5 * std::sin(HalfPi * std::cos(TwoPi * timeSeconds / period)) + 0.5;
    return static_cast<float>(std::clamp(t, 0.0, 1.0) * overflow);
}

inline std::optional<std::string> recipeResultIcon(
    pack::GunPackRegistry const& packs,
    pack::RecipeResult const&    res
) {
    if (auto id = recipeResultIdentity(res)) return pack::itemIcon(packs, *id);
    return std::nullopt;
}

inline bool matchesByItemInHand(
    pack::GunPackRegistry const&             packs,
    pack::WorkbenchRecipe const&             recipe,
    std::optional<pack::ItemIdentity> const& heldItem,
    gun::AdapterAllow const&                 heldGunAdapterAllow = {}
) {
    if (!heldItem) return true; // Java GunSmithTableScreen.isSuitableForMainHand: non-TaCZ item does not exclude
    auto const& res = recipe.result;
    if (heldItem->kind == pack::ItemKind::Gun) {
        auto const* gun = packs.gun(heldItem->id);
        if (!gun) return false;
        if (res.kind == pack::RecipeResultKind::Ammo) {
            return gun->data.ammoId && *gun->data.ammoId == res.id;
        }
        if (res.kind == pack::RecipeResultKind::Attachment) {
            auto const* att = packs.attachment(res.id);
            if (!att) return false;
            auto slotConst = gun::attachmentCommandType(att->index.type);
            if (!slotConst) return false;
            return gun::allowAttachment(
                heldItem->id.toString(),
                res.id.toString(),
                *slotConst,
                packs.ruleTags(),
                &gun->data.allowAttachmentTypes,
                heldGunAdapterAllow
            );
        }
        return false;
    }
    if (heldItem->kind == pack::ItemKind::Attachment) {
        if (res.kind != pack::RecipeResultKind::Gun) return false;
        auto const* att = packs.attachment(heldItem->id);
        auto const* gun = packs.gun(res.id);
        if (!att || !gun) return false;
        auto slotConst = gun::attachmentCommandType(att->index.type);
        if (!slotConst) return false;
        return gun::allowAttachment(
            res.id.toString(),
            heldItem->id.toString(),
            *slotConst,
            packs.ruleTags(),
            &gun->data.allowAttachmentTypes
        );
    }
    if (heldItem->kind == pack::ItemKind::Ammo) {
        if (res.kind != pack::RecipeResultKind::Gun) return false;
        auto const* gun = packs.gun(res.id);
        return gun && gun->data.ammoId && *gun->data.ammoId == heldItem->id;
    }
    return true;
}

struct RecipeSortKey {
    bool        valid = false;
    std::string ns;
    int         sort = 0;
    std::string recipeId;
};

inline RecipeSortKey makeRecipeSortKey(pack::GunPackRegistry const& packs, pack::WorkbenchRecipe const& recipe) {
    auto const& res = recipe.result;
    if (res.kind == pack::RecipeResultKind::Gun) {
        if (auto const* g = packs.gun(res.id)) return {true, res.id.ns, g->index.sort, recipe.id.toString()};
    } else if (res.kind == pack::RecipeResultKind::Ammo) {
        if (auto const* a = packs.ammo(res.id)) return {true, res.id.ns, a->index.sort, recipe.id.toString()};
    } else if (res.kind == pack::RecipeResultKind::Attachment) {
        if (auto const* a = packs.attachment(res.id)) return {true, res.id.ns, a->index.sort, recipe.id.toString()};
    } else if (res.kind == pack::RecipeResultKind::Custom) {
        if (packs.block(res.id)) return {true, res.id.ns, 0, recipe.id.toString()};
    }
    return {false, {}, 0, recipe.id.toString()};
}

// Java ContentPackOrder.NAMESPACE_ORDER: "tacz" first, then alphabetical.
inline bool namespaceBefore(std::string_view a, std::string_view b) {
    int const ra = (a == "tacz") ? 0 : 1;
    int const rb = (b == "tacz") ? 0 : 1;
    if (ra != rb) return ra < rb;
    return a < b;
}

inline bool recipeSortLess(RecipeSortKey const& a, RecipeSortKey const& b) {
    if (a.valid != b.valid) return a.valid; // Java Comparator.nullsLast
    if (!a.valid) return a.recipeId < b.recipeId;
    if (a.ns != b.ns) return namespaceBefore(a.ns, b.ns);
    if (a.sort != b.sort) return a.sort < b.sort;
    return a.recipeId < b.recipeId;
}

struct WorkbenchFilterOptions {
    bool                                     tableFilterEnabled = true;  // matches Java per-table filter/tabs by default
    std::optional<std::set<std::string>>     allowedNamespaces;          // nullopt = all packs
    std::string                              searchText;
    bool                                     byHand = false;
    std::optional<pack::ItemIdentity>        heldItem;
    gun::AdapterAllow                        heldGunAdapterAllow;
    std::string                              locale = "en_us";
};

struct ClassifiedTab {
    pack::WorkbenchTabConfig             tab;
    std::vector<pack::WorkbenchRecipe const*> recipes;
};

inline std::vector<pack::WorkbenchTabConfig> const&
tableTabsFor(pack::GunPackRegistry const& packs, pack::ResourceId const& blockId, bool tableFilterEnabled) {
    static pack::ResourceId const DefaultTable{"tacz", "gun_smith_table"};
    if (blockId == DefaultTable && !tableFilterEnabled) {
        return pack::defaultWorkbenchTabs();
    }
    if (auto const* block = packs.block(blockId); block && !block->data.tabs.empty()) {
        return block->data.tabs;
    }
    return pack::defaultWorkbenchTabs();
}

inline pack::RecipeFilter const*
tableFilterFor(pack::GunPackRegistry const& packs, pack::ResourceId const& blockId, bool tableFilterEnabled) {
    static pack::ResourceId const DefaultTable{"tacz", "gun_smith_table"};
    if (blockId == DefaultTable && !tableFilterEnabled) return nullptr;
    if (auto const* block = packs.block(blockId)) {
        return packs.recipeFilter(block->data.filter);
    }
    return nullptr;
}

inline std::optional<pack::ResourceId> resolveRecipeTabForTable(
    pack::GunPackRegistry const&           packs,
    pack::ResourceId const&                blockId,
    pack::WorkbenchRecipe const&           recipe,
    std::map<pack::ResourceId, size_t> const& tabIndex,
    bool                                   tableFilterEnabled
) {
    static pack::ResourceId const DefaultTable{"tacz", "gun_smith_table"};
    static pack::ResourceId const TabAmmo{"tacz", "ammo"};
    static pack::ResourceId const TabMisc{"tacz", "misc"};

    auto group = recipe.effectiveGroup(packs);
    if (tabIndex.contains(group)) return group;

    // When filter is disabled on the default table (MVP), fold ammo sub-groups (shotgun_shells,
    // pd_cartridges, ...) and custom gun/attachment sub-groups into the 16 default tabs so all
    // guns, ammo, and attachments are craftable on one table.
    if (blockId == DefaultTable && !tableFilterEnabled) {
        if (recipe.result.kind == pack::RecipeResultKind::Ammo && tabIndex.contains(TabAmmo)) {
            return TabAmmo;
        }
        if (recipe.result.kind == pack::RecipeResultKind::Gun) {
            if (auto const* g = packs.gun(recipe.result.id)) {
                auto fallback = pack::ResourceId::parse(
                    g->index.type.find(':') == std::string::npos ? "tacz:" + g->index.type : g->index.type
                );
                if (fallback && tabIndex.contains(*fallback)) return *fallback;
            }
            if (tabIndex.contains(TabMisc)) return TabMisc;
        }
        if (recipe.result.kind == pack::RecipeResultKind::Attachment) {
            if (auto const* a = packs.attachment(recipe.result.id)) {
                std::string t = toLowerAscii(a->index.type);
                auto fallback = pack::ResourceId::parse(t.find(':') == std::string::npos ? "tacz:" + t : t);
                if (fallback && tabIndex.contains(*fallback)) return *fallback;
            }
            if (tabIndex.contains(TabMisc)) return TabMisc;
        }
        if (recipe.result.kind == pack::RecipeResultKind::Custom && tabIndex.contains(TabMisc)) {
            return TabMisc;
        }
    }
    return std::nullopt;
}

inline bool isRecipeAllowedOnTable(
    pack::GunPackRegistry const& packs,
    pack::ResourceId const&      blockId,
    pack::WorkbenchRecipe const& recipe,
    bool                         tableFilterEnabled = false
) {
    if (!recipeResultExists(packs, recipe.result)) return false;
    if (auto const* filter = tableFilterFor(packs, blockId, tableFilterEnabled)) {
        if (!filter->contains(recipe.id)) return false;
    }
    auto const& tabs = tableTabsFor(packs, blockId, tableFilterEnabled);
    std::map<pack::ResourceId, size_t> tabIndex;
    for (size_t i = 0; i < tabs.size(); ++i) tabIndex.emplace(tabs[i].id, i);
    return resolveRecipeTabForTable(packs, blockId, recipe, tabIndex, tableFilterEnabled).has_value();
}

inline std::vector<ClassifiedTab> classifyWorkbenchRecipes(
    pack::GunPackRegistry const& packs,
    pack::ResourceId const&      blockId,
    WorkbenchFilterOptions const& opts = {}
) {
    auto const& tabs = tableTabsFor(packs, blockId, opts.tableFilterEnabled);
    auto const* filter = tableFilterFor(packs, blockId, opts.tableFilterEnabled);

    std::map<pack::ResourceId, size_t> tabIndex;
    std::vector<ClassifiedTab>         buckets;
    buckets.reserve(tabs.size());
    for (size_t i = 0; i < tabs.size(); ++i) {
        tabIndex.emplace(tabs[i].id, i);
        buckets.push_back({tabs[i], {}});
    }

    std::string const searchLower = toLowerAscii(opts.searchText);
    bool const        hasSearch   = !searchLower.empty()
                                 && searchLower.find_first_not_of(" \t\r\n") != std::string::npos;

    for (auto const& [id, recipe] : packs.recipes()) {
        if (!recipeResultExists(packs, recipe.result)) continue;
        if (opts.allowedNamespaces && !opts.allowedNamespaces->contains(id.ns)) continue;
        if (opts.byHand && !matchesByItemInHand(packs, recipe, opts.heldItem, opts.heldGunAdapterAllow)) continue;
        if (hasSearch) {
            std::string nameLower = toLowerAscii(recipeResultDisplayName(packs, recipe.result, opts.locale));
            if (nameLower.find(searchLower) == std::string::npos) continue;
        }
        if (filter && !filter->contains(id)) continue;

        auto targetTab = resolveRecipeTabForTable(packs, blockId, recipe, tabIndex, opts.tableFilterEnabled);
        if (!targetTab) continue;
        buckets[tabIndex.at(*targetTab)].recipes.push_back(&recipe);
    }

    std::vector<ClassifiedTab> out;
    for (auto& bucket : buckets) {
        if (bucket.recipes.empty()) continue;
        std::sort(bucket.recipes.begin(), bucket.recipes.end(), [&](auto const* a, auto const* b) {
            return recipeSortLess(makeRecipeSortKey(packs, *a), makeRecipeSortKey(packs, *b));
        });
        out.push_back(std::move(bucket));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Crafted gun NBT specification (matches Java RawGunTableResult.getGunStack)
// ---------------------------------------------------------------------------

inline nlohmann::json craftedGunUserData(
    pack::ResourceId const&      gunId,
    pack::GunData const&         gunData,
    pack::RecipeResult const&    result,
    pack::GunPackRegistry const& packs
) {
    nlohmann::json tag = nlohmann::json::object();
    tag["GunId"]       = gunId.toString();
    auto mode          = gunData.fireModes.empty() ? std::nullopt : gunData.fireModes.front();
    tag["GunFireMode"] = mode == pack::FireMode::Auto    ? "AUTO"
                       : mode == pack::FireMode::Semi    ? "SEMI"
                       : mode == pack::FireMode::Burst   ? "BURST"
                                                         : "UNKNOWN";
    tag["GunCurrentAmmoCount"] = std::max(0, result.ammoCount);
    tag["HasBulletInBarrel"]   = false; // Always false when crafted (Java RawGunTableResult.java:85)
    if (gunData.heat) tag["HeatAmount"] = 0.0f;

    for (auto const& [slotConst, attId] : result.attachments) {
        if (!packs.attachment(attId)) continue;
        nlohmann::json attCompound = {
            {"Name", std::string(pack::itemType(pack::ItemKind::Attachment))},
            {"id", std::string(pack::itemType(pack::ItemKind::Attachment))},
            {"Count", 1},
            {"Damage", 0},
            {"tag", {{"AttachmentId", attId.toString()}}},
        };
        tag["Attachment" + slotConst] = std::move(attCompound);
    }
    if (result.nbt && result.nbt->is_object()) {
        for (auto const& [k, v] : result.nbt->items()) tag[k] = v;
    }
    return tag;
}

// ---------------------------------------------------------------------------
// Pure little-endian wire codecs for WorkbenchPackets.h (zero SDK dependency)
// ---------------------------------------------------------------------------

namespace wire {

inline void pushU8(std::string& out, uint8_t v) { out.push_back(static_cast<char>(v)); }
inline void pushU16(std::string& out, uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8) & 0xFFu));
}
inline void pushI32(std::string& out, int32_t v) {
    uint32_t u = static_cast<uint32_t>(v);
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((u >> (i * 8)) & 0xFFu));
}
inline void pushU64(std::string& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((v >> (i * 8)) & 0xFFu));
}
inline void pushStr(std::string& out, std::string_view s) {
    auto const len = static_cast<uint16_t>(std::min(s.size(), MaxPacketStringLength));
    pushU16(out, len);
    out.append(s.data(), len);
}

struct Reader {
    std::string_view data;
    size_t           pos = 0;

    bool readU8(uint8_t& v) {
        if (pos + 1 > data.size()) return false;
        v = static_cast<uint8_t>(data[pos++]);
        return true;
    }
    bool readU16(uint16_t& v) {
        if (pos + 2 > data.size()) return false;
        v = static_cast<uint16_t>(static_cast<uint8_t>(data[pos]) | (static_cast<uint16_t>(static_cast<uint8_t>(data[pos + 1])) << 8));
        pos += 2;
        return true;
    }
    bool readI32(int32_t& v) {
        if (pos + 4 > data.size()) return false;
        uint32_t u = 0;
        for (int i = 0; i < 4; ++i) u |= static_cast<uint32_t>(static_cast<uint8_t>(data[pos + i])) << (i * 8);
        pos += 4;
        v = static_cast<int32_t>(u);
        return true;
    }
    bool readU64(uint64_t& v) {
        if (pos + 8 > data.size()) return false;
        uint64_t u = 0;
        for (int i = 0; i < 8; ++i) u |= static_cast<uint64_t>(static_cast<uint8_t>(data[pos + i])) << (i * 8);
        pos += 8;
        v = u;
        return true;
    }
    bool readStr(std::string& s) {
        uint16_t len = 0;
        if (!readU16(len) || len > MaxPacketStringLength || pos + len > data.size()) return false;
        s.assign(data.data() + pos, len);
        pos += len;
        return true;
    }
};

struct OpenMsg {
    std::string blockId;
    int32_t     x = 0, y = 0, z = 0;
    uint64_t    sequence = 0;
    bool        tableFilterEnabled = true;
    bool operator==(OpenMsg const&) const = default;
};

struct CraftRequestMsg {
    std::string recipeId;
    uint64_t    sequence = 0;
    bool operator==(CraftRequestMsg const&) const = default;
};

struct CraftResultMsg {
    uint64_t    sequence = 0;
    bool        success  = false;
    std::string message;
    bool operator==(CraftResultMsg const&) const = default;
};

inline std::string encodeOpen(OpenMsg const& m) {
    std::string out;
    pushStr(out, m.blockId);
    pushI32(out, m.x);
    pushI32(out, m.y);
    pushI32(out, m.z);
    pushU64(out, m.sequence);
    pushU8(out, m.tableFilterEnabled ? 1 : 0);
    return out;
}

inline std::optional<OpenMsg> decodeOpen(std::string_view bytes) {
    Reader  r{bytes, 0};
    OpenMsg m;
    if (!r.readStr(m.blockId) || !r.readI32(m.x) || !r.readI32(m.y) || !r.readI32(m.z) || !r.readU64(m.sequence)) {
        return std::nullopt;
    }
    if (r.pos < bytes.size()) {
        uint8_t flag = 1;
        if (!r.readU8(flag)) return std::nullopt;
        m.tableFilterEnabled = flag != 0;
    }
    return m;
}

inline std::string encodeCraftRequest(CraftRequestMsg const& m) {
    std::string out;
    pushStr(out, m.recipeId);
    pushU64(out, m.sequence);
    return out;
}

inline std::optional<CraftRequestMsg> decodeCraftRequest(std::string_view bytes) {
    Reader          r{bytes, 0};
    CraftRequestMsg m;
    if (!r.readStr(m.recipeId) || !r.readU64(m.sequence)) return std::nullopt;
    return m;
}

inline std::string encodeCraftResult(CraftResultMsg const& m) {
    std::string out;
    pushU64(out, m.sequence);
    pushU8(out, m.success ? 1 : 0);
    pushStr(out, m.message);
    return out;
}

inline std::optional<CraftResultMsg> decodeCraftResult(std::string_view bytes) {
    Reader         r{bytes, 0};
    CraftResultMsg m;
    uint8_t        ok = 0;
    if (!r.readU64(m.sequence) || !r.readU8(ok) || !r.readStr(m.message)) return std::nullopt;
    m.success = ok != 0;
    return m;
}

} // namespace wire

inline std::string trimExternalUrl(std::string_view raw) {
    auto isSpace = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    };
    while (!raw.empty() && isSpace(static_cast<unsigned char>(raw.front()))) raw.remove_prefix(1);
    while (!raw.empty() && isSpace(static_cast<unsigned char>(raw.back()))) raw.remove_suffix(1);
    return std::string(raw);
}

inline bool isSafeExternalHttpUrl(std::string_view raw) {
    std::string const trimmed = trimExternalUrl(raw);
    if (trimmed.empty() || trimmed.size() > 2048) return false;
    std::string const lower = toLowerAscii(trimmed);
    size_t            after = 0;
    if (lower.starts_with("https://")) after = 8;
    else if (lower.starts_with("http://")) after = 7;
    else return false;

    std::string_view const rest(trimmed.data() + after, trimmed.size() - after);
    size_t const           hostEnd = rest.find_first_of("/?#");
    std::string_view const host    = hostEnd == std::string_view::npos ? rest : rest.substr(0, hostEnd);
    if (host.empty()) return false;

    for (unsigned char c : trimmed) {
        if (c <= 0x20 || c == 0x7F || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\') {
            return false;
        }
    }
    return true;
}

} // namespace tacz::gun::workbench
