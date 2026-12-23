#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include "gun/SyncedShooterData.h"
#include "pack/ResourceId.h"

namespace tacz::gun::unload {

// Authority is an opaque server-issued binding/slot/life scope, never an NBT hash.
inline constexpr uint32_t Revision = 2;
inline constexpr size_t MaxIdBytes = 256;
inline constexpr size_t MaxRequestBytes = 4 + 8 + 8 + 1 + 2 + MaxIdBytes;
inline constexpr size_t MaxResultBytes = 4 + 8 + 8 + 1 + 2 + MaxIdBytes + 2 + MaxIdBytes + 8;
enum class Status : uint8_t { Success, Cannot, Unsupported, NoAmmo, Error };
struct Request {
    uint64_t scope = 0;
    uint64_t sequence = 0;
    int slot = -1;
    std::string gunId;
    bool operator==(Request const&) const = default;
};
struct Result {
    uint64_t scope = 0;
    uint64_t sequence = 0;
    Status status = Status::Cannot;
    std::string gunId;
    std::string displayId;
    uint64_t removed = 0; // observed effective-ammo reduction; may be nonzero on Error
    bool operator==(Result const&) const = default;
};
inline bool validId(std::string_view id) {
    if (id.empty() || id.size() > MaxIdBytes) return false;
    auto parsed = pack::ResourceId::parse(id);
    return parsed && parsed->toString() == id; // canonical qualified ID, no embedded NUL
}
inline bool valid(Request const& r) {
    return r.scope && r.sequence && r.slot >= 0 && r.slot <= 8 && validId(r.gunId);
}
inline bool valid(Result const& r) {
    return r.scope && r.sequence && r.status <= Status::Error && validId(r.gunId)
        && (r.displayId.empty() ? r.status != Status::Success : validId(r.displayId))
        && r.removed <= uint64_t{INT32_MAX} + 1 && (r.status != Status::Success || r.removed > 0);
}
namespace detail {
using sync::detail::put;
struct Reader : sync::detail::Reader {
    bool invalid = false;
    std::string id() {
        auto length = get(2);
        if (truncated || length > MaxIdBytes || length > bytes.size() - offset) {
            invalid = true; return {};
        }
        auto value = std::string(bytes.substr(offset, static_cast<size_t>(length)));
        offset += static_cast<size_t>(length);
        return value;
    }
    bool done() const { return !truncated && !invalid && offset == bytes.size(); }
};
inline void id(std::string& bytes, std::string const& id) { put(bytes, id.size(), 2); bytes += id; }
inline std::string header(uint64_t scope, uint64_t sequence) {
    std::string bytes; put(bytes, Revision, 4); put(bytes, scope, 8); put(bytes, sequence, 8); return bytes;
}
}
inline std::string encode(Request const& r) {
    if (!valid(r)) throw std::invalid_argument("invalid unload request");
    auto bytes = detail::header(r.scope, r.sequence);
    detail::put(bytes, static_cast<uint8_t>(r.slot), 1); detail::id(bytes, r.gunId); return bytes;
}
inline std::string encode(Result const& r) {
    if (!valid(r)) throw std::invalid_argument("invalid unload result");
    auto bytes = detail::header(r.scope, r.sequence);
    detail::put(bytes, static_cast<uint8_t>(r.status), 1); detail::id(bytes, r.gunId); detail::id(bytes, r.displayId);
    detail::put(bytes, r.removed, 8); return bytes;
}
inline std::optional<Request> decodeRequest(std::string_view bytes) {
    if (bytes.size() > MaxRequestBytes) return {};
    detail::Reader reader{{bytes}};
    if (reader.get(4) != Revision || reader.truncated) return {};
    Request r; r.scope = reader.get(8); r.sequence = reader.get(8);
    r.slot = static_cast<int>(reader.get(1)); r.gunId = reader.id();
    return reader.done() && valid(r) ? std::optional{r} : std::nullopt;
}
inline std::optional<Result> decodeResult(std::string_view bytes) {
    if (bytes.size() > MaxResultBytes) return {};
    detail::Reader reader{{bytes}};
    if (reader.get(4) != Revision || reader.truncated) return {};
    Result r; r.scope = reader.get(8); r.sequence = reader.get(8);
    auto status = reader.get(1); if (status > static_cast<uint8_t>(Status::Error)) return {};
    r.status = static_cast<Status>(status); r.gunId = reader.id(); r.displayId = reader.id(); r.removed = reader.get(8);
    return reader.done() && valid(r) ? std::optional{r} : std::nullopt;
}

// Serialized owner-thread use. Bounded lifetime cache: once full, refuse NEW
// requests (no execution), but retain every accepted request's cached result.
// The eventual adapter must invalidate on replacement/life/dimension/world exit.
class Ledger {
    struct Cached { Request request; Result result; };
    uint64_t scope = 0, highest = 0;
    int slot = -1;
    std::string gunId;
    std::map<uint64_t, Cached> cache;
public:
    static constexpr size_t MaxRequests = 256;
    void invalidate() { scope = highest = 0; slot = -1; gunId.clear(); cache.clear(); }
    void bind(uint64_t serverScope, int selectedSlot, std::string id) {
        invalidate();
        if (!serverScope || selectedSlot < 0 || selectedSlot > 8 || !validId(id)) return;
        scope = serverScope; slot = selectedSlot; gunId = std::move(id);
    }
    template<class Execute> std::optional<Result> handle(Request const& request, Execute execute) {
        if (!valid(request) || request.scope != scope || request.slot != slot || request.gunId != gunId) return {};
        if (auto found = cache.find(request.sequence); found != cache.end())
            return request == found->second.request ? std::optional{found->second.result} : std::nullopt;
        if (request.sequence <= highest || cache.size() >= MaxRequests) return {};
        highest = request.sequence;
        Result result{scope, request.sequence, Status::Error, gunId, {}};
        // Reserve the error result BEFORE entering an arbitrary callback. Even
        // an exception after native side effects must never permit replay.
        cache.emplace(request.sequence, Cached{request, result});
        auto executionScope = scope;
        try {
            auto executed = execute();
            // Lifecycle callbacks can invalidate/bind during execution. Do not
            // retain a cache iterator across user code or publish an old result.
            if (scope != executionScope) return {};
            if (auto it = cache.find(request.sequence); it != cache.end()
                && valid(executed) && executed.scope == scope && executed.sequence == request.sequence && executed.gunId == gunId)
                it->second.result = std::move(executed);
        } catch (...) { /* cached Error, no rollback or default retry */ }
        if (scope != executionScope) return {};
        auto it = cache.find(request.sequence);
        return it == cache.end() ? std::nullopt : std::optional{it->second.result};
    }
    size_t size() const { return cache.size(); }
};

// Frame-owned result matcher. The network adapter must queue {world, result}
// only; no inventory or audio work is allowed on the network callback thread.
class ResultCursor {
    uint64_t world = 0;
    std::optional<Request> pending;
public:
    void reset() { world = 0; pending.reset(); }
    void expect(uint64_t generation, Request request) {
        reset(); if (generation && valid(request)) { world = generation; pending = std::move(request); }
    }
    bool accept(uint64_t generation, Result const& result) {
        if (!generation || generation != world || !pending || !valid(result)
            || result.scope != pending->scope || result.sequence != pending->sequence || result.gunId != pending->gunId) return false;
        pending.reset(); return true; // at most one notification, no predicted ammo writes
    }
};

} // namespace tacz::gun::unload
