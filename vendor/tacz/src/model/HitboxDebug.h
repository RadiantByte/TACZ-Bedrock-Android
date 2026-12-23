#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace tacz::model::hitboxdebug {

inline constexpr float HitMarkerSize = 0.08f;
inline constexpr float HitMarkerHalfExtent = HitMarkerSize * 0.5f;
inline constexpr float HitMarkerWireHalfExtent = HitMarkerHalfExtent + 0.001f;
inline constexpr int64_t HitMarkerLifetimeMs = 3000;
inline constexpr int64_t HitMarkerFadeMs = 500;
inline constexpr size_t HitMarkerCapacity = 256;

inline constexpr glm::vec4 HeadshotWireColor{1.0f, 1.0f, 0.0f, 1.0f};
inline constexpr glm::vec4 HitCubeFillColor{1.0f, 0.15f, 0.90f, 0.45f};
inline constexpr glm::vec4 HitCubeWireColor{1.0f, 0.35f, 1.00f, 1.0f};

struct LamiumOverlayState {
    bool   hitboxes       = false;
    double hitboxDistance = 64.0;
    bool   itemDetails    = false;
};

inline std::optional<LamiumOverlayState> parseLamiumSettingsJson(std::string_view text) {
    auto json = nlohmann::json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return std::nullopt;

    auto const overlaysIt = json.find("overlays");
    auto const inspIt     = json.find("inspection");
    bool const hasOverlays = overlaysIt != json.end();
    bool const hasInsp     = inspIt != json.end();
    if (!hasOverlays && !hasInsp) return std::nullopt;

    LamiumOverlayState out;
    if (hasOverlays) {
        if (!overlaysIt->is_object()) return std::nullopt;
        auto const& overlays = *overlaysIt;
        if (auto it = overlays.find("hitboxes"); it != overlays.end()) {
            if (!it->is_boolean()) return std::nullopt;
            out.hitboxes = it->get<bool>();
        }
        if (auto it = overlays.find("hitboxDistance"); it != overlays.end()) {
            if (it->is_number()) {
                double const dist = it->get<double>();
                if (std::isfinite(dist) && dist > 0.0) {
                    out.hitboxDistance = std::clamp(dist, 1.0, 512.0);
                }
            }
        }
    }
    if (hasInsp) {
        if (!inspIt->is_object()) return std::nullopt;
        auto const& insp = *inspIt;
        bool        itemDetails = true;
        bool        itemTooltip = true;
        if (auto it = insp.find("itemDetails"); it != insp.end()) {
            if (!it->is_boolean()) return std::nullopt;
            itemDetails = it->get<bool>();
        }
        if (auto it = insp.find("itemTooltip"); it != insp.end()) {
            if (!it->is_boolean()) return std::nullopt;
            itemTooltip = it->get<bool>();
        }
        out.itemDetails = insp.contains("itemDetails") || insp.contains("itemTooltip")
                            ? (itemDetails && itemTooltip)
                            : false;
    }
    return out;
}

struct Box {
    glm::vec3 min{};
    glm::vec3 max{};

    [[nodiscard]] bool valid() const {
        return max.x > min.x && max.y > min.y && max.z > min.z;
    }
};

inline std::optional<Box> computeHeadshotBox(
    glm::dvec3 aabbMin,
    glm::dvec3 aabbMax,
    double     eyeY,
    [[maybe_unused]] bool isPlayer   = false,
    [[maybe_unused]] bool isCrawling = false,
    [[maybe_unused]] bool isSneaking = false
) {
    if (!std::isfinite(eyeY) || !std::isfinite(aabbMin.x) || !std::isfinite(aabbMin.y)
        || !std::isfinite(aabbMin.z) || !std::isfinite(aabbMax.x) || !std::isfinite(aabbMax.y)
        || !std::isfinite(aabbMax.z)) {
        return std::nullopt;
    }
    double const yMin = std::max(aabbMin.y, eyeY - 0.25);
    double const yMax = eyeY + 0.25;
    if (!(yMax > yMin) || !(aabbMax.x > aabbMin.x) || !(aabbMax.z > aabbMin.z)) {
        return std::nullopt;
    }
    return Box{
        glm::vec3{static_cast<float>(aabbMin.x), static_cast<float>(yMin), static_cast<float>(aabbMin.z)},
        glm::vec3{static_cast<float>(aabbMax.x), static_cast<float>(yMax), static_cast<float>(aabbMax.z)}
    };
}

