#pragma once

#include <optional>
#include <string>
#include "gun/AttachmentExchange.h"
#include "gun/RefitProtocol.h"

// Maps the outcome of a server attach/detach transaction to the status sent to the refit screen.
// A pure decision rejection is a refusal (a full inventory is told apart so the screen can say
// so); a failure without a decision rejection (serialization, rollback) is an internal error.
namespace tacz::gun::refit {

inline Status statusOf(AttachmentRejection rejection) {
    switch (rejection) {
    case AttachmentRejection::None: return Status::Success;
    case AttachmentRejection::NoFreeSlot: return Status::NoSpace;
    default: return Status::Refused;
    }
}
inline Status statusOf(std::string const& error, std::optional<AttachmentRejection> rejection) {
    if (rejection && *rejection != AttachmentRejection::None) return statusOf(*rejection);
    return error.empty() ? Status::Success : Status::Error;
}

} // namespace tacz::gun::refit
