#pragma once

#include "gun/AttachmentRules.h"

namespace tacz::gun {

enum class AttachmentRejection {
    None, BadSlotIndex, NotGun, Locked, NotAttachment, TypeNotAllowed,
    AttachmentNotAllowed, NoFreeSlot, EmptySlot, SameInventorySlot,
    // Variant, adapter and laser colour changes (RefitChange.h).
    UnknownVariant, VariantNotApplicable, AdapterNotAvailable, AdapterInUse, NotEditable
};
enum class AttachmentExchangeAction {
    None, InstallAndReturnOldToSource, InstallAndClearSource, UnloadToInventory, ClearVirtual
};
struct AttachmentSlotInfo {
    bool present = false;
    bool virtualMarked = false; // Caller-provided marker only; no OEM synthesis.
};
struct AttachmentSelection {
    int slot = -1;
    bool isAttachment = false;
    std::string type;
};
struct AttachmentExchangeInput {
    int inventorySize = 0;
    int gunSlot = -1;
    bool isGun = false;
    bool locked = false;
    AttachmentSlotInfo current; // Slot looked up using selection.type for refit.
    AttachmentSelection selected;
    int freeSlots = 0; // Whole old stack must fit; no partial insertion is applied.
    bool typeAllowed = false;
    bool attachmentAllowed = false;
    std::string requestedType; // Refit ignores this client claim; unload uses it.
};
struct AttachmentExchangeDecision {
    AttachmentRejection rejection = AttachmentRejection::None;
    AttachmentExchangeAction action = AttachmentExchangeAction::None;
    std::string type;
    int sourceSlot = -1;
    bool accepted() const { return rejection == AttachmentRejection::None; }
};

inline bool validAttachmentType(std::string_view type) {
    for (auto const& names : AttachmentTypes) if (type == names.constant && type != "NONE") return true;
    return false;
}

inline AttachmentExchangeDecision decideAttachmentRefit(AttachmentExchangeInput const& in) {
    auto reject = [](AttachmentRejection why) { return AttachmentExchangeDecision{why}; };
    if (in.gunSlot < 0 || in.gunSlot >= in.inventorySize || in.selected.slot < 0 || in.selected.slot >= in.inventorySize)
        return reject(AttachmentRejection::BadSlotIndex);
    if (!in.isGun) return reject(AttachmentRejection::NotGun);
    if (in.locked) return reject(AttachmentRejection::Locked);
    if (!in.selected.isAttachment) return reject(AttachmentRejection::NotAttachment);
    if (in.selected.slot == in.gunSlot) return reject(AttachmentRejection::SameInventorySlot);
    if (!validAttachmentType(in.selected.type) || !in.typeAllowed) return reject(AttachmentRejection::TypeNotAllowed);
    if (!in.attachmentAllowed) return reject(AttachmentRejection::AttachmentNotAllowed);
    return {AttachmentRejection::None,
            in.current.present && !in.current.virtualMarked ? AttachmentExchangeAction::InstallAndReturnOldToSource
                                                          : AttachmentExchangeAction::InstallAndClearSource,
            in.selected.type, in.selected.slot};
}

inline AttachmentExchangeDecision decideAttachmentUnload(AttachmentExchangeInput const& in) {
    auto reject = [](AttachmentRejection why) { return AttachmentExchangeDecision{why}; };
    if (in.gunSlot < 0 || in.gunSlot >= in.inventorySize) return reject(AttachmentRejection::BadSlotIndex);
    if (!in.isGun) return reject(AttachmentRejection::NotGun);
    if (in.locked) return reject(AttachmentRejection::Locked);
    if (!validAttachmentType(in.requestedType) || !in.typeAllowed) return reject(AttachmentRejection::TypeNotAllowed);
    if (!in.current.present) return reject(AttachmentRejection::EmptySlot);
    if (in.current.virtualMarked) return {AttachmentRejection::None, AttachmentExchangeAction::ClearVirtual, in.requestedType};
    if (in.freeSlots <= 0) return reject(AttachmentRejection::NoFreeSlot);
    return {AttachmentRejection::None, AttachmentExchangeAction::UnloadToInventory, in.requestedType};
}

} // namespace tacz::gun
