#include "pack/WorkbenchData.h"

#include <algorithm>
#include <cctype>

#include "gun/AttachmentCommand.h"
#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"

namespace tacz::pack {
namespace {

std::string toLowerAscii(std::string value) {
    for (char& c : value) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

std::optional<ResourceId> parseQualifiedId(std::string const& raw, std::string_view defaultNs = "tacz") {
    if (raw.empty()) return std::nullopt;
    if (raw.find(':') == std::string::npos) {
        return ResourceId::parse(std::string(defaultNs) + ':' + raw);
    }
    return ResourceId::parse(raw);
}

std::optional<std::string> attachmentSlotConstant(std::string const& raw) {
    if (auto found = gun::attachmentCommandType(raw)) return std::string(*found);
    if (auto found = gun::attachmentCommandType(toLowerAscii(raw))) return std::string(*found);
    return std::nullopt;
}

void parseIngredientEntry(nlohmann::json const& obj, std::vector<RecipeIngredientOption>& out) {
    if (!obj.is_object()) throw ParseError("recipe material ingredient must be an object");
    bool hasItem = obj.contains("item");
    bool hasTag  = obj.contains("tag");
    if (hasItem && obj["item"].is_string()) {
        std::string id = obj["item"].get<std::string>();
        if (!id.empty()) out.push_back({false, std::move(id)});
    }
    if (hasTag && obj["tag"].is_string()) {
        std::string id = obj["tag"].get<std::string>();
        if (!id.empty()) out.push_back({true, std::move(id)});
    }
}

void loadFilterArray(
    nlohmann::json const&                          array,
    std::set<ResourceId>&                          literals,
    std::vector<std::string>&                      regexText,
    std::vector<std::regex>&                       regexes,
    std::function<void(std::string const&)> const& warn
) {
    if (!array.is_array()) throw ParseError("recipe filter list must be an array");
    for (auto const& element : array) {
        if (!element.is_string()) throw ParseError("invalid recipe filter entry");
        std::string entry = element.get<std::string>();
        if (entry.empty()) continue;
        if (entry.front() == '^') {
            try {
                regexes.emplace_back(entry, std::regex::ECMAScript);
                regexText.push_back(std::move(entry));
            } catch (std::regex_error const& e) {
                if (warn) warn("Failed to parse regex filter '" + entry + "': " + e.what());
            }
        } else if (auto id = ResourceId::parse(entry)) {
            literals.insert(*id);
        }
    }
}

TabIconSpec parseTabIcon(nlohmann::json const& obj) {
    TabIconSpec icon;
    if (!obj.is_object()) return icon;
    if (auto it = obj.find("item"); it != obj.end() && it->is_string()) {
        icon.item = it->get<std::string>();
    }
    if (auto nbtIt = obj.find("nbt"); nbtIt != obj.end() && nbtIt->is_object()) {
        icon.identity = itemIdentity(*nbtIt);
    }
    return icon;
}

} // namespace

ResourceId WorkbenchRecipe::effectiveGroup(GunPackRegistry const& packs) const {
    static ResourceId const EmptyTab{"tacz", "empty"};
    if (result.group && *result.group != EmptyTab) return *result.group;
    switch (result.kind) {
    case RecipeResultKind::Gun: {
        if (auto const* g = packs.gun(result.id)) {
            if (auto id = parseQualifiedId(g->index.type, "tacz")) return *id;
        }
        return EmptyTab;
    }
    case RecipeResultKind::Ammo:
        return ResourceId{"tacz", "ammo"};
    case RecipeResultKind::Attachment: {
        if (auto const* a = packs.attachment(result.id)) {
            if (auto id = parseQualifiedId(toLowerAscii(a->index.type), "tacz")) return *id;
        }
        return EmptyTab;
    }
    case RecipeResultKind::Custom:
        return ResourceId{"tacz", "misc"};
    }
    return EmptyTab;
}

void RecipeFilter::merge(RecipeFilter const& other) {
    whitelistLiterals.insert(other.whitelistLiterals.begin(), other.whitelistLiterals.end());
    for (auto const& text : other.whitelistRegexText) {
        whitelistRegexText.push_back(text);
        whitelistRegexes.emplace_back(text, std::regex::ECMAScript);
    }
    blacklistLiterals.insert(other.blacklistLiterals.begin(), other.blacklistLiterals.end());
    for (auto const& text : other.blacklistRegexText) {
        blacklistRegexText.push_back(text);
        blacklistRegexes.emplace_back(text, std::regex::ECMAScript);
    }
}

bool RecipeFilter::contains(ResourceId const& id) const {
    std::string const full = id.toString();
    bool allowed = !hasWhitelist();
    if (!allowed) {
        if (whitelistLiterals.contains(id)) {
            allowed = true;
        } else {
            for (auto const& rx : whitelistRegexes) {
                if (std::regex_match(full, rx)) {
                    allowed = true;
                    break;
                }
            }
        }
    }
    if (allowed) {
        if (blacklistLiterals.contains(id)) {
            allowed = false;
        } else {
            for (auto const& rx : blacklistRegexes) {
                if (std::regex_match(full, rx)) {
                    allowed = false;
                    break;
                }
            }
        }
    }
    return allowed;
}

std::vector<WorkbenchTabConfig> const& defaultWorkbenchTabs() {
    static std::vector<WorkbenchTabConfig> const tabs = {
        {{"tacz", "ammo"}, "tacz.type.ammo.name", {"tacz:ammo", ItemIdentity{ItemKind::Ammo, {"tacz", "762x39"}}}},
        {{"tacz", "pistol"}, "tacz.type.pistol.name", {"tacz:modern_kinetic_gun", ItemIdentity{ItemKind::Gun, {"tacz", "glock_17"}}}},
        {{"tacz", "sniper"}, "tacz.type.sniper.name", {"tacz:modern_kinetic_gun", ItemIdentity{ItemKind::Gun, {"tacz", "ai_awp"}}}},
        {{"tacz", "dmr"}, "tacz.type.dmr.name", {"tacz:modern_kinetic_gun", ItemIdentity{ItemKind::Gun, {"tacz", "mk14"}}}},
        {{"tacz", "rifle"}, "tacz.type.rifle.name", {"tacz:modern_kinetic_gun", ItemIdentity{ItemKind::Gun, {"tacz", "ak47"}}}},
        {{"tacz", "shotgun"}, "tacz.type.shotgun.name", {"tacz:modern_kinetic_gun", ItemIdentity{ItemKind::Gun, {"tacz", "db_short"}}}},
        {{"tacz", "smg"}, "tacz.type.smg.name", {"tacz:modern_kinetic_gun", ItemIdentity{ItemKind::Gun, {"tacz", "hk_mp5a5"}}}},
        {{"tacz", "rpg"}, "tacz.type.rpg.name", {"tacz:modern_kinetic_gun", ItemIdentity{ItemKind::Gun, {"tacz", "rpg7"}}}},
        {{"tacz", "mg"}, "tacz.type.mg.name", {"tacz:modern_kinetic_gun", ItemIdentity{ItemKind::Gun, {"tacz", "m249"}}}},
        {{"tacz", "scope"}, "tacz.type.scope.name", {"tacz:attachment", ItemIdentity{ItemKind::Attachment, {"tacz", "scope_acog_ta31"}}}},
        {{"tacz", "muzzle"}, "tacz.type.muzzle.name", {"tacz:attachment", ItemIdentity{ItemKind::Attachment, {"tacz", "muzzle_compensator_trident"}}}},
        {{"tacz", "stock"}, "tacz.type.stock.name", {"tacz:attachment", ItemIdentity{ItemKind::Attachment, {"tacz", "stock_militech_b5"}}}},
        {{"tacz", "grip"}, "tacz.type.grip.name", {"tacz:attachment", ItemIdentity{ItemKind::Attachment, {"tacz", "grip_magpul_afg_2"}}}},
        {{"tacz", "extended_mag"}, "tacz.type.extended_mag.name", {"tacz:attachment", ItemIdentity{ItemKind::Attachment, {"tacz", "extended_mag_3"}}}},
        {{"tacz", "laser"}, "tacz.type.laser.name", {"tacz:attachment", ItemIdentity{ItemKind::Attachment, {"tacz", "laser_compact"}}}},
        {{"tacz", "misc"}, "tacz.type.misc.name", {"tacz:gun_smith_table", std::nullopt}},
    };
    return tabs;
}

std::optional<WorkbenchRecipe>
parseWorkbenchRecipe(ResourceId const& id, nlohmann::json const& json, std::string packName) {
    if (!json.is_object()) throw ParseError("recipe must be an object");
    auto typeIt = json.find("type");
    if (typeIt == json.end() || !typeIt->is_string() || typeIt->get<std::string>() != WorkbenchRecipeType) {
        return std::nullopt;
    }

    WorkbenchRecipe recipe;
    recipe.id       = id;
    recipe.packName = std::move(packName);

    auto matIt = json.find("materials");
    if (matIt == json.end() || !matIt->is_array()) {
        throw ParseError("workbench recipe missing 'materials' array");
    }
    for (auto const& matJson : *matIt) {
        if (!matJson.is_object()) throw ParseError("recipe material entry must be an object");
        auto itemIt = matJson.find("item");
        if (itemIt == matJson.end()) throw ParseError("recipe material missing 'item'");
        RecipeMaterial mat;
        if (itemIt->is_object()) {
            parseIngredientEntry(*itemIt, mat.options);
        } else if (itemIt->is_array()) {
            for (auto const& sub : *itemIt) parseIngredientEntry(sub, mat.options);
        } else {
            throw ParseError("recipe material 'item' must be an object or array");
        }
        if (mat.options.empty()) throw ParseError("recipe material has no item or tag option");
        if (auto cntIt = matJson.find("count"); cntIt != matJson.end()) {
            if (!cntIt->is_number_integer()) throw ParseError("recipe material 'count' must be an integer");
            mat.count = std::max(1, cntIt->get<int>());
        }
        recipe.materials.push_back(std::move(mat));
    }

    auto resIt = json.find("result");
    if (resIt == json.end() || !resIt->is_object()) {
        throw ParseError("workbench recipe missing 'result' object");
    }
    auto const& resObj  = *resIt;
    auto        rTypeIt = resObj.find("type");
    if (rTypeIt == resObj.end() || !rTypeIt->is_string()) {
        throw ParseError("recipe result missing 'type'");
    }
    std::string const resType = rTypeIt->get<std::string>();
    if (auto cntIt = resObj.find("count"); cntIt != resObj.end()) {
        if (!cntIt->is_number_integer()) throw ParseError("recipe result 'count' must be an integer");
        recipe.result.count = std::max(1, cntIt->get<int>());
    }
    if (auto grpIt = resObj.find("group"); grpIt != resObj.end() && grpIt->is_string()) {
        recipe.result.group = parseQualifiedId(grpIt->get<std::string>(), "tacz");
    }
    if (auto nbtIt = resObj.find("nbt"); nbtIt != resObj.end() && !nbtIt->is_null()) {
        if (nbtIt->is_object()) {
            recipe.result.nbt = *nbtIt;
        } else if (nbtIt->is_string()) {
            // Optional JSON-formatted NBT string
            try {
                auto parsed = parseJsonText(nbtIt->get<std::string>());
                if (parsed.is_object()) recipe.result.nbt = std::move(parsed);
            } catch (...) {}
        }
    }

    if (resType == "gun" || resType == "ammo" || resType == "attachment") {
        auto idIt = resObj.find("id");
        if (idIt == resObj.end() || !idIt->is_string()) {
            throw ParseError("recipe result missing 'id'");
        }
        auto parsedId = ResourceId::parse(idIt->get<std::string>());
        if (!parsedId) throw ParseError("invalid recipe result id: " + idIt->get<std::string>());
        recipe.result.id = *parsedId;
        if (resType == "gun") {
            recipe.result.kind = RecipeResultKind::Gun;
            if (auto acIt = resObj.find("ammo_count"); acIt != resObj.end()) {
                if (!acIt->is_number_integer()) throw ParseError("gun result 'ammo_count' must be an integer");
                recipe.result.ammoCount = std::max(0, acIt->get<int>());
            }
            if (auto attIt = resObj.find("attachments"); attIt != resObj.end() && attIt->is_object()) {
                for (auto const& [slotKey, attVal] : attIt->items()) {
                    if (!attVal.is_string()) continue;
                    auto slotConst = attachmentSlotConstant(slotKey);
                    auto attId     = ResourceId::parse(attVal.get<std::string>());
                    if (slotConst && attId) recipe.result.attachments.emplace(*slotConst, *attId);
                }
            }
        } else if (resType == "ammo") {
            recipe.result.kind = RecipeResultKind::Ammo;
        } else {
            recipe.result.kind = RecipeResultKind::Attachment;
        }
    } else if (resType == "custom") {
        recipe.result.kind = RecipeResultKind::Custom;
        auto itemObjIt     = resObj.find("item");
        if (itemObjIt == resObj.end() || !itemObjIt->is_object()) {
            throw ParseError("custom recipe result missing 'item' object");
        }
        recipe.result.customItem = *itemObjIt;
        auto itemIdIt            = itemObjIt->find("item");
        if (itemIdIt == itemObjIt->end() || !itemIdIt->is_string()) {
            throw ParseError("custom recipe result 'item' missing 'item' id");
        }
        auto parsedId = parseQualifiedId(itemIdIt->get<std::string>(), "minecraft");
        if (!parsedId) throw ParseError("invalid custom recipe item id");
        recipe.result.id = *parsedId;
        if (auto cIt = itemObjIt->find("count"); cIt != itemObjIt->end() && cIt->is_number_integer()) {
            recipe.result.count = std::max(1, cIt->get<int>());
        }
        if (auto nIt = itemObjIt->find("nbt"); nIt != itemObjIt->end() && nIt->is_object() && !recipe.result.nbt) {
            recipe.result.nbt = *nIt;
        }
    } else {
        return std::nullopt;
    }

    return recipe;
}

RecipeFilter parseRecipeFilter(
    nlohmann::json const&                          json,
    std::function<void(std::string const&)> const& warn
) {
    if (!json.is_object()) throw ParseError("recipe filter must be an object");
    RecipeFilter filter;
    if (auto it = json.find("whitelist"); it != json.end() && !it->is_null()) {
        loadFilterArray(*it, filter.whitelistLiterals, filter.whitelistRegexText, filter.whitelistRegexes, warn);
    }
    if (auto it = json.find("blacklist"); it != json.end() && !it->is_null()) {
        loadFilterArray(*it, filter.blacklistLiterals, filter.blacklistRegexText, filter.blacklistRegexes, warn);
    }
    return filter;
}

BlockIndexData parseBlockIndex(nlohmann::json const& json) {
    if (!json.is_object()) throw ParseError("block index must be an object");
    BlockIndexData out;
    if (auto it = json.find("name"); it != json.end() && it->is_string()) out.name = it->get<std::string>();
    if (auto it = json.find("display"); it != json.end() && it->is_string()) {
        out.display = ResourceId::parse(it->get<std::string>());
    }
    if (auto it = json.find("data"); it != json.end() && it->is_string()) {
        out.data = ResourceId::parse(it->get<std::string>());
    }
    if (auto it = json.find("id"); it != json.end() && it->is_string()) {
        if (auto id = ResourceId::parse(it->get<std::string>())) out.id = *id;
    }
    if (auto it = json.find("stack_size"); it != json.end() && it->is_number_integer()) {
        out.stackSize = std::max(1, it->get<int>());
    }
    if (auto it = json.find("sort"); it != json.end() && it->is_number_integer()) {
        out.sort = std::clamp(it->get<int>(), 0, 65536);
    }
    if (auto it = json.find("tooltip"); it != json.end() && it->is_string()) {
        out.tooltip = it->get<std::string>();
    }
    return out;
}

BlockData parseBlockData(nlohmann::json const& json) {
    if (!json.is_object()) throw ParseError("block data must be an object");
    BlockData out;
    if (auto it = json.find("filter"); it != json.end() && it->is_string()) {
        if (auto id = ResourceId::parse(it->get<std::string>())) out.filter = *id;
    }
    if (auto it = json.find("tabs"); it != json.end() && it->is_array()) {
        for (auto const& tabJson : *it) {
            if (!tabJson.is_object()) throw ParseError("block data tab must be an object");
            auto idIt = tabJson.find("id");
            if (idIt == tabJson.end() || !idIt->is_string()) throw ParseError("block data tab missing 'id'");
            auto tabId = parseQualifiedId(idIt->get<std::string>(), "tacz");
            if (!tabId) throw ParseError("invalid tab id");
            WorkbenchTabConfig tab;
            tab.id = *tabId;
            if (auto nIt = tabJson.find("name"); nIt != tabJson.end() && nIt->is_string()) {
                tab.name = nIt->get<std::string>();
            }
            if (auto icIt = tabJson.find("icon"); icIt != tabJson.end() && icIt->is_object()) {
                tab.icon = parseTabIcon(*icIt);
            }
            out.tabs.push_back(std::move(tab));
        }
    }
    return out;
}

PackInfo parsePackInfo(nlohmann::json const& json) {
    if (!json.is_object()) throw ParseError("gunpack_info must be an object");
    PackInfo info;
    if (auto it = json.find("version"); it != json.end() && it->is_string()) info.version = it->get<std::string>();
    if (auto it = json.find("name"); it != json.end() && it->is_string()) info.name = it->get<std::string>();
    if (auto it = json.find("desc"); it != json.end() && it->is_string()) info.desc = it->get<std::string>();
    if (auto it = json.find("license"); it != json.end() && it->is_string()) info.license = it->get<std::string>();
    if (auto it = json.find("date"); it != json.end() && it->is_string()) info.date = it->get<std::string>();
    if (auto it = json.find("url"); it != json.end() && it->is_string()) info.url = it->get<std::string>();
    if (auto it = json.find("logo"); it != json.end() && it->is_string()) info.logo = it->get<std::string>();
    if (auto it = json.find("authors"); it != json.end() && it->is_array()) {
        for (auto const& a : *it) {
            if (a.is_string()) info.authors.push_back(a.get<std::string>());
        }
    }
    return info;
}

} // namespace tacz::pack
