#pragma once

#include <cctype>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "gun/WorkbenchCraft.h"

namespace tacz::gun::configlist {

template <class TagCheckFn>
inline bool invokeTagCheck(TagCheckFn const& fn, std::string_view tag) {
    if constexpr (std::is_convertible_v<TagCheckFn const&, bool>) {
        if (!fn) return false;
    }
    return static_cast<bool>(fn(tag));
}

inline std::string trimAscii(std::string_view text) {
    size_t first = 0;
    while (first < text.size() && std::isspace(static_cast<unsigned char>(text[first]))) ++first;
    size_t last = text.size();
    while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1]))) --last;
    return std::string(text.substr(first, last - first));
}

inline std::string toLowerAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

inline std::string normalizeId(std::string_view raw) {
    std::string trimmed = toLowerAscii(trimAscii(raw));
    if (trimmed.empty() || trimmed.front() == '#') return {};
    if (trimmed.find(':') == std::string::npos) {
        trimmed.insert(0, "minecraft:");
    }
    return trimmed;
}

inline std::string normalizeTag(std::string_view raw) {
    std::string trimmed = toLowerAscii(trimAscii(raw));
    if (trimmed.empty() || trimmed.front() != '#') return {};
    trimmed.erase(trimmed.begin());
    if (trimmed.empty()) return {};
    if (trimmed.find(':') == std::string::npos) {
        trimmed.insert(0, "minecraft:");
    }
    return trimmed;
}

template <class TagCheckFn>
inline bool matchesBlockList(
    std::string_view                rawBlockId,
    TagCheckFn const&               hasNativeTag,
    std::vector<std::string> const& entries
) {
    std::string const normId = normalizeId(rawBlockId);
    if (normId.empty()) return false;
    auto const        colon  = normId.find(':');
    std::string_view  path   = colon == std::string::npos ? std::string_view(normId) : std::string_view(normId).substr(colon + 1);
    bool const        isPane = (path == "glass_pane" || path == "hard_glass_pane" || path.ends_with("_stained_glass_pane"));
    auto              native = [&](std::string_view tag) -> bool {
        return invokeTagCheck(hasNativeTag, tag);
    };

    for (auto const& rawEntry : entries) {
        std::string const trimmed = trimAscii(rawEntry);
        if (trimmed.empty()) continue;
        if (trimmed.front() != '#') {
            if (normalizeId(trimmed) == normId) return true;
            continue;
        }
        std::string const tag = normalizeTag(trimmed);
        if (tag.empty()) continue;

        if (tag == "forge:glass" || tag == "forge:glass/colorless" || tag == "c:glass" || tag == "c:glass_blocks") {
            if (!isPane && (native("glass") || path == "glass" || path == "tinted_glass"
                            || path == "hard_glass" || path.ends_with("_stained_glass"))) {
                return true;
            }
        } else if (tag == "forge:glass_panes" || tag == "forge:glass_panes/colorless" || tag == "c:glass_panes") {
            if (isPane) return true;
        } else if (tag == "minecraft:fences" || tag == "forge:fences" || tag == "c:fences") {
            if (native("has_fence_connections") || path == "fence" || path == "nether_brick_fence"
                || path.ends_with("_fence")) {
                return true;
            }
        } else if (tag == "minecraft:fence_gates" || tag == "forge:fence_gates" || tag == "c:fence_gates") {
            if (path == "fence_gate" || path.ends_with("_fence_gate")) return true;
        } else if (tag == "minecraft:leaves" || tag == "forge:leaves" || tag == "c:leaves") {
            if (native("leaves") || path.find("leaves") != std::string_view::npos) return true;
        } else if (tag == "minecraft:wooden_doors" || tag == "minecraft:doors") {
            if (path.ends_with("_door") && (tag != "minecraft:wooden_doors" || path != "iron_door")) return true;
        } else if (tag == "minecraft:wooden_trapdoors" || tag == "minecraft:trapdoors") {
            if ((native("trapdoors") || path == "trapdoor" || path.ends_with("_trapdoor"))
                && (tag != "minecraft:wooden_trapdoors" || path != "iron_trapdoor")) {
                return true;
            }
        } else if (tag == "minecraft:buttons") {
            if (path.ends_with("_button")) return true;
        } else if (tag == "minecraft:signs" || tag == "minecraft:all_hanging_signs") {
            if (native("text_sign") || path.ends_with("_sign") || path.ends_with("_hanging_sign")) return true;
        } else if (tag == "minecraft:beds") {
            if (path == "bed" || path.ends_with("_bed")) return true;
        } else if (tag == "minecraft:anvil") {
            if (path == "anvil") return true;
        } else if (tag == "minecraft:shulker_boxes") {
            if (path == "shulker_box" || path == "undyed_shulker_box" || path.ends_with("_shulker_box")) return true;
        } else if (tag == "minecraft:wool") {
            if (path == "wool" || path.ends_with("_wool")) return true;
        } else if (tag == "minecraft:planks") {
            if (native("wood") || path == "planks" || path.ends_with("_planks")) return true;
        } else if (tag == "minecraft:logs" || tag == "minecraft:logs_that_burn") {
            if (native("log") || path == "log" || path == "log2" || path.ends_with("_log") || path.ends_with("_stem")) {
                return true;
            }
        } else if (tag == "minecraft:ice") {
            if (path == "ice" || path == "packed_ice" || path == "blue_ice" || path == "frosted_ice") return true;
        } else if (tag == "minecraft:snow") {
            if (native("snow") || path == "snow" || path == "snow_layer" || path == "powder_snow") return true;
        } else if (tag == "minecraft:sand") {
            if (native("sand") || path == "sand" || path == "red_sand") return true;
        }

        if (native(tag)) return true;
        if (std::string_view(tag).starts_with("minecraft:") && native(std::string_view(tag).substr(10))) {
            return true;
        }
        if (std::string_view(tag).starts_with("family:") && native(std::string_view(tag).substr(7))) {
            return true;
        }
    }
    return false;
}

