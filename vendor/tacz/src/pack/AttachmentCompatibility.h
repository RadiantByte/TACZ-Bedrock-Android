#pragma once
#include "gun/AllowAttachment.h"
#include "pack/GunPackLoader.h"

namespace tacz::pack {
// Registry stores gun roots without allow_attachments/; the Java rules consume
// the original resource path. Share this conversion between tooltips and commands.
inline gun::AttachmentTagTable attachmentRuleTags(GunPackRegistry const& packs) {
    gun::AttachmentTagTable out;
    for (auto const& [id, entries] : packs.attachmentTags()) out[id.toString()] = entries;
    for (auto const& [id, entries] : packs.allowAttachments())
        out[id.ns + ":allow_attachments/" + id.path] = entries;
    return out;
}
}
