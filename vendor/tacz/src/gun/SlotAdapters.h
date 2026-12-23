#pragma once

#include <algorithm>
#include <map>
#include <unordered_set>
#include "gun/AllowAttachment.h"

// Slot adapters, a port of Java SlotAdapterHelper and CommonSlotAdapterIndex.allowsAttachment.
// The adapter selected for a slot is stored on the gun as gun root "SlotAdapters" / <TYPE> (string id).
// A selected adapter that the gun's allow list still offers REPLACES the gun's own allow list for that
// slot: only what the adapter allows can be installed there. Selecting or clearing an adapter never
// unloads anything; it is refused while the installed attachment would no longer be allowed.
namespace tacz::gun::adapter {

struct Adapter {
    std::string slot; // AttachmentType constant, never NONE
    std::vector<std::string> allowed; // allowed_attachments; "#tag" entries expand like tags
};
using Table = std::map<std::string, Adapter>; // normalized "ns:path" ids
inline constexpr std::string_view TagPathPrefix = "adapter/";
inline constexpr std::string_view StoreKey = "SlotAdapters";

// Adapters exist for the six refit slots only (Java: slot != NONE).
inline bool slotType(std::string_view type) {
    for (size_t i = 0; i + 1 < AttachmentTypes.size(); ++i) if (type == AttachmentTypes[i].constant) return true;
    return false;
}

inline std::optional<std::string> parseTag(std::string const& value) {
    if (!value.starts_with('#')) return std::nullopt;
    return parseAttachmentId(std::string_view(value).substr(1));
}

// CommonSlotAdapterIndex.allowsAttachment.
inline bool allows(Adapter const& adapter, std::string_view attachmentId, AttachmentTagTable const& tags,
                   AttachmentExpansionLimits limits = {}) {
    auto attachment = parseAttachmentId(attachmentId);
    if (!attachment) return false;
    for (auto const& value : adapter.allowed) {
        if (value.starts_with('#')) {
            if (tagContains(std::string_view(value).substr(1), *attachment, tags, limits)) return true;
            continue;
        }
        auto id = parseAttachmentId(value);
        if (id && *id == *attachment) return true;
    }
    return false;
}

namespace detail {
inline bool expand(std::string const& tagId, std::string_view type, AttachmentTagTable const& tags, Table const& adapters,
                   std::unordered_set<std::string>& visited, std::vector<std::string>& out, size_t depth, size_t& examined,
                   AttachmentExpansionLimits const& limits) {
    if (!visited.insert(tagId).second) return true;
    if (depth > limits.maxDepth) return false;
    auto content = tags.find(tagId);
    if (content == tags.end() || reservedGunRootTag(tagId)) return true;
    for (auto const& value : content->second) {
        if (examined++ >= limits.maxEntries) return false;
        if (auto nested = parseTag(value)) {
            if (!expand(*nested, type, tags, adapters, visited, out, depth + 1, examined, limits)) return false;
            continue;
        }
        auto id = parseAttachmentId(value);
        if (!id || std::find(out.begin(), out.end(), *id) != out.end()) continue;
        auto found = adapters.find(*id);
        if (found != adapters.end() && found->second.slot == type) out.push_back(*id);
    }
    return true;
}
}

// SlotAdapterHelper.getAvailableSlotAdapters: adapters of this slot type reachable from the gun's allow
// list through "#ns:adapter/..." tags, in tag order (Java does not sort them by "sort"). Limits fail closed.
inline std::vector<std::string> available(std::string_view gunId, std::string_view type, AttachmentTagTable const& tags,
                                          Table const& adapters, AttachmentExpansionLimits limits = {}) {
    std::vector<std::string> out;
    auto gun = parseAttachmentId(gunId);
    if (!gun || !slotType(type) || gun->back() == ':') return out;
    auto root = tags.find(*attachmentAllowKey(*gun));
    if (root == tags.end() || root->second.empty()) return out;
    std::unordered_set<std::string> visited;
    size_t examined = 0;
    for (auto const& value : root->second) {
        if (examined++ >= limits.maxEntries) return {};
        auto tag = parseTag(value);
        if (!tag || !std::string_view(*tag).substr(tag->find(':') + 1).starts_with(TagPathPrefix)) continue;
        if (!detail::expand(*tag, type, tags, adapters, visited, out, 0, examined, limits)) return {};
    }
    return out;
}

// SlotAdapterHelper.getSlotAdapter: the stored selection, whether or not it is still available.
inline std::optional<std::string> stored(NbtReader const& read, std::string_view type) {
    if (!read || !slotType(type)) return std::nullopt;
    std::string key(type);
    std::vector<std::string> path{std::string(StoreKey)};
    if (read({}, std::string(StoreKey), 0) != 10 || read(path, key, 0) != 8) return std::nullopt;
    auto value = read(path, key, 1);
    if (!value.is_string()) return std::nullopt;
    return parseAttachmentId(value.get_ref<std::string const&>());
}

// getSelectedAvailableSlotAdapter: the stored selection only while the gun still offers it.
inline std::optional<std::string> selected(std::optional<std::string> const& storedId, std::vector<std::string> const& availableIds) {
    if (!storedId || std::find(availableIds.begin(), availableIds.end(), *storedId) == availableIds.end()) return std::nullopt;
    return storedId;
}

inline std::optional<std::string> selectedFor(std::string_view gunId, std::string_view type, NbtReader const& read,
                                              AttachmentTagTable const& tags, Table const& adapters) {
    return selected(stored(read, type), available(gunId, type, tags, adapters));
}

// SlotAdapterHelper.allowsAttachment (the slot type's own allow-type check stays with the caller).
inline bool allowsAttachment(std::string_view gunId, std::string_view type, std::string_view attachmentId,
                             NbtReader const& read, AttachmentTagTable const& tags, Table const& adapters) {
    auto gun = parseAttachmentId(gunId), attachment = parseAttachmentId(attachmentId);
    if (!gun || !attachment || !slotType(type)) return false;
    auto chosen = selectedFor(*gun, type, read, tags, adapters);
    if (!chosen) return allowsDirectAttachment(*gun, *attachment, tags);
    auto found = adapters.find(*chosen);
    return found != adapters.end() && allows(found->second, *attachment, tags);
}

// getEffectiveSlotAdapter: the selected adapter, only if it allows this very attachment (what the renderer shows).
inline std::optional<std::string> effective(std::string_view gunId, std::string_view type, std::string_view attachmentId,
                                            NbtReader const& read, AttachmentTagTable const& tags, Table const& adapters) {
    auto chosen = selectedFor(gunId, type, read, tags, adapters);
    if (!chosen) return std::nullopt;
    auto found = adapters.find(*chosen);
    if (found == adapters.end() || !allows(found->second, attachmentId, tags)) return std::nullopt;
    return chosen;
}

// The AdapterAllow hook of allowAttachment(): nullopt = no selected adapter, else the adapter decides alone.
// Captures the tag and adapter tables by reference; they must outlive the returned function.
inline AdapterAllow makeAdapterAllow(NbtReader read, AttachmentTagTable const& tags, Table const& adapters) {
    return [read = std::move(read), &tags, &adapters](std::string_view gun, std::string_view type,
                                                      std::string_view attachment) -> std::optional<bool> {
        auto chosen = selectedFor(gun, type, read, tags, adapters);
        if (!chosen) return std::nullopt;
        auto found = adapters.find(*chosen);
        return found != adapters.end() && allows(found->second, attachment, tags);
    };
}

} // namespace tacz::gun::adapter