template <class TagCheckFn>
inline bool matchesItemList(
    std::string_view                rawItemId,
    TagCheckFn const&               hasNativeTag,
    std::vector<std::string> const& entries
) {
    std::string const normId = normalizeId(rawItemId);
    if (normId.empty()) return false;
    auto native = [&](std::string_view tag) -> bool {
        return invokeTagCheck(hasNativeTag, tag);
    };

    for (auto const& rawEntry : entries) {
        std::string const trimmed = trimAscii(rawEntry);
        if (trimmed.empty()) continue;
        if (trimmed.front() != '#') {
            if (normalizeId(trimmed) == normId) return true;
            continue;
        }
        std::string const tag = normalizeTag(trimmed);
        if (tag.empty()) continue;

        auto resolved = workbench::resolveTag(trimmed);
        if (resolved.nativeTag && native(*resolved.nativeTag)) return true;
        for (auto const& item : resolved.items) {
            if (normalizeId(item) == normId) return true;
        }
        if (native(tag)) return true;
        if (std::string_view(tag).starts_with("minecraft:") && native(std::string_view(tag).substr(10))) {
            return true;
        }
        if (std::string_view(tag).starts_with("family:") && native(std::string_view(tag).substr(7))) {
            return true;
        }
    }
    return false;
}

template <class TagCheckFn>
inline bool matchesEntityList(
    std::string_view                rawEntityId,
    TagCheckFn const&               hasFamilyOrTag,
    std::vector<std::string> const& entries
) {
    std::string const normId = normalizeId(rawEntityId);
    if (normId.empty()) return false;
    auto native = [&](std::string_view tag) -> bool {
        return invokeTagCheck(hasFamilyOrTag, tag);
    };

    for (auto const& rawEntry : entries) {
        std::string const trimmed = trimAscii(rawEntry);
        if (trimmed.empty()) continue;
        if (trimmed.front() != '#') {
            if (normalizeId(trimmed) == normId) return true;
            continue;
        }
        std::string const tag = normalizeTag(trimmed);
        if (tag.empty()) continue;
        if (native(tag)) return true;
        if (std::string_view(tag).starts_with("minecraft:") && native(std::string_view(tag).substr(10))) {
            return true;
        }
        if (std::string_view(tag).starts_with("family:") && native(std::string_view(tag).substr(7))) {
            return true;
        }
    }
    return false;
}

} // namespace tacz::gun::configlist
