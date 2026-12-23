#pragma once

#include "gun/AllowAttachment.h"
#include <cstdint>

namespace tacz::gun {

// Compound is opaque to the rules: a fake in tests, a lossless NBT value in a
// future bridge. No conversion through JSON may discard unknown NBT tag types.
template <class Compound>
struct AttachmentNbtAccess {
    NbtReader read;
    std::function<void(std::string const&, Compound const&)> writeCompound;
    std::function<void(std::string const&, std::int8_t)> writeByte;
    // Serialized ItemStack.EMPTY: id="minecraft:air", Count=byte(0), no tag.
    Compound emptyStack;
};

template <class Compound>
struct AttachmentItemInfo {
    bool isAttachment = false;
    std::string type; // Trusted actual item type, never a client claim.
    Compound serializedStack; // Entire save result, including all sibling/tag data.
};

enum class AttachmentWriteResult { Written, Denied, NotAttachment, InvalidType, TypeMismatch, MissingWriter };

// Caller must pass the result of allowAttachment for this exact gun/item/type.
// Lock and inventory checks belong to the decision functions, as in Java's accessor.
template <class Compound>
AttachmentWriteResult installAttachment(AttachmentNbtAccess<Compound> const& gunNbt, std::string_view type,
                                        AttachmentItemInfo<Compound> const& item, bool permitted) {
    if (!permitted) return AttachmentWriteResult::Denied;
    if (!item.isAttachment) return AttachmentWriteResult::NotAttachment;
    if (type != item.type) return AttachmentWriteResult::TypeMismatch;
    bool known = false;
    for (auto const& names : AttachmentTypes) if (type == names.constant && type != "NONE") known = true;
    if (!known) return AttachmentWriteResult::InvalidType;
    if (!gunNbt.writeCompound) return AttachmentWriteResult::MissingWriter;
    gunNbt.writeCompound("Attachment" + std::string(type), item.serializedStack);
    return AttachmentWriteResult::Written;
}

template <class Compound>
AttachmentWriteResult unloadAttachment(AttachmentNbtAccess<Compound> const& gunNbt, std::string_view type,
                                       AllowedAttachmentTypes const* allowed) {
    if (!allowAttachmentType(allowed, type)) return AttachmentWriteResult::Denied;
    if (!gunNbt.writeCompound) return AttachmentWriteResult::MissingWriter;
    gunNbt.writeCompound("Attachment" + std::string(type), gunNbt.emptyStack);
    return AttachmentWriteResult::Written;
}

inline std::string getAttachmentId(AllowedAttachmentTypes const* allowed, NbtReader const& read, std::string_view type) {
    return getAttachment(allowed, read, type);
}

inline bool hasAttachmentLock(NbtReader const& read) {
    if (!read || read({}, "AttachmentLock", 0) != 1) return false;
    auto value = read({}, "AttachmentLock", 1);
    return value.is_boolean() ? value.get<bool>() : value.is_number_integer() && value != 0;
}

template <class Compound>
bool setAttachmentLock(AttachmentNbtAccess<Compound> const& gunNbt, bool locked) {
    if (!gunNbt.writeByte) return false;
    gunNbt.writeByte("AttachmentLock", locked ? 1 : 0);
    return true;
}

} // namespace tacz::gun
