#pragma once
#include "gun/AttachmentExchange.h"

namespace tacz::gun {
inline bool attachmentInventorySlot(int slot,int size) { return slot>=0 && slot<size; }
inline std::optional<std::string> attachmentCommandType(std::string_view raw) {
    std::string upper(raw);
    for (char& c:upper) if (c>='a' && c<='z') c=char(c-'a'+'A');
    for (auto const& names:AttachmentTypes)
        if (upper==names.constant && upper!="NONE") return std::string(names.constant);
    return std::nullopt;
}
inline char const* attachmentRejectionText(AttachmentRejection why) {
    switch (why) {
    case AttachmentRejection::BadSlotIndex: return "Inventory slot out of range (0-based)";
    case AttachmentRejection::NotGun: return "Hold a loaded TACZ gun in your main hand";
    case AttachmentRejection::Locked: return "Gun attachments are locked";
    case AttachmentRejection::NotAttachment: return "Selected slot is not a loaded TACZ attachment";
    case AttachmentRejection::TypeNotAllowed: return "Attachment type is not allowed on this gun";
    case AttachmentRejection::AttachmentNotAllowed: return "Attachment is not allowed on this gun";
    case AttachmentRejection::NoFreeSlot: return "Inventory is full; cannot detach attachment";
    case AttachmentRejection::EmptySlot: return "No attachment installed in this slot";
    case AttachmentRejection::SameInventorySlot: return "Attachment source must differ from main-hand slot";
    case AttachmentRejection::UnknownVariant: return "Unknown attachment variant";
    case AttachmentRejection::VariantNotApplicable: return "Variant does not apply to the installed attachment";
    case AttachmentRejection::AdapterNotAvailable: return "Slot adapter is not available for this gun and slot";
    case AttachmentRejection::AdapterInUse: return "Unload the installed attachment before changing this slot adapter";
    case AttachmentRejection::NotEditable: return "Laser colour cannot be edited here";
    default: return "Attachment operation failed";
    }
}
// Prepare both complete stack values before entering this helper. Writer must
// use native force-balance; equality checks include NBT, not only item counts.
// No network send occurs until both writes have succeeded. A second failure
// during rollback is explicitly reported to the caller, never called atomic.
enum class AttachmentCommit { Committed, RolledBack, RollbackFailed };
template<class Stack> struct AttachmentSlotChange { int slot; Stack before,after; };
template<class Stack,class Write,class Matches>
AttachmentCommit commitAttachmentChanges(std::vector<AttachmentSlotChange<Stack>> const& changes,Write write,Matches matches) {
    size_t touched=0;
    try {
        for (auto const& change:changes) {
            ++touched;
            write(change.slot,change.after);
            if (!matches(change.slot,change.after)) throw false;
        }
        return AttachmentCommit::Committed;
    } catch (...) {
        bool restored=true;
        while (touched) {
            auto const& change=changes[--touched];
            try { write(change.slot,change.before); restored=matches(change.slot,change.before) && restored; }
            catch (...) { restored=false; }
        }
        return restored ? AttachmentCommit::RolledBack : AttachmentCommit::RollbackFailed;
    }
}
template<class Stack,class Write,class Matches>
AttachmentCommit commitAttachmentSlots(int gunSlot,Stack const& beforeGun,Stack const& afterGun,
    int itemSlot,Stack const& beforeItem,Stack const& afterItem,Write write,Matches matches) {
    try {
        write(gunSlot,afterGun);
        if (!matches(gunSlot,afterGun)) throw false;
        if (itemSlot>=0) {
            write(itemSlot,afterItem);
            if (!matches(itemSlot,afterItem)) throw false;
        }
        return AttachmentCommit::Committed;
    } catch (...) {
        bool gunRestored=false,itemRestored=itemSlot<0;
        try { write(gunSlot,beforeGun); gunRestored=matches(gunSlot,beforeGun); } catch (...) {}
        if (itemSlot>=0) try { write(itemSlot,beforeItem); itemRestored=matches(itemSlot,beforeItem); } catch (...) {}
        return gunRestored && itemRestored ? AttachmentCommit::RolledBack : AttachmentCommit::RollbackFailed;
    }
}
}