using HeadshotBoxMap = std::unordered_map<std::string, Box>;

/// Parses a TACZ HeadShotAABB config entry of the form:
///   "namespace:entity_id [x1, y1, z1, x2, y2, z2]"
inline std::optional<std::pair<std::string, Box>> parseHeadshotAabbEntry(std::string_view line) {
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) line.remove_prefix(1);
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.remove_suffix(1);
    if (line.empty()) return std::nullopt;

    static std::regex const kPattern{
        R"(^([a-z0-9_.-]+:[a-z0-9/._-]+)\s*\[\s*([-+]?[0-9]*\.?[0-9]+)\s*,\s*([-+]?[0-9]*\.?[0-9]+)\s*,\s*([-+]?[0-9]*\.?[0-9]+)\s*,\s*([-+]?[0-9]*\.?[0-9]+)\s*,\s*([-+]?[0-9]*\.?[0-9]+)\s*,\s*([-+]?[0-9]*\.?[0-9]+)\s*,?\s*\]$)"
    };
    std::cmatch match;
    if (!std::regex_match(line.data(), line.data() + line.size(), match, kPattern)) {
        return std::nullopt;
    }
    double vals[6]{};
    try {
        for (int i = 0; i < 6; ++i) {
            vals[i] = std::stod(match[2 + i].str());
            if (!std::isfinite(vals[i])) return std::nullopt;
        }
    } catch (...) {
        return std::nullopt;
    }
    Box box{
        glm::vec3{
            static_cast<float>(std::min(vals[0], vals[3])),
            static_cast<float>(std::min(vals[1], vals[4])),
            static_cast<float>(std::min(vals[2], vals[5]))
        },
        glm::vec3{
            static_cast<float>(std::max(vals[0], vals[3])),
            static_cast<float>(std::max(vals[1], vals[4])),
            static_cast<float>(std::max(vals[2], vals[5]))
        }
    };
    return std::make_pair(match[1].str(), box);
}

inline HeadshotBoxMap parseHeadshotAabbEntries(std::vector<std::string> const& entries) {
    HeadshotBoxMap out;
    for (auto const& entry : entries) {
        if (auto parsed = parseHeadshotAabbEntry(entry)) {
            out.insert_or_assign(std::move(parsed->first), parsed->second);
        }
    }
    return out;
}

inline std::vector<std::string> parseHeadshotConfigJson(std::string_view text) {
    auto json = nlohmann::json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return {};
    auto it = json.find("headShotAABB");
    if (it == json.end() || !it->is_array()) return {};
    std::vector<std::string> out;
    for (auto const& item : *it) {
        if (item.is_string()) {
            out.push_back(item.get<std::string>());
        }
    }
    return out;
}

inline std::optional<Box> resolveHeadshotBox(
    std::string_view      entityId,
    HeadshotBoxMap const& customBoxes,
    glm::dvec3            aabbMin,
    glm::dvec3            aabbMax,
    double                eyeY,
    bool                  isPlayer   = false,
    bool                  isCrawling = false,
    bool                  isSneaking = false
) {
    if (auto it = customBoxes.find(std::string(entityId)); it != customBoxes.end()) {
        if (!std::isfinite(aabbMin.x) || !std::isfinite(aabbMin.y) || !std::isfinite(aabbMin.z)
            || !std::isfinite(aabbMax.x) || !std::isfinite(aabbMax.z)) {
            return std::nullopt;
        }
        glm::vec3 const feet{
            static_cast<float>((aabbMin.x + aabbMax.x) * 0.5),
            static_cast<float>(aabbMin.y),
            static_cast<float>((aabbMin.z + aabbMax.z) * 0.5)
        };
        Box const box{feet + it->second.min, feet + it->second.max};
        return box.valid() ? std::optional<Box>{box} : std::nullopt;
    }
    return computeHeadshotBox(aabbMin, aabbMax, eyeY, isPlayer, isCrawling, isSneaking);
}

