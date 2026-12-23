#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include "gun/AttachmentRules.h"
#include "gun/InstalledAttachments.h"
#include "pack/GunData.h"

namespace tacz::pack {

/// Returns installed slots filled with built-in display_attachment fallbacks for empty slots.
inline gun::InstalledAttachments effectiveAttachments(
    GunData const&                   data,
    gun::InstalledAttachments const& installed
) {
    gun::InstalledAttachments out = installed;
    for (size_t i = 0; i < out.size(); ++i) {
        if ((out[i].empty() || out[i] == gun::EmptyAttachment) && data.builtInAttachments[i]
            && data.builtInAttachments[i]->displayAttachment) {
            out[i] = data.builtInAttachments[i]->displayAttachment->toString();
        }
    }
    return out;
}

inline bool isAllowedVirtualOem(GunData const& data, ResourceId const& attachmentId, size_t slot) {
    if (slot >= data.builtInAttachments.size() || !data.builtInAttachments[slot]) return false;
    auto const& list = data.builtInAttachments[slot]->attachments;
    return std::find(list.begin(), list.end(), attachmentId) != list.end();
}

inline bool shouldShowVirtualOemIcon(GunData const& data, ResourceId const& attachmentId, size_t slot) {
    if (!isAllowedVirtualOem(data, attachmentId, slot)) return false;
    auto const& spec = *data.builtInAttachments[slot];
    if (!spec.showIcon) return false;
    return !spec.displayAttachment || *spec.displayAttachment != attachmentId;
}

} // namespace tacz::pack
