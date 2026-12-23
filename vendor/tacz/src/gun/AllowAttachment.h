#pragma once

#include "gun/AttachmentRules.h"
#include <map>
#include <unordered_set>

namespace tacz::gun {

using AttachmentTagTable = std::map<std::string, std::vector<std::string>>;
// nullopt: no selected adapter; bool: selected adapter's authoritative result.
using AdapterAllow = std::function<std::optional<bool>(std::string_view, std::string_view, std::string_view)>;
struct AttachmentExpansionLimits {
    size_t maxDepth = 64;
    size_t maxEntries = 4096;
};

inline bool allowAttachmentType(AllowedAttachmentTypes const* allowed, std::string_view type) {
    if (!allowed) return false;
    for (auto const& names : AttachmentTypes) {
        if (type != names.constant) continue;
        for (auto const& raw : *allowed)
            if (raw && (*raw == names.constant || *raw == names.serialized)) return true;
    }
    return false;
}

inline std::optional<std::string> attachmentAllowKey(std::string_view gunId) {
    auto id = parseAttachmentId(gunId);
    if (!id) return std::nullopt;
    auto colon = id->find(':');
    return id->substr(0, colon + 1) + "allow_attachments/" + id->substr(colon + 1);
}

// Reserved gun roots belong to a separate Java map, never ordinary tags.
inline bool reservedGunRootTag(std::string const& normalizedTag) {
    auto path = std::string_view(normalizedTag).substr(normalizedTag.find(':') + 1);
    return path.starts_with("allow_attachments/") && path.size() > 18;
}

// Java AllowAttachmentTagMatcher.expand: rootTag (matchTag) is visited before expansion, a gun
// allow list (match) has none. Limits fail the whole query closed.
inline bool expandContains(std::vector<std::string> const& rootEntries, std::string const* rootTag,
                           std::string const& attachment, AttachmentTagTable const& tags,
                           AttachmentExpansionLimits limits = {}) {
    struct Frame { std::vector<std::string> const* entries; size_t index, depth; };
    std::vector<Frame> pending{{&rootEntries, 0, 0}};
    std::unordered_set<std::string> visited;
    if (rootTag) visited.insert(*rootTag);
    size_t examined = 0;
    bool matched = false;
    while (!pending.empty()) {
        auto& frame = pending.back();
        if (frame.index == frame.entries->size()) { pending.pop_back(); continue; }
        if (examined == limits.maxEntries) return false; // Whole query fails closed.
        ++examined;
        auto const& entry = (*frame.entries)[frame.index++];
        if (!entry.starts_with('#')) {
            auto id = parseAttachmentId(entry);
            if (id && *id == attachment) matched = true;
            continue;
        }
        auto tag = parseAttachmentId(std::string_view(entry).substr(1));
        if (!tag || !visited.insert(*tag).second) continue;
        auto child = tags.find(*tag);
        if (reservedGunRootTag(*tag) || child == tags.end() || child->second.empty()) continue;
        if (frame.depth == limits.maxDepth) return false;
        pending.push_back({&child->second, 0, frame.depth + 1});
    }
    return matched;
}

// Java AllowAttachmentTagMatcher.match on already normalized ids: the gun's allow list.
inline bool allowListContains(std::string const& gun, std::string const& attachment, AttachmentTagTable const& tags,
                              AttachmentExpansionLimits limits = {}) {
    // The manager only creates gun roots for a nonempty suffix (path length > 18).
    if (gun.back() == ':') return false;
    auto root = tags.find(*attachmentAllowKey(gun));
    if (root == tags.end()) return false;
    return expandContains(root->second, nullptr, attachment, tags, limits);
}

// SlotAdapterHelper.allowsDirectAttachment: the gun's own allow list, ignoring any adapter.
inline bool allowsDirectAttachment(std::string_view gunId, std::string_view attachmentId, AttachmentTagTable const& tags,
                                   AttachmentExpansionLimits limits = {}) {
    auto gun = parseAttachmentId(gunId), attachment = parseAttachmentId(attachmentId);
    return gun && attachment && allowListContains(*gun, *attachment, tags, limits);
}

// AllowAttachmentTagMatcher.matchTag: attachment is in the (recursively expanded) ordinary tag.
inline bool tagContains(std::string_view tagId, std::string_view attachmentId, AttachmentTagTable const& tags,
                        AttachmentExpansionLimits limits = {}) {
    auto tag = parseAttachmentId(tagId), attachment = parseAttachmentId(attachmentId);
    if (!tag || !attachment || reservedGunRootTag(*tag)) return false;
    auto root = tags.find(*tag);
    if (root == tags.end() || root->second.empty()) return false;
    return expandContains(root->second, &*tag, *attachment, tags, limits);
}

inline bool allowAttachment(std::string_view gunId, std::string_view attachmentId, std::string_view type,
                            AttachmentTagTable const& tags, AllowedAttachmentTypes const* allowed,
                            AdapterAllow const& adapterAllow = {}, AttachmentExpansionLimits limits = {}) {
    if (type == "NONE" || !allowAttachmentType(allowed, type)) return false;
    auto gun = parseAttachmentId(gunId), attachment = parseAttachmentId(attachmentId);
    if (!gun || !attachment) return false;
    if (adapterAllow) {
        auto answer = adapterAllow(*gun, type, *attachment);
        if (answer) return *answer;
    }
    return allowListContains(*gun, *attachment, tags, limits);
}

} // namespace tacz::gun