inline bool isHeadshotHit(
    std::string_view      entityId,
    HeadshotBoxMap const& customBoxes,
    glm::dvec3            localHitPos,
    glm::dvec3            feetPos,
    double                eyeY
) {
    if (auto it = customBoxes.find(std::string(entityId)); it != customBoxes.end()) {
        glm::dvec3 const rel = localHitPos - feetPos;
        Box const&       b   = it->second;
        return rel.x >= double(b.min.x) && rel.x <= double(b.max.x)
            && rel.y >= double(b.min.y) && rel.y <= double(b.max.y)
            && rel.z >= double(b.min.z) && rel.z <= double(b.max.z);
    }
    return localHitPos.y > eyeY - 0.25 && localHitPos.y < eyeY + 0.25;
}

struct HitMessage {
    int32_t    dimension = 0;
    glm::dvec3 pos{};
    bool       entityHit = false;
    bool       headshot  = false;
};

inline constexpr size_t EncodedHitSize = 1 + 4 + 1 + 24;

inline std::string encodeHit(HitMessage const& m) {
    if (!std::isfinite(m.pos.x) || !std::isfinite(m.pos.y) || !std::isfinite(m.pos.z)) {
        return {};
    }
    std::string out;
    out.reserve(EncodedHitSize);
    auto put = [&]<class T>(T v) {
        for (auto b : std::bit_cast<std::array<uint8_t, sizeof(T)>>(v)) {
            out += static_cast<char>(b);
        }
    };
    put(uint8_t{1});
    put(m.dimension);
    uint8_t const flags = static_cast<uint8_t>((m.entityHit ? 1 : 0) | (m.headshot ? 2 : 0));
    put(flags);
    for (int i = 0; i < 3; ++i) put(m.pos[i]);
    return out;
}

inline std::optional<HitMessage> decodeHit(std::string_view bytes) {
    if (bytes.size() != EncodedHitSize) return std::nullopt;
    size_t at = 0;
    auto get  = [&]<class T>() {
        std::array<uint8_t, sizeof(T)> v{};
        for (auto& b : v) b = static_cast<uint8_t>(bytes[at++]);
        return std::bit_cast<T>(v);
    };
    if (get.operator()<uint8_t>() != 1) return std::nullopt;
    HitMessage m;
    m.dimension         = get.operator()<int32_t>();
    uint8_t const flags = get.operator()<uint8_t>();
    if ((flags & ~uint8_t{3}) != 0) return std::nullopt;
    m.entityHit = (flags & 1) != 0;
    m.headshot  = (flags & 2) != 0;
    for (int i = 0; i < 3; ++i) {
        m.pos[i] = get.operator()<double>();
        if (!std::isfinite(m.pos[i]) || std::abs(m.pos[i]) > 3.0e7) return std::nullopt;
    }
    return m;
}

inline float alphaFactor(
    int64_t ageMs,
    int64_t lifetimeMs = HitMarkerLifetimeMs,
    int64_t fadeMs     = HitMarkerFadeMs
) {
    if (lifetimeMs <= 0 || ageMs >= lifetimeMs) return 0.0f;
    if (ageMs < 0) return 1.0f;
    int64_t const fadeStart = std::max<int64_t>(0, lifetimeMs - std::max<int64_t>(0, fadeMs));
    if (ageMs <= fadeStart || fadeMs <= 0) return 1.0f;
    return std::clamp(static_cast<float>(lifetimeMs - ageMs) / static_cast<float>(fadeMs), 0.0f, 1.0f);
}

struct HitMarker {
    int32_t    dimension = 0;
    glm::dvec3 pos{};
    bool       entityHit = false;
    bool       headshot  = false;
    int64_t    createdMs = 0;
};

struct HitMarkerPool {
    std::deque<HitMarker> markers;
    size_t                capacity = HitMarkerCapacity;

    void prune(int64_t nowMs, int64_t lifetimeMs = HitMarkerLifetimeMs) {
        std::erase_if(markers, [&](HitMarker const& m) {
            return (nowMs - m.createdMs) >= lifetimeMs;
        });
    }

    void add(HitMarker const& m, int64_t nowMs, int64_t lifetimeMs = HitMarkerLifetimeMs) {
        prune(nowMs, lifetimeMs);
        while (capacity > 0 && markers.size() >= capacity) {
            markers.pop_front();
        }
        if (capacity > 0) {
            markers.push_back(m);
        }
    }

    void clear() { markers.clear(); }
};

