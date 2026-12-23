#pragma once

#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "pack/PackItems.h"
#include "pack/ResourceId.h"

namespace tacz::pack {

class GunPackRegistry;

inline constexpr std::string_view DefaultWorkbenchBlockId = "tacz:gun_smith_table";
inline constexpr std::string_view WorkbenchRecipeType     = "tacz:gun_smith_table_crafting";

struct PackInfo {
    std::string              version = "1.0.0";
    std::string              name    = "custom.tacz.error.no_name";
    std::string              desc;
    std::string              license = "All Rights Reserved";
    std::vector<std::string> authors;
    std::string              date;
    std::string              url;
    std::string              logo;
};

struct RecipeIngredientOption {
    bool        isTag = false;
    std::string id;
    bool operator==(RecipeIngredientOption const&) const = default;
};

struct RecipeMaterial {
    std::vector<RecipeIngredientOption> options;
    int                                 count = 1;
    bool operator==(RecipeMaterial const&) const = default;
};

enum class RecipeResultKind {
    Gun,
    Ammo,
    Attachment,
    Custom,
};

struct RecipeResult {
    RecipeResultKind                 kind      = RecipeResultKind::Custom;
    ResourceId                       id;
    int                              count     = 1;
    int                              ammoCount = 0; // gun only, default 0
    std::map<std::string, ResourceId> attachments;  // attachment type constant (SCOPE, STOCK, ...) -> id
    std::optional<ResourceId>        group;         // explicit tab override, qualified with tacz: when unqualified
    std::optional<nlohmann::json>    nbt;           // optional extra NBT object
    nlohmann::json                   customItem;    // raw "item" object for type == "custom"
};

struct WorkbenchRecipe {
    ResourceId                  id;
    std::vector<RecipeMaterial> materials;
    RecipeResult                result;
    std::string                 packName;

    // Resolves the tab group matching Java RawGunTableResult / GunSmithTableResult.
    [[nodiscard]] ResourceId effectiveGroup(GunPackRegistry const& packs) const;
};

struct RecipeFilter {
    std::set<ResourceId>     whitelistLiterals;
    std::vector<std::string> whitelistRegexText;
    std::vector<std::regex>  whitelistRegexes;

    std::set<ResourceId>     blacklistLiterals;
    std::vector<std::string> blacklistRegexText;
    std::vector<std::regex>  blacklistRegexes;

    void merge(RecipeFilter const& other);
    [[nodiscard]] bool contains(ResourceId const& id) const;
    [[nodiscard]] bool hasWhitelist() const { return !whitelistLiterals.empty() || !whitelistRegexes.empty(); }
};

struct TabIconSpec {
    std::string                 item;
    std::optional<ItemIdentity> identity;
};

struct WorkbenchTabConfig {
    ResourceId  id;
    std::string name = "tacz.type.unknown.name";
    TabIconSpec icon;
};

struct BlockIndexData {
    std::string               name;
    std::optional<ResourceId> display;
    std::optional<ResourceId> data;
    ResourceId                id{"tacz", "gun_smith_table"};
    int                       stackSize = 1;
    int                       sort      = 0;
    std::optional<std::string> tooltip;
};

struct BlockData {
    ResourceId                      filter{"tacz", "default"};
    std::vector<WorkbenchTabConfig> tabs;
};

struct BlockEntry {
    ResourceId     id;
    BlockIndexData index;
    BlockData      data;
    std::string    packName;
};

// All 16 Java TabConfig.DEFAULT_TABS in exact order.
[[nodiscard]] std::vector<WorkbenchTabConfig> const& defaultWorkbenchTabs();

// Returns nullopt if json is not a tacz:gun_smith_table_crafting recipe; throws ParseError on malformed recipe.
std::optional<WorkbenchRecipe> parseWorkbenchRecipe(
    ResourceId const&     id,
    nlohmann::json const& json,
    std::string           packName = {}
);

RecipeFilter parseRecipeFilter(
    nlohmann::json const&                     json,
    std::function<void(std::string const&)> const& warn = {}
);

BlockIndexData parseBlockIndex(nlohmann::json const& json);
BlockData      parseBlockData(nlohmann::json const& json);
PackInfo       parsePackInfo(nlohmann::json const& json);

} // namespace tacz::pack
