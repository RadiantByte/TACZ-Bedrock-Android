#pragma once

#include <cstdint>
#include <span>
#include "model/SkinBindingRules.h"
#include "model/SkinProbeRules.h"

namespace tacz::model {

inline constexpr uint64_t maxSkinPixelBytes = 256 * 1024;
inline constexpr uint32_t skinRgba8Format = 4; // SDK ImageFormat::RGBA8Unorm

// No engine pointer is retained in the cached evidence.
struct SkinPixelHeader {
    uint32_t format = 0, width = 0, height = 0, depth = 0;
    uint8_t usage = 0, alpha = 0;
    uint64_t bytes = 0;
    bool operator==(SkinPixelHeader const&) const = default;
};

constexpr char const* skinPixelRejection(SkinPixelHeader const& h) {
    if (h.bytes > maxSkinPixelBytes) return "pixels-byte-limit";
    if (h.format != skinRgba8Format) return "pixels-format-not-rgba8";
    if (h.depth > 1 || h.usage > 2 || h.alpha > 2) return "pixels-scalars-invalid";
    if (!classicSkinTextureSize(h.width, h.height))
        return h.width == 64 && h.height == 32 ? "legacy-skin-default-arms" : "pixels-size-unsupported";
    if (h.bytes != uint64_t(h.width) * h.height * 4) return "pixels-byte-count-mismatch";
    return nullptr;
}

inline uint64_t skinPixelHash(std::span<uint8_t const> bytes) {
    uint64_t hash = 14695981039346656037ull;
    for (auto byte : bytes) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}

struct SkinPixelUploadKey {
    uint64_t world = 0, revision = 0, resource = 0, hash = 0;
    uintptr_t owner = 0, control = 0;
    uint32_t width = 0, height = 0;
    bool slim = false, fallback = true;
    bool operator==(SkinPixelUploadKey const&) const = default;
};

struct SkinPixelUploadState {
    SkinPixelUploadKey key;
    uint64_t uploads = 0, releases = 0;
    bool ready = false;
    constexpr bool needsUpload(SkinPixelUploadKey const& current) const { return !ready || key != current; }
    constexpr void publish(SkinPixelUploadKey current) { key = current; ready = true; ++uploads; }
    constexpr bool release() {
        if (!ready) return false;
        ready = false; ++releases; return true;
    }
};

} // namespace tacz::model