inline std::array<glm::vec3, 24> boxWireframeVertices(glm::vec3 const& min, glm::vec3 const& max) {
    glm::vec3 const c000{min.x, min.y, min.z};
    glm::vec3 const c100{max.x, min.y, min.z};
    glm::vec3 const c110{max.x, max.y, min.z};
    glm::vec3 const c010{min.x, max.y, min.z};
    glm::vec3 const c001{min.x, min.y, max.z};
    glm::vec3 const c101{max.x, min.y, max.z};
    glm::vec3 const c111{max.x, max.y, max.z};
    glm::vec3 const c011{min.x, max.y, max.z};
    return {
        c000, c100, c100, c101, c101, c001, c001, c000, // bottom
        c010, c110, c110, c111, c111, c011, c011, c010, // top
        c000, c010, c100, c110, c101, c111, c001, c011  // verticals
    };
}

inline std::array<glm::vec3, 24> boxSolidQuadVertices(glm::vec3 const& min, glm::vec3 const& max) {
    glm::vec3 const c000{min.x, min.y, min.z};
    glm::vec3 const c100{max.x, min.y, min.z};
    glm::vec3 const c110{max.x, max.y, min.z};
    glm::vec3 const c010{min.x, max.y, min.z};
    glm::vec3 const c001{min.x, min.y, max.z};
    glm::vec3 const c101{max.x, min.y, max.z};
    glm::vec3 const c111{max.x, max.y, max.z};
    glm::vec3 const c011{min.x, max.y, max.z};
    // Single-sided outward-wound faces for DisableCulling + Blending without double-blending.
    return {
        c000, c010, c110, c100, // -Z
        c001, c101, c111, c011, // +Z
        c000, c001, c011, c010, // -X
        c100, c110, c111, c101, // +X
        c000, c100, c101, c001, // -Y
        c010, c011, c111, c110  // +Y
    };
}

/// Builds 12 axis-aligned 3D beam prisms (4 side quads per edge = 192 vertices)
/// for QuadList rendering with shaders that respect currentShaderColor in Vanilla and Arke.
inline std::array<glm::vec3, 192> boxEdgeBeamQuadVertices(
    glm::vec3 const& min,
    glm::vec3 const& max,
    float            halfThickness
) {
    std::array<glm::vec3, 192> out{};
    size_t                     at = 0;
    float const                r  = std::max(0.0005f, halfThickness);

    auto emitQuad = [&](glm::vec3 const& a, glm::vec3 const& b, glm::vec3 const& c, glm::vec3 const& d) {
        out[at++] = a;
        out[at++] = b;
        out[at++] = c;
        out[at++] = d;
    };

    auto emitXEdge = [&](float y, float z) {
        float const x0 = min.x - r, x1 = max.x + r;
        float const y0 = y - r, y1 = y + r;
        float const z0 = z - r, z1 = z + r;
        emitQuad({x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {x1, y0, z0}); // -Z
        emitQuad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}); // +Z
        emitQuad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}); // -Y
        emitQuad({x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}); // +Y
    };
    auto emitYEdge = [&](float x, float z) {
        float const x0 = x - r, x1 = x + r;
        float const y0 = min.y - r, y1 = max.y + r;
        float const z0 = z - r, z1 = z + r;
        emitQuad({x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {x1, y0, z0}); // -Z
        emitQuad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}); // +Z
        emitQuad({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}); // -X
        emitQuad({x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}); // +X
    };
    auto emitZEdge = [&](float x, float y) {
        float const x0 = x - r, x1 = x + r;
        float const y0 = y - r, y1 = y + r;
        float const z0 = min.z - r, z1 = max.z + r;
        emitQuad({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}); // -X
        emitQuad({x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}); // +X
        emitQuad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}); // -Y
        emitQuad({x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}); // +Y
    };

    emitXEdge(min.y, min.z);
    emitXEdge(min.y, max.z);
    emitXEdge(max.y, min.z);
    emitXEdge(max.y, max.z);

    emitYEdge(min.x, min.z);
    emitYEdge(max.x, min.z);
    emitYEdge(min.x, max.z);
    emitYEdge(max.x, max.z);

    emitZEdge(min.x, min.y);
    emitZEdge(max.x, min.y);
    emitZEdge(min.x, max.y);
    emitZEdge(max.x, max.y);

    return out;
}

} // namespace tacz::model::hitboxdebug
