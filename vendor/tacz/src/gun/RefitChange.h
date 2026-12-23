#pragma once

#include <string>
#include "gun/AttachmentExchange.h"
#include "gun/LaserColor.h"

// Pure decisions for the refit requests that change an installed attachment's variant, a slot adapter
// or a laser colour, ported from ClientMessageSetAttachmentVariant, ClientMessageSetSlotAdapter and
// ClientMessageLaserColor. Callers fill the facts from the real gun stack and the pack registry, never
// from client claims. None of these decisions unloads or moves an attachment.
namespace tacz::gun::refit {

struct SlotFacts {
    bool isGun = false;
    bool locked = false;
    bool typeAllowed = false;  // the gun's allow_attachments type list contains this slot
    bool present = false;      // a non-empty attachment stack is installed in this slot
    bool typeMatches = false;  // that stack is an attachment of exactly this slot's type
};
struct ChangeDecision {
    AttachmentRejection rejection = AttachmentRejection::None;
    bool write = false; // false on success = the stored value already matches, nothing to commit
    bool accepted() const { return rejection == AttachmentRejection::None; }
};
inline ChangeDecision refuse(AttachmentRejection why) { return {why, false}; }

struct VariantFacts {
    SlotFacts slot;
    std::string requested;       // empty = back to the standard look
    bool known = false;          // the pack has this variant
    bool applies = false;        // the variant targets the installed attachment
    bool installAllowed = false; // GunItemDataAccessor.installAttachment re-checks allowAttachment (adapter aware)
    std::string stored;          // current "Variant" tag of the installed attachment, empty if none
};
// ClientMessageSetAttachmentVariant: lock, then an installed attachment, then (for a variant) that it
// exists, applies, and the gun still allows the attachment. Removing a variant needs only the first part.
inline ChangeDecision decideSetVariant(VariantFacts const& in) {
    if (!in.slot.isGun) return refuse(AttachmentRejection::NotGun);
    if (in.slot.locked) return refuse(AttachmentRejection::Locked);
    if (!in.slot.typeAllowed || !in.slot.present) return refuse(AttachmentRejection::EmptySlot);
    if (in.requested.empty()) return {AttachmentRejection::None, !in.stored.empty()};
    if (!in.known) return refuse(AttachmentRejection::UnknownVariant);
    if (!in.applies) return refuse(AttachmentRejection::VariantNotApplicable);
    if (!in.installAllowed) return refuse(AttachmentRejection::AttachmentNotAllowed);
    return {AttachmentRejection::None, in.stored != in.requested};
}

struct AdapterFacts {
    SlotFacts slot;
    std::string requested;           // empty = no adapter
    bool available = false;          // the gun's allow list offers this adapter for this slot
    bool allowsInstalled = false;    // the requested adapter allows the installed attachment
    bool directAllowsInstalled = false; // the gun's own allow list allows the installed attachment
    std::string stored;              // stored "SlotAdapters/<TYPE>" selection, empty if none
};
// ClientMessageSetSlotAdapter. An installed attachment that the new selection would not allow blocks
// the change (the player unloads first); nothing is unloaded here.
inline ChangeDecision decideSetAdapter(AdapterFacts const& in) {
    if (!in.slot.isGun) return refuse(AttachmentRejection::NotGun);
    if (in.slot.locked) return refuse(AttachmentRejection::Locked);
    if (!in.slot.typeAllowed) return refuse(AttachmentRejection::TypeNotAllowed);
    if (in.slot.present && !in.slot.typeMatches) return refuse(AttachmentRejection::NotAttachment);
    if (in.requested.empty()) {
        if (in.slot.present && !in.directAllowsInstalled) return refuse(AttachmentRejection::AdapterInUse);
        return {AttachmentRejection::None, !in.stored.empty()};
    }
    if (!in.available) return refuse(AttachmentRejection::AdapterNotAvailable);
    if (in.slot.present && !in.allowsInstalled) return refuse(AttachmentRejection::AdapterInUse);
    return {AttachmentRejection::None, in.stored != in.requested};
}

struct LaserFacts {
    bool isGun = false;
    bool locked = false;
    bool targetPresent = false; // an installed attachment in the slot, or always true for the gun itself
    bool editable = false;      // the display's laser config exists and can_edit is true
    bool hasStored = false;
    int32_t stored = 0;
    int32_t requested = 0;
};
// ClientMessageLaserColor has no lock or editability check in Java (the screen simply never offers the
// sliders). The server enforces both so a modified client cannot stamp colours on locked or fixed lasers.
inline ChangeDecision decideSetLaserColor(LaserFacts const& in) {
    if (!in.isGun) return refuse(AttachmentRejection::NotGun);
    if (in.locked) return refuse(AttachmentRejection::Locked);
    if (!in.targetPresent) return refuse(AttachmentRejection::EmptySlot);
    if (!in.editable) return refuse(AttachmentRejection::NotEditable);
    return {AttachmentRejection::None, !in.hasStored || in.stored != laser::normalize(in.requested)};
}

} // namespace tacz::gun::refit
