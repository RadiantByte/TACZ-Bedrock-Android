#pragma once

#include <algorithm>
#include <map>
#include "gun/AllowAttachment.h"

// Attachment variants, a port of Java CommonAttachmentVariantIndex.appliesTo and VariantHelper.
// The chosen variant is a string on the attachment stack's tag ("Variant"); once the attachment is
// installed it lives at gun root "Attachment<TYPE>" / "tag" / "Variant". Absent = the standard look.
namespace tacz::gun::variant {

struct Variant {
    std::vector<std::string> targets, targetTags; // normalized attachment ids / ordinary tag ids
    int sort = 0;
};
using Table = std::map<std::string, Variant>; // normalized "ns:path" ids
inline constexpr std::string_view StoreKey = "Variant";

// appliesTo: listed in targets, or inside one of target_tags (recursive tag expansion).
inline bool appliesTo(Variant const& variant, std::string_view attachmentId, AttachmentTagTable const& tags,
                      AttachmentExpansionLimits limits = {}) {
    auto attachment = parseAttachmentId(attachmentId);
    if (!attachment) return false;
    if (std::find(variant.targets.begin(), variant.targets.end(), *attachment) != variant.targets.end()) return true;
    for (auto const& tag : variant.targetTags) if (tagContains(tag, *attachment, tags, limits)) return true;
    return false;
}

// Variants of one attachment, ordered by "sort" (Java sorts a HashMap stream; ties here keep id order).
inline std::vector<std::string> variantsFor(Table const& variants, std::string_view attachmentId, AttachmentTagTable const& tags) {
    std::vector<std::string> out;
    for (auto const& [id, variant] : variants) if (appliesTo(variant, attachmentId, tags)) out.push_back(id);
    std::stable_sort(out.begin(), out.end(), [&](auto const& a, auto const& b) { return variants.at(a).sort < variants.at(b).sort; });
    return out;
}

// VariantHelper.getVariant on the installed attachment of this slot type; nullopt = standard.
inline std::optional<std::string> stored(NbtReader const& read, std::string_view type) {
    if (!read) return std::nullopt;
    std::string key = "Attachment" + std::string(type);
    std::vector<std::string> path{key, "tag"};
    if (read({}, key, 0) != 10 || read({key}, "tag", 0) != 10 || read(path, std::string(StoreKey), 0) != 8) return std::nullopt;
    auto value = read(path, std::string(StoreKey), 1);
    if (!value.is_string()) return std::nullopt;
    return parseAttachmentId(value.get_ref<std::string const&>());
}

} // namespace tacz::gun::variant
