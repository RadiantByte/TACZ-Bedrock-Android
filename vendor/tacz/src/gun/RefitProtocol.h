#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include "gun/AttachmentRules.h"
#include "gun/SyncedShooterData.h"
#include "gun/UnloadProtocol.h"

// Client -> server refit request and server -> client result for the self-drawn refit screen.
// The server never trusts the client's claim about WHICH attachment type an install touches
// (it reads the real item, like ClientMessageRefitGun); the gun slot and gun id only let the
// server reject a request made against a gun that is no longer the held one.
//
// Revision 2 adds SetVariant, SetAdapter and SetLaserColor to the same request/result pair so the
// client's Pending / timeout / sequence logic is shared. The packet runtime id includes the revision
// (PacketVersion), so revision 1 and 2 peers never exchange these packets: a revision-2 client on a
// revision-1 server sees canSendToServer() == false (the screen's "unsupported" message) for every
// kind including Install and Unload, and the reverse pair ignores the unknown packet. Inside one
// revision a request whose header parses but whose kind or body is not understood is answered
// with an Error result (Kind::Unknown when the kind byte itself is unknown) instead of being dropped.
namespace tacz::gun::refit {

inline constexpr uint32_t Revision = 3;
inline constexpr size_t MaxIdBytes = unload::MaxIdBytes;
inline constexpr size_t HeaderBytes = 4 + 1 + 8; // revision, kind, sequence
inline constexpr size_t MaxRequestBytes = HeaderBytes + 1 + 2 + MaxIdBytes + 1 + 2 + MaxIdBytes + 4;
inline constexpr size_t ResultBytes = 4 + 8 + 1 + 1;
inline constexpr int HotbarSlots = 9;
inline constexpr int MaxInventorySlot = 35;
inline constexpr size_t TypeSlots = 6; // SCOPE..EXTENDED_MAG, the first six AttachmentTypes entries
inline constexpr int LaserGunTarget = 6; // SetLaserColor arg: the gun's own colour (AttachmentType.NONE in Java)

enum class Kind : uint8_t { Install, Unload, SetVariant, SetAdapter, SetLaserColor, InstallVirtual, Unknown = 255 };
inline constexpr Kind LastRequestKind = Kind::InstallVirtual;
enum class Status : uint8_t { Success, Refused, NoSpace, Stale, Error };

// Install: arg = inventory slot of the attachment.        Unload: arg = index into AttachmentTypes.
// SetVariant: arg = slot type index, id = variant id, empty = standard look.
// SetAdapter: arg = slot type index, id = adapter id, empty = no adapter.
// SetLaserColor: arg = slot type index, or LaserGunTarget; value = colour (alpha is forced to 0xFF).
// id is empty and value 0 for Install and Unload.
struct Request {
    Kind kind = Kind::Install;
    uint64_t sequence = 0;
    int gunSlot = -1;
    std::string gunId;
    int arg = -1;
    std::string id;
    int32_t value = 0;
    bool operator==(Request const&) const = default;
};
struct Result {
    uint64_t sequence = 0;
    Kind kind = Kind::Install;
    Status status = Status::Error;
    bool operator==(Result const&) const = default;
};
// A request whose header was readable (this revision, nonzero sequence) but whose kind or body was not.
struct Rejected {
    uint64_t sequence = 0;
    Kind kind = Kind::Unknown; // the declared kind when known
    bool operator==(Rejected const&) const = default;
};
struct Decoded {
    std::optional<Request> request;
    std::optional<Rejected> rejected;
};

inline std::optional<int> typeIndex(std::string_view type) {
    for (size_t i = 0; i < TypeSlots; ++i) if (type == AttachmentTypes[i].constant) return static_cast<int>(i);
    return std::nullopt;
}
inline std::optional<std::string_view> typeOf(int index) {
    if (index < 0 || static_cast<size_t>(index) >= TypeSlots) return std::nullopt;
    return AttachmentTypes[static_cast<size_t>(index)].constant;
}
inline bool knownRequestKind(uint8_t kind) { return kind <= static_cast<uint8_t>(LastRequestKind); }

inline bool valid(Request const& r) {
    if (!r.sequence || r.gunSlot < 0 || r.gunSlot >= HotbarSlots || !unload::validId(r.gunId)) return false;
    switch (r.kind) {
    case Kind::Install: return r.arg >= 0 && r.arg <= MaxInventorySlot && r.arg != r.gunSlot && r.id.empty() && r.value == 0;
    case Kind::Unload: return typeOf(r.arg).has_value() && r.id.empty() && r.value == 0;
    case Kind::SetVariant:
    case Kind::SetAdapter: return typeOf(r.arg).has_value() && r.value == 0 && (r.id.empty() || unload::validId(r.id));
    case Kind::InstallVirtual: return typeOf(r.arg).has_value() && r.value == 0 && unload::validId(r.id);
    case Kind::SetLaserColor: return (typeOf(r.arg).has_value() || r.arg == LaserGunTarget) && r.id.empty();
    default: return false;
    }
}
inline bool valid(Result const& r) {
    if (!r.sequence || r.status > Status::Error) return false;
    return r.kind == Kind::Unknown ? r.status == Status::Error : knownRequestKind(static_cast<uint8_t>(r.kind));
}

namespace detail {
using sync::detail::put;
struct Reader : sync::detail::Reader {
    bool invalid = false;
    std::string id() {
        auto length = get(2);
        if (truncated || length > MaxIdBytes || length > bytes.size() - offset) { invalid = true; return {}; }
        auto value = std::string(bytes.substr(offset, static_cast<size_t>(length)));
        offset += static_cast<size_t>(length);
        return value;
    }
    bool done() const { return !truncated && !invalid && offset == bytes.size(); }
};
}

inline std::string encode(Request const& r) {
    if (!valid(r)) throw std::invalid_argument("invalid refit request");
    std::string bytes;
    detail::put(bytes, Revision, 4);
    detail::put(bytes, static_cast<uint8_t>(r.kind), 1);
    detail::put(bytes, r.sequence, 8);
    detail::put(bytes, static_cast<uint8_t>(r.gunSlot), 1);
    detail::put(bytes, r.gunId.size(), 2); bytes += r.gunId;
    detail::put(bytes, static_cast<uint8_t>(r.arg), 1);
    detail::put(bytes, r.id.size(), 2); bytes += r.id;
    detail::put(bytes, static_cast<uint32_t>(r.value), 4);
    return bytes;
}
inline std::string encode(Result const& r) {
    if (!valid(r)) throw std::invalid_argument("invalid refit result");
    std::string bytes;
    detail::put(bytes, Revision, 4);
    detail::put(bytes, r.sequence, 8);
    detail::put(bytes, static_cast<uint8_t>(r.kind), 1);
    detail::put(bytes, static_cast<uint8_t>(r.status), 1);
    return bytes;
}
// Request when the whole payload is understood; otherwise Rejected when only the header is.
inline Decoded decode(std::string_view bytes) {
    Decoded out;
    if (bytes.size() > MaxRequestBytes || bytes.size() < HeaderBytes) return out;
    detail::Reader reader{{bytes}};
    if (reader.get(4) != Revision) return out;
    auto kind = static_cast<uint8_t>(reader.get(1));
    Request r;
    r.sequence = reader.get(8);
    if (!r.sequence) return out;
    out.rejected = Rejected{r.sequence, knownRequestKind(kind) ? static_cast<Kind>(kind) : Kind::Unknown};
    if (!knownRequestKind(kind)) return out;
    r.kind = static_cast<Kind>(kind);
    r.gunSlot = static_cast<int>(reader.get(1));
    r.gunId = reader.id();
    r.arg = static_cast<int>(reader.get(1));
    r.id = reader.id();
    r.value = static_cast<int32_t>(static_cast<uint32_t>(reader.get(4)));
    if (reader.done() && valid(r)) { out.request = std::move(r); out.rejected.reset(); }
    return out;
}
inline std::optional<Request> decodeRequest(std::string_view bytes) { return decode(bytes).request; }
inline std::optional<Result> decodeResult(std::string_view bytes) {
    if (bytes.size() != ResultBytes) return {};
    detail::Reader reader{{bytes}};
    if (reader.get(4) != Revision || reader.truncated) return {};
    Result r;
    r.sequence = reader.get(8);
    auto kind = reader.get(1), status = reader.get(1);
    if (status > static_cast<uint8_t>(Status::Error)) return {};
    if (!knownRequestKind(static_cast<uint8_t>(kind)) && kind != static_cast<uint8_t>(Kind::Unknown)) return {};
    r.kind = static_cast<Kind>(kind);
    r.status = static_cast<Status>(status);
    return reader.done() && valid(r) ? std::optional{r} : std::nullopt;
}

// Request builders for the screen. They only fill the struct; Pending::expect validates it.
inline Request installVirtualRequest(uint64_t sequence, int gunSlot, std::string gunId, int typeIndexValue, std::string attachmentId) {
    return {Kind::InstallVirtual, sequence, gunSlot, std::move(gunId), typeIndexValue, std::move(attachmentId), 0};
}
inline Request setVariantRequest(uint64_t sequence, int gunSlot, std::string gunId, int typeIndexValue, std::string variantId) {
    return {Kind::SetVariant, sequence, gunSlot, std::move(gunId), typeIndexValue, std::move(variantId), 0};
}
inline Request setAdapterRequest(uint64_t sequence, int gunSlot, std::string gunId, int typeIndexValue, std::string adapterId) {
    return {Kind::SetAdapter, sequence, gunSlot, std::move(gunId), typeIndexValue, std::move(adapterId), 0};
}
// target: slot type index of an installed attachment, or LaserGunTarget for the gun's own laser colour.
inline Request setLaserColorRequest(uint64_t sequence, int gunSlot, std::string gunId, int target, int32_t color) {
    return {Kind::SetLaserColor, sequence, gunSlot, std::move(gunId), target, {}, color};
}

// Server, one per player: a request is executed at most once and sequences only move forward,
// so a replayed or reordered packet is dropped. reset() on disconnect.
class SequenceGuard {
    uint64_t highest = 0;
public:
    bool accept(uint64_t sequence) {
        if (!sequence || sequence <= highest) return false;
        highest = sequence;
        return true;
    }
    void reset() { highest = 0; }
};

// Client, frame-owned: one request in flight. The result is matched on sequence and kind,
// never applied as a prediction; the screen redraws from the synced inventory afterwards.
// An Error result of Kind::Unknown (the server did not understand the request) matches on sequence alone.
class Pending {
    std::optional<Request> request;
public:
    bool busy() const { return request.has_value(); }
    bool expect(Request value) {
        if (request || !valid(value)) return false;
        request = std::move(value);
        return true;
    }
    std::optional<Request> accept(Result const& result) {
        if (!request || !valid(result) || result.sequence != request->sequence) return std::nullopt;
        if (result.kind != request->kind && result.kind != Kind::Unknown) return std::nullopt;
        auto done = std::move(request);
        request.reset();
        return done;
    }
    void reset() { request.reset(); }
};

} // namespace tacz::gun::refit
