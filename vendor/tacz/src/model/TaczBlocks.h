#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "gun/ConfigListMatcher.h"
#include "model/WorkbenchRender.h"

namespace tacz::model::blocks {

inline constexpr std::string_view TargetBlockName             = "tacz:target";
inline constexpr std::string_view StatueBlockName             = "tacz:statue";
inline constexpr std::string_view GunPegboardBlockName        = "tacz:gun_pegboard";
inline constexpr std::string_view GlowGunPegboardBlockName    = "tacz:glow_gun_pegboard";
inline constexpr std::string_view GunDisplayCaseBlockName     = "tacz:gun_display_case";
inline constexpr std::string_view AmmoStorageBlockName        = "tacz:ammo_storage";
inline constexpr std::string_view AmmoStorageGoldBlockName    = "tacz:ammo_storage_gold";
inline constexpr std::string_view AmmoStorageDiamondBlockName = "tacz:ammo_storage_diamond";

inline constexpr int   TargetResetTicks           = 100;
inline constexpr int   TargetDefaultSoundDistance = 128;
inline constexpr float TargetFallStepDeg          = 45.0f;
inline constexpr float TargetStandStepDeg         = 18.0f;
inline constexpr int   StatueParticleIntervalTicks = 100;

inline constexpr std::string_view TargetNamePrefix       = "tacz_target:";
inline constexpr std::string_view StatueGunVisualPrefix  = "tacz_statue:";
inline constexpr std::string_view PegboardDataPrefix     = "tacz_pegboard:";
inline constexpr std::string_view DisplayCaseDataPrefix  = "tacz_case:";

constexpr bool isTargetBlockName(std::string_view name) {
    return name == TargetBlockName;
}

constexpr bool isStatueBlockName(std::string_view name) {
    return name == StatueBlockName;
}

constexpr bool isTaczDecorationBlockName(std::string_view name) {
    return isTargetBlockName(name) || isStatueBlockName(name);
}

constexpr bool isGlowPegboardBlockName(std::string_view name) {
    return name == GlowGunPegboardBlockName;
}

constexpr bool isPegboardBlockName(std::string_view name) {
    return name == GunPegboardBlockName || name == GlowGunPegboardBlockName;
}

constexpr bool isDisplayCaseBlockName(std::string_view name) {
    return name == GunDisplayCaseBlockName;
}

constexpr bool isAmmoStorageBlockName(std::string_view name) {
    return name == AmmoStorageBlockName || name == AmmoStorageGoldBlockName || name == AmmoStorageDiamondBlockName;
}

constexpr int ammoStorageCapacityStacks(std::string_view name) {
    if (name == AmmoStorageBlockName) return 216;
    if (name == AmmoStorageGoldBlockName) return 432;
    if (name == AmmoStorageDiamondBlockName) return 864;
    return 0;
}

constexpr bool isAnyTaczBlockName(std::string_view name) {
    return name == "tacz:gun_smith_table" || name == "tacz:workbench_a" || name == "tacz:workbench_b"
        || name == "tacz:workbench_c" || isTaczDecorationBlockName(name) || isPegboardBlockName(name)
        || isDisplayCaseBlockName(name) || isAmmoStorageBlockName(name);
}

struct BlockOffset2D {
    int dx = 0;
    int dz = 0;
    constexpr bool operator==(BlockOffset2D const&) const = default;
};

constexpr BlockOffset2D cardinalStep(std::string_view cardinal) {
    if (cardinal == "north") return {0, -1};
    if (cardinal == "south") return {0, 1};
    if (cardinal == "west") return {-1, 0};
    if (cardinal == "east") return {1, 0};
    return {0, -1};
}

constexpr uint8_t targetFrontHitFace(std::string_view cardinal) {
    if (cardinal == "north") return 2;
    if (cardinal == "south") return 3;
    if (cardinal == "west") return 4;
    if (cardinal == "east") return 5;
    return 2;
}

constexpr bool isTargetFrontFace(std::string_view cardinal, uint8_t hitFace) {
    return hitFace == targetFrontHitFace(cardinal);
}

// Port of Java TargetBlock.getRedstoneStrength(hit, isUpperBlock).
inline int targetRedstoneStrength(glm::dvec3 hitPos, uint8_t hitFace, bool isUpperBlock) {
    if (!isUpperBlock) return 1;
    auto frac = [](double v) { return v - std::floor(v); };
    double const x = std::abs(frac(hitPos.x) - 0.5);
    double const y = std::abs(frac(hitPos.y) - 0.32);
    double const z = std::abs(frac(hitPos.z) - 0.5);
    double       distance = 0.0;
    if (hitFace == 0 || hitFace == 1) {
        distance = std::max(x, z);
    } else if (hitFace == 2 || hitFace == 3) {
        distance = std::max(x, y);
    } else {
        distance = std::max(y, z);
    }
    double const percent = std::clamp((0.25 - distance) / 0.25, 0.0, 1.0);
    return std::max(1, static_cast<int>(std::ceil(15.0 * percent)));
}

constexpr float targetStepRotation(float currentDeg, bool stand) {
    return stand ? std::max(currentDeg - TargetStandStepDeg, 0.0f)
                 : std::min(currentDeg + TargetFallStepDeg, 90.0f);
}

// TargetRenderer.java:51-54 in BlockActor world space.
inline glm::mat4 targetWorldBaseMatrix(std::string_view cardinal) {
    glm::mat4 m(1.0f);
    m = glm::translate(m, {0.5f, 0.225f, 0.5f});
    float const yaw = model::workbench::blockYawDegrees(cardinal);
    if (yaw != 0.0f) {
        m = glm::rotate(m, glm::radians(yaw), {0.0f, 1.0f, 0.0f});
    }
    m = glm::rotate(m, glm::radians(180.0f), {0.0f, 0.0f, 1.0f});
    return glm::translate(m, {0.0f, -1.275f, 0.0125f});
}

// GeoModel root pivot conversion matching GeoModel.cpp:249: (x/16, (24 - y)/16, z/16).
constexpr glm::vec3 targetUpperPivotModelSpace() {
    return {0.0f, (24.0f - 3.625f) / 16.0f, 0.00799f / 16.0f};
}

inline glm::mat4 targetUpperWorldMatrix(glm::mat4 const& baseWorld, float hingeDeg) {
    glm::vec3 const pivot = targetUpperPivotModelSpace();
    glm::mat4       m     = glm::translate(baseWorld, pivot);
    if (hingeDeg != 0.0f) {
        m = glm::rotate(m, glm::radians(hingeDeg), {1.0f, 0.0f, 0.0f});
    }
    return m;
}

// StatueRenderer.java:49-52: matches workbench::blockModelTransform(cardinal) where
// Java facing = opposite(playerLook) gives (facing.get2DDataValue() + 2) % 4 * 90 == blockYawDegrees(cardinal).
inline glm::mat4 statueWorldBaseMatrix(std::string_view cardinal) {
    return model::workbench::blockModelTransform(cardinal);
}

// StatueRenderer.java:59-64: floating gun placement in front of the statue hand.
inline glm::mat4 statueGunMatrix(std::string_view cardinal, int64_t nowMs) {
    glm::mat4 m      = statueWorldBaseMatrix(cardinal);
    m                = glm::scale(m, {0.5f, 0.5f, 0.5f});
    m                = glm::translate(m, {0.0f, -0.875f, -1.2f});
    m                = glm::rotate(m, glm::radians(180.0f), {0.0f, 0.0f, 1.0f});
    double const bob = std::sin(static_cast<double>(nowMs) / 500.0) * 0.1;
    return glm::translate(m, {0.0f, static_cast<float>(bob), 0.0f});
}

// StatueBlockEntity.java:33-42: END_ROD spawn coordinate when mounted gun is present.
inline glm::dvec3 statueParticleOrigin(int bx, int by, int bz, std::string_view cardinal) {
    auto const step = cardinalStep(cardinal);
    return {
        static_cast<double>(bx) + static_cast<double>(step.dx) * 0.75 + 0.5,
        static_cast<double>(by) + 2.25,
        static_cast<double>(bz) + static_cast<double>(step.dz) * 0.75 + 0.5,
    };
}

inline std::string encodeTargetName(std::string_view customName) {
    if (customName.empty()) return {};
    return std::string(TargetNamePrefix) + std::string(customName);
}

inline std::optional<std::string> decodeTargetName(std::string_view encoded) {
    if (!encoded.starts_with(TargetNamePrefix)) return std::nullopt;
    auto const rest = encoded.substr(TargetNamePrefix.size());
    if (rest.empty()) return std::nullopt;
    return std::string(rest);
}

struct StatueGunVisual {
    std::string                        gunId;
    std::optional<std::string>         displayId;
    std::map<std::string, std::string> attachments;
    std::map<std::string, int>         attachmentLaserColors;
    std::optional<int>                 gunLaserColor;
    bool operator==(StatueGunVisual const&) const = default;
};

inline std::string encodeStatueGunVisual(StatueGunVisual const& v) {
    if (v.gunId.empty()) return {};
    nlohmann::json j = nlohmann::json::object();
    j["g"]           = v.gunId;
    if (v.displayId && !v.displayId->empty()) j["d"] = *v.displayId;
    if (!v.attachments.empty()) j["a"] = v.attachments;
    if (!v.attachmentLaserColors.empty()) j["ac"] = v.attachmentLaserColors;
    if (v.gunLaserColor) j["gc"] = *v.gunLaserColor;
    return std::string(StatueGunVisualPrefix) + j.dump();
}

inline std::optional<StatueGunVisual> decodeStatueGunVisual(std::string_view encoded) {
    if (!encoded.starts_with(StatueGunVisualPrefix)) return std::nullopt;
    auto parsed = nlohmann::json::parse(encoded.substr(StatueGunVisualPrefix.size()), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;
    auto git = parsed.find("g");
    if (git == parsed.end() || !git->is_string() || git->get_ref<std::string const&>().empty()) {
        return std::nullopt;
    }
    StatueGunVisual out;
    out.gunId = git->get<std::string>();
    if (auto it = parsed.find("d"); it != parsed.end() && it->is_string() && !it->get_ref<std::string const&>().empty()) {
        out.displayId = it->get<std::string>();
    }
    if (auto it = parsed.find("a"); it != parsed.end() && it->is_object()) {
        for (auto const& [k, val] : it->items()) {
            if (val.is_string() && !val.get_ref<std::string const&>().empty()) {
                out.attachments.emplace(k, val.get<std::string>());
            }
        }
    }
    if (auto it = parsed.find("ac"); it != parsed.end() && it->is_object()) {
        for (auto const& [k, val] : it->items()) {
            if (val.is_number_integer()) {
                out.attachmentLaserColors.emplace(k, val.get<int>());
            }
        }
    }
    if (auto it = parsed.find("gc"); it != parsed.end() && it->is_number_integer()) {
        out.gunLaserColor = it->get<int>();
    }
    return out;
}

// ---------------------------------------------------------------------------
// Pegboard & DisplayCase shape/orientation helpers
// ---------------------------------------------------------------------------

enum class PegboardShape : uint8_t {
    Straight    = 0,
    CornerLeft  = 1,
    CornerRight = 2,
};

constexpr std::string_view pegboardShapeToString(PegboardShape shape) {
    switch (shape) {
    case PegboardShape::CornerLeft:  return "corner_left";
    case PegboardShape::CornerRight: return "corner_right";
    case PegboardShape::Straight:    return "straight";
    }
    return "straight";
}

constexpr PegboardShape parsePegboardShape(std::string_view s) {
    if (s == "corner_left") return PegboardShape::CornerLeft;
    if (s == "corner_right") return PegboardShape::CornerRight;
    return PegboardShape::Straight;
}

constexpr std::string_view normalizeCardinal(std::string_view cardinal) {
    if (cardinal == "south") return "south";
    if (cardinal == "west") return "west";
    if (cardinal == "east") return "east";
    return "north";
}

constexpr std::string_view clockwiseCardinal(std::string_view cardinal) {
    if (cardinal == "north") return "east";
    if (cardinal == "east") return "south";
    if (cardinal == "south") return "west";
    if (cardinal == "west") return "north";
    return "east";
}

constexpr std::string_view counterClockwiseCardinal(std::string_view cardinal) {
    if (cardinal == "north") return "west";
    if (cardinal == "west") return "south";
    if (cardinal == "south") return "east";
    if (cardinal == "east") return "north";
    return "west";
}

constexpr std::string_view oppositeCardinal(std::string_view cardinal) {
    if (cardinal == "north") return "south";
    if (cardinal == "south") return "north";
    if (cardinal == "west") return "east";
    if (cardinal == "east") return "west";
    return "south";
}

constexpr std::string_view cornerFacing(std::string_view cardinal, PegboardShape shape) {
    switch (shape) {
    case PegboardShape::CornerLeft:  return counterClockwiseCardinal(cardinal);
    case PegboardShape::CornerRight: return clockwiseCardinal(cardinal);
    case PegboardShape::Straight:    return normalizeCardinal(cardinal);
    }
    return normalizeCardinal(cardinal);
}

/// Computes the facing cardinal for a newly placed gun pegboard block.
/// Matches Java GunPegboardBlock.getStateForPlacement and always returns a static string literal.
constexpr std::string_view computePegboardPlacementFacing(
    std::string_view playerOppFacing,
    std::string_view faceCardinal,
    uint8_t          face,
    bool             clickedIsPeg,
    std::string_view clickedCardinal,
    PegboardShape    clickedShape
) {
    if (clickedIsPeg) {
        std::string_view targetFacing = normalizeCardinal(clickedCardinal);
        if (clickedShape != PegboardShape::Straight && faceCardinal == cornerFacing(targetFacing, clickedShape)) {
            targetFacing = normalizeCardinal(faceCardinal);
        }
        std::string_view const playerLookDir = oppositeCardinal(playerOppFacing);
        bool const sameAxis = (playerLookDir == targetFacing || playerLookDir == oppositeCardinal(targetFacing));
        return sameAxis ? targetFacing : normalizeCardinal(playerOppFacing);
    }
    if (face == 0 || face == 1) {
        return normalizeCardinal(playerOppFacing);
    }
    return normalizeCardinal(faceCardinal);
}

// ---------------------------------------------------------------------------
// Multi-box AABB geometry, exact ray-AABB slab clipper & wireframe contours
// ---------------------------------------------------------------------------

struct Box3 {
    glm::dvec3 min{};
    glm::dvec3 max{};
    constexpr bool operator==(Box3 const&) const = default;
};

struct BedrockBlockBox {
    std::array<int, 3> origin{};
    std::array<int, 3> size{};
    constexpr bool operator==(BedrockBlockBox const&) const = default;
};

// Bedrock block JSON origin/size uses world +X directly around center 8 (no X mirror).
inline BedrockBlockBox box3ToBedrockBox(Box3 const& b) {
    auto r = [](double v) { return static_cast<int>(std::llround(v)); };
    return BedrockBlockBox{
        {r(b.min.x * 16.0 - 8.0), r(b.min.y * 16.0), r(b.min.z * 16.0 - 8.0)},
        {r((b.max.x - b.min.x) * 16.0), r((b.max.y - b.min.y) * 16.0), r((b.max.z - b.min.z) * 16.0)},
    };
}

// Legacy minecraft:selection_box mirrors X around 0.5 in BlockSelectionBoxDescription::initializeComponent.
inline BedrockBlockBox box3ToBedrockSelectionBox(Box3 const& b) {
    auto r = [](double v) { return static_cast<int>(std::llround(v)); };
    return BedrockBlockBox{
        {r(8.0 - b.max.x * 16.0), r(b.min.y * 16.0), r(b.min.z * 16.0 - 8.0)},
        {r((b.max.x - b.min.x) * 16.0), r((b.max.y - b.min.y) * 16.0), r((b.max.z - b.min.z) * 16.0)},
    };
}

struct RayHitBox {
    bool       hit = false;
    double     t   = 0.0;
    glm::dvec3 localPos{};
    uint8_t    face = 0; // 0=down, 1=up, 2=north(-Z), 3=south(+Z), 4=west(-X), 5=east(+X)
};

inline RayHitBox rayClipBoxes(std::span<Box3 const> boxes, glm::dvec3 localFrom, glm::dvec3 localTo) {
    RayHitBox        best;
    double           bestT = std::numeric_limits<double>::infinity();
    glm::dvec3 const dir   = localTo - localFrom;

    for (auto const& box : boxes) {
        double  tMin    = 0.0;
        double  tMax    = 1.0;
        uint8_t hitFace = 255;
        bool    missed  = false;

        for (int axis = 0; axis < 3; ++axis) {
            double const o = localFrom[axis];
            double const d = dir[axis];
            if (std::abs(d) < 1e-12) {
                if (o < box.min[axis] || o > box.max[axis]) {
                    missed = true;
                    break;
                }
                continue;
            }
            double  inv = 1.0 / d;
            double  t0  = (box.min[axis] - o) * inv;
            double  t1  = (box.max[axis] - o) * inv;
            uint8_t f0  = static_cast<uint8_t>(axis == 0 ? 4 : (axis == 1 ? 0 : 2));
            uint8_t f1  = static_cast<uint8_t>(axis == 0 ? 5 : (axis == 1 ? 1 : 3));
            if (t0 > t1) {
                std::swap(t0, t1);
                std::swap(f0, f1);
            }
            if (t0 > tMin) {
                tMin    = t0;
                hitFace = f0;
            }
            if (t1 < tMax) {
                tMax = t1;
            }
            if (tMin > tMax) {
                missed = true;
                break;
            }
        }
        if (missed) continue;

        if (hitFace == 255) {
            double const ax = std::abs(dir.x);
            double const ay = std::abs(dir.y);
            double const az = std::abs(dir.z);
            if (ay >= ax && ay >= az) hitFace = dir.y >= 0.0 ? 0 : 1;
            else if (az >= ax) hitFace = dir.z >= 0.0 ? 2 : 3;
            else hitFace = dir.x >= 0.0 ? 4 : 5;
        }

        if (tMin < bestT) {
            bestT         = tMin;
            best.hit      = true;
            best.t        = tMin;
            best.localPos = localFrom + dir * tMin;
            best.face     = hitFace;
        }
    }
    return best;
}

namespace detail {

constexpr Box3 pxBox(double x0, double y0, double z0, double x1, double y1, double z1) {
    return {{x0 / 16.0, y0 / 16.0, z0 / 16.0}, {x1 / 16.0, y1 / 16.0, z1 / 16.0}};
}

constexpr Box3 pegboardPlateBox(std::string_view cardinal) {
    if (cardinal == "south") return pxBox(0, 0, 0, 16, 16, 3);
    if (cardinal == "west") return pxBox(13, 0, 0, 16, 16, 16);
    if (cardinal == "east") return pxBox(0, 0, 0, 3, 16, 16);
    return pxBox(0, 0, 13, 16, 16, 16);
}

} // namespace detail

inline std::vector<Box3> targetShapeBoxes(std::string_view cardinal, int part, bool stand) {
    if (part != 0) {
        if (!stand) return {};
        bool const xAxis = (cardinal == "east" || cardinal == "west");
        return {xAxis ? detail::pxBox(6, 0, 2, 10, 16, 14) : detail::pxBox(2, 0, 6, 14, 16, 10)};
    }
    if (!stand) {
        return {detail::pxBox(6, 0, 6, 10, 4, 10)};
    }
    bool const xAxis = (cardinal == "east" || cardinal == "west");
    return {
        detail::pxBox(6, 0, 6, 10, 16, 10),
        xAxis ? detail::pxBox(6, 13, 2, 10, 16, 14) : detail::pxBox(2, 13, 6, 14, 16, 10),
    };
}

inline std::vector<Box3> pegboardShapeBoxes(std::string_view cardinal, PegboardShape shape) {
    std::vector<Box3> out;
    out.push_back(detail::pegboardPlateBox(cardinal));
    if (shape != PegboardShape::Straight) {
        out.push_back(detail::pegboardPlateBox(cornerFacing(cardinal, shape)));
    }
    return out;
}

inline std::vector<Box3> displayCaseShapeBoxes(std::string_view cardinal, bool locked, bool forOutline) {
    auto const c = normalizeCardinal(cardinal);
    if (locked) {
        if (c == "south") return {detail::pxBox(0, 0, 0, 16, 16, 12)};
        if (c == "west") return {detail::pxBox(4, 0, 0, 16, 16, 16)};
        if (c == "east") return {detail::pxBox(0, 0, 0, 12, 16, 16)};
        return {detail::pxBox(0, 0, 4, 16, 16, 16)};
    }
    if (forOutline) {
        return {detail::pegboardPlateBox(c)};
    }
    if (c == "south") {
        return {
            detail::pxBox(0, 0, 0, 16, 16, 3),
            detail::pxBox(0, 0, 0, 1, 16, 12),
            detail::pxBox(15, 0, 0, 16, 16, 12),
            detail::pxBox(0, 0, 0, 16, 1, 12),
            detail::pxBox(0, 15, 0, 16, 16, 12),
        };
    }
    if (c == "west") {
        return {
            detail::pxBox(13, 0, 0, 16, 16, 16),
            detail::pxBox(4, 0, 0, 16, 16, 1),
            detail::pxBox(4, 0, 15, 16, 16, 16),
            detail::pxBox(4, 0, 0, 16, 1, 16),
            detail::pxBox(4, 15, 0, 16, 16, 16),
        };
    }
    if (c == "east") {
        return {
            detail::pxBox(0, 0, 0, 3, 16, 16),
            detail::pxBox(0, 0, 0, 12, 16, 1),
            detail::pxBox(0, 0, 15, 12, 16, 16),
            detail::pxBox(0, 0, 0, 12, 1, 16),
            detail::pxBox(0, 15, 0, 12, 16, 16),
        };
    }
    return {
        detail::pxBox(0, 0, 13, 16, 16, 16),
        detail::pxBox(0, 0, 4, 1, 16, 16),
        detail::pxBox(15, 0, 4, 16, 16, 16),
        detail::pxBox(0, 0, 4, 16, 1, 16),
        detail::pxBox(0, 15, 4, 16, 16, 16),
    };
}

struct LineSeg {
    glm::vec3 a{};
    glm::vec3 b{};
    constexpr bool operator==(LineSeg const&) const = default;
};

namespace detail {

inline void appendBoxEdges(std::vector<LineSeg>& out, Box3 const& b) {
    float const x0 = static_cast<float>(b.min.x), y0 = static_cast<float>(b.min.y), z0 = static_cast<float>(b.min.z);
    float const x1 = static_cast<float>(b.max.x), y1 = static_cast<float>(b.max.y), z1 = static_cast<float>(b.max.z);
    out.push_back({{x0, y0, z0}, {x1, y0, z0}});
    out.push_back({{x0, y1, z0}, {x1, y1, z0}});
    out.push_back({{x0, y0, z1}, {x1, y0, z1}});
    out.push_back({{x0, y1, z1}, {x1, y1, z1}});
    out.push_back({{x0, y0, z0}, {x0, y1, z0}});
    out.push_back({{x1, y0, z0}, {x1, y1, z0}});
    out.push_back({{x0, y0, z1}, {x0, y1, z1}});
    out.push_back({{x1, y0, z1}, {x1, y1, z1}});
    out.push_back({{x0, y0, z0}, {x0, y0, z1}});
    out.push_back({{x1, y0, z0}, {x1, y0, z1}});
    out.push_back({{x0, y1, z0}, {x0, y1, z1}});
    out.push_back({{x1, y1, z0}, {x1, y1, z1}});
}

} // namespace detail

// Exact 24-segment outer T-shape contour for Target lower stand (no interior seam).
inline std::vector<LineSeg> targetLowerTWireframe(std::string_view cardinal) {
    constexpr float p0 = 6.0f / 16.0f;
    constexpr float p1 = 10.0f / 16.0f;
    constexpr float c0 = 2.0f / 16.0f;
    constexpr float c1 = 14.0f / 16.0f;
    constexpr float y0 = 0.0f;
    constexpr float y1 = 13.0f / 16.0f;
    constexpr float y2 = 1.0f;

    std::array<glm::vec2, 8> const poly{{
        {p0, y0},
        {p1, y0},
        {p1, y1},
        {c1, y1},
        {c1, y2},
        {c0, y2},
        {c0, y1},
        {p0, y1},
    }};

    bool const           xAxis = (cardinal == "east" || cardinal == "west");
    std::vector<LineSeg> out;
    out.reserve(24);
    auto makePt = [xAxis](glm::vec2 const& uv, bool back) -> glm::vec3 {
        float const d = back ? p1 : p0;
        return xAxis ? glm::vec3{d, uv.y, uv.x} : glm::vec3{uv.x, uv.y, d};
    };
    for (size_t i = 0; i < poly.size(); ++i) {
        size_t const j = (i + 1) % poly.size();
        out.push_back({makePt(poly[i], false), makePt(poly[j], false)});
        out.push_back({makePt(poly[i], true), makePt(poly[j], true)});
        out.push_back({makePt(poly[i], false), makePt(poly[i], true)});
    }
    return out;
}

// Exact outer contour for pegboard straight (12 edges) or L-corner (18 edges, no interior seam).
inline std::vector<LineSeg> pegboardCornerWireframe(std::string_view cardinal, PegboardShape shape) {
    std::vector<LineSeg> out;
    if (shape == PegboardShape::Straight) {
        out.reserve(12);
        detail::appendBoxEdges(out, detail::pegboardPlateBox(cardinal));
        return out;
    }

    constexpr float t = 3.0f / 16.0f;
    constexpr float c = 13.0f / 16.0f;
    auto const      a = normalizeCardinal(cardinal);
    auto const      b = cornerFacing(a, shape);
    bool const      hasNorth = (a == "north" || b == "north");
    bool const      hasWest  = (a == "west" || b == "west");

    std::array<glm::vec2, 6> poly{};
    if (hasNorth && hasWest) {
        poly = {{{0.0f, c}, {c, c}, {c, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}}};
    } else if (hasNorth) {
        poly = {{{0.0f, 0.0f}, {t, 0.0f}, {t, c}, {1.0f, c}, {1.0f, 1.0f}, {0.0f, 1.0f}}};
    } else if (hasWest) {
        poly = {{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {c, 1.0f}, {c, t}, {0.0f, t}}};
    } else {
        poly = {{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, t}, {t, t}, {t, 1.0f}, {0.0f, 1.0f}}};
    }

    out.reserve(18);
    for (size_t i = 0; i < poly.size(); ++i) {
        size_t const j = (i + 1) % poly.size();
        out.push_back({{poly[i].x, 0.0f, poly[i].y}, {poly[j].x, 0.0f, poly[j].y}});
        out.push_back({{poly[i].x, 1.0f, poly[i].y}, {poly[j].x, 1.0f, poly[j].y}});
        out.push_back({{poly[i].x, 0.0f, poly[i].y}, {poly[i].x, 1.0f, poly[i].y}});
    }
    return out;
}

// 12 edges of Java GunPegboardSlotHelper / GunDisplayCaseSlotHelper highlight box.
inline std::vector<LineSeg> slotHighlightWireframe(std::string_view slotCardinal, int localSlot0to15) {
    constexpr double kPlateThickness = 3.0 / 16.0;
    constexpr double kLineOffset     = 0.004;
    constexpr double kLineDepth      = 0.0125;
    constexpr double kInflate        = 0.002;

    int const    clamped = std::clamp(localSlot0to15, 0, 15);
    int const    row     = clamped / 4;
    int const    col     = clamped % 4;
    double const minU    = static_cast<double>(col) / 4.0;
    double const maxU    = static_cast<double>(col + 1) / 4.0;
    double const minY    = static_cast<double>(row) / 4.0;
    double const maxY    = static_cast<double>(row + 1) / 4.0;

    double x0 = minU, x1 = maxU, z0 = 0.0, z1 = 0.0;
    auto const c = normalizeCardinal(slotCardinal);
    if (c == "south") {
        x0 = 1.0 - maxU;
        x1 = 1.0 - minU;
        z0 = kPlateThickness + kLineOffset;
        z1 = kPlateThickness + kLineOffset + kLineDepth;
    } else if (c == "east") {
        x0 = kPlateThickness + kLineOffset;
        x1 = kPlateThickness + kLineOffset + kLineDepth;
        z0 = minU;
        z1 = maxU;
    } else if (c == "west") {
        x0 = 1.0 - kPlateThickness - kLineOffset - kLineDepth;
        x1 = 1.0 - kPlateThickness - kLineOffset;
        z0 = 1.0 - maxU;
        z1 = 1.0 - minU;
    } else {
        x0 = minU;
        x1 = maxU;
        z0 = 1.0 - kPlateThickness - kLineOffset - kLineDepth;
        z1 = 1.0 - kPlateThickness - kLineOffset;
    }

    Box3 const box{
        {x0 - kInflate, minY - kInflate, z0 - kInflate},
        {x1 + kInflate, maxY + kInflate, z1 + kInflate},
    };
    std::vector<LineSeg> out;
    out.reserve(12);
    detail::appendBoxEdges(out, box);
    return out;
}

// ---------------------------------------------------------------------------
// Pegboard & DisplayCase slot mapping, transforms & placement rules
// ---------------------------------------------------------------------------

constexpr bool isPegboardSlotActive(PegboardShape shape, int slot) {
    if (slot < 0 || slot >= 32) return false;
    bool const secondFace = slot >= 16;
    if (shape == PegboardShape::Straight) return !secondFace;
    int const  column        = slot % 4;
    bool const left          = (shape == PegboardShape::CornerLeft);
    int const  blockedColumn = (left == secondFace) ? 0 : 3;
    return column != blockedColumn;
}

constexpr std::string_view displaySlotFacing(std::string_view cardinal, PegboardShape shape, int slot) {
    if (slot < 16 || shape == PegboardShape::Straight) {
        return normalizeCardinal(cardinal);
    }
    return cornerFacing(cardinal, shape);
}

inline std::optional<int> pegboardHitToSlot(
    std::string_view cardinal,
    PegboardShape    shape,
    glm::dvec3       localHit
) {
    constexpr double kPlateThickness = 3.0 / 16.0;
    auto onDisplayFace = [](std::string_view f, double x, double z) {
        double depth = 1.0 - z;
        if (f == "south") depth = z;
        else if (f == "east") depth = x;
        else if (f == "west") depth = 1.0 - x;
        return std::abs(depth - kPlateThickness) < 0.01;
    };

    double const x = localHit.x;
    double const y = localHit.y;
    double const z = localHit.z;

    std::string_view face       = normalizeCardinal(cardinal);
    int              faceOffset = 0;
    if (shape != PegboardShape::Straight) {
        if (!onDisplayFace(face, x, z)) {
            face = cornerFacing(face, shape);
            if (!onDisplayFace(face, x, z)) return std::nullopt;
            faceOffset = 16;
        }
    }

    double u = x;
    if (face == "south") u = 1.0 - x;
    else if (face == "east") u = z;
    else if (face == "west") u = 1.0 - z;

    if (u < -1e-4 || u > 1.0 + 1e-4 || y < -1e-4 || y > 1.0 + 1e-4) {
        return std::nullopt;
    }
    double const cu   = std::clamp(u, 0.0, 1.0 - 1e-9);
    double const cy   = std::clamp(y, 0.0, 1.0 - 1e-9);
    int const    col  = std::min(static_cast<int>(cu * 4.0), 3);
    int const    row  = std::min(static_cast<int>(cy * 4.0), 3);
    int const    slot = faceOffset + row * 4 + col;
    return isPegboardSlotActive(shape, slot) ? std::optional<int>(slot) : std::nullopt;
}

inline std::optional<int> displayCaseHitToSlot(std::string_view cardinal, glm::dvec3 localHit) {
    auto const   face = normalizeCardinal(cardinal);
    double const x    = localHit.x;
    double const y    = localHit.y;
    double const z    = localHit.z;

    double u = x;
    if (face == "south") u = 1.0 - x;
    else if (face == "east") u = z;
    else if (face == "west") u = 1.0 - z;

    if (u < -1e-4 || u > 1.0 + 1e-4 || y < -1e-4 || y > 1.0 + 1e-4) {
        return std::nullopt;
    }
    double const cu  = std::clamp(u, 0.0, 1.0 - 1e-9);
    double const cy  = std::clamp(y, 0.0, 1.0 - 1e-9);
    int const    col = std::min(static_cast<int>(cu * 4.0), 3);
    int const    row = std::min(static_cast<int>(cy * 4.0), 3);
    return row * 4 + col;
}

// DisplayItemTransforms.java: translate(0.5,0.5,0.5) * rotY(yaw) * translate(x, y, 0.25) * rotZ(rot*45) * scale(0.5).
inline glm::mat4 displaySlotWorldMatrix(
    std::string_view cardinal,
    PegboardShape    shape,
    int              slot,
    int              rotationSteps
) {
    auto const  slotFace  = displaySlotFacing(cardinal, shape, slot);
    int const   localSlot = ((slot % 16) + 16) % 16;
    int const   row       = localSlot / 4;
    int const   col       = localSlot % 4;
    float const x         = (static_cast<float>(col) + 0.5f) / 4.0f - 0.5f;
    float const y         = (static_cast<float>(row) + 0.5f) / 4.0f - 0.5f;
    float const yaw       = model::workbench::blockYawDegrees(slotFace);
    int const   rot       = ((rotationSteps % 8) + 8) % 8;

    glm::mat4 m(1.0f);
    m = glm::translate(m, {0.5f, 0.5f, 0.5f});
    if (yaw != 0.0f) {
        m = glm::rotate(m, glm::radians(yaw), {0.0f, 1.0f, 0.0f});
    }
    m = glm::translate(m, {x, y, 0.25f});
    if (rot != 0) {
        m = glm::rotate(m, glm::radians(static_cast<float>(rot) * 45.0f), {0.0f, 0.0f, 1.0f});
    }
    return glm::scale(m, {0.5f, 0.5f, 0.5f});
}

template <class TagCheckFn>
inline bool canPlaceOnPegboard(
    std::string_view                itemName,
    bool                            isGun,
    bool                            isAttachment,
    bool                            isAmmo,
    std::vector<std::string> const& whitelist,
    std::vector<std::string> const& blacklist,
    TagCheckFn const&               hasNativeTag
) {
    if (itemName.empty()) return false;
    auto hasTagOrPackTag = [&](std::string_view tag) {
        return gun::configlist::invokeTagCheck(hasNativeTag, tag);
    };
    if (gun::configlist::matchesItemList(itemName, hasTagOrPackTag, blacklist)) return false;
    if (hasTagOrPackTag("tacz:gun_pegboard/blacklist")) return false;
    if (gun::configlist::matchesItemList(itemName, hasTagOrPackTag, whitelist)) return true;
    if (hasTagOrPackTag("tacz:gun_pegboard/whitelist")) return true;
    return isGun || isAttachment || isAmmo || itemName == "tacz:ammo_box";
}

constexpr bool canPlaceOnPegboard(std::string_view itemName, bool isGun, bool isAttachment, bool isAmmo) {
    if (itemName.empty()) return false;
    return isGun || isAttachment || isAmmo || itemName == "tacz:ammo_box";
}

// ---------------------------------------------------------------------------
// Minecraft DyeColor RGB table & DyeableLeatherItem.dyeArmor mixing
// ---------------------------------------------------------------------------

inline std::optional<int> dyeColorFromItemName(std::string_view itemName) {
    static constexpr std::array<std::pair<std::string_view, int>, 17> kDyes{{
        {"minecraft:white_dye", 0xF9FFFE},
        {"minecraft:orange_dye", 0xF9801D},
        {"minecraft:magenta_dye", 0xC74EBD},
        {"minecraft:light_blue_dye", 0x3AB3DA},
        {"minecraft:yellow_dye", 0xFED83D},
        {"minecraft:lime_dye", 0x80C71F},
        {"minecraft:pink_dye", 0xF38BAA},
        {"minecraft:gray_dye", 0x474F52},
        {"minecraft:light_gray_dye", 0x9D9D97},
        {"minecraft:silver_dye", 0x9D9D97},
        {"minecraft:cyan_dye", 0x169C9C},
        {"minecraft:purple_dye", 0x8932B8},
        {"minecraft:blue_dye", 0x3C44AA},
        {"minecraft:brown_dye", 0x835432},
        {"minecraft:green_dye", 0x5E7C16},
        {"minecraft:red_dye", 0xB02E26},
        {"minecraft:black_dye", 0x1D1D21},
    }};
    for (auto const& [name, rgb] : kDyes) {
        if (itemName == name) return rgb;
    }
    return std::nullopt;
}

inline std::optional<int> mixDyeColors(std::optional<int> baseColor, std::span<int const> dyeColors) {
    if (dyeColors.empty()) {
        return baseColor ? std::optional<int>(*baseColor & 0xFFFFFF) : std::nullopt;
    }
    int sumR  = 0;
    int sumG  = 0;
    int sumB  = 0;
    int maxC  = 0;
    int count = 0;

    auto addRgb = [&](int rgb) {
        int const r = (rgb >> 16) & 0xFF;
        int const g = (rgb >> 8) & 0xFF;
        int const b = rgb & 0xFF;
        maxC += std::max({r, g, b});
        sumR += r;
        sumG += g;
        sumB += b;
        ++count;
    };

    if (baseColor) {
        addRgb(*baseColor & 0xFFFFFF);
    }
    for (int dyeRgb : dyeColors) {
        addRgb(dyeRgb & 0xFFFFFF);
    }
    if (count == 0) return std::nullopt;

    int const avgR = sumR / count;
    int const avgG = sumG / count;
    int const avgB = sumB / count;
    int const avgM = std::max({avgR, avgG, avgB});
    if (avgM == 0) return 0;

    float const f3   = static_cast<float>(maxC) / static_cast<float>(count);
    float const f4   = static_cast<float>(avgM);
    int const   outR = std::clamp(static_cast<int>(static_cast<float>(avgR) * f3 / f4), 0, 255);
    int const   outG = std::clamp(static_cast<int>(static_cast<float>(avgG) * f3 / f4), 0, 255);
    int const   outB = std::clamp(static_cast<int>(static_cast<float>(avgB) * f3 / f4), 0, 255);
    return (outR << 16) | (outG << 8) | outB;
}

inline int mixDyeColor(std::optional<int> currentRgb, int dyeRgb) {
    std::array<int, 1> const single{dyeRgb};
    return mixDyeColors(currentRgb, single).value_or(0);
}

// ---------------------------------------------------------------------------
// Persistent BlockEntity JSON / Sherd codec for Pegboard & DisplayCase
// ---------------------------------------------------------------------------

struct StoredDisplaySlot {
    std::string itemName;
    std::string nbtJson;
    int         rot = 0;
    bool operator==(StoredDisplaySlot const&) const = default;
};

struct PegboardData {
    std::optional<int>                        color;
    bool                                      inheritedColor = false;
    PegboardShape                             slotShape      = PegboardShape::Straight;
    std::array<std::optional<StoredDisplaySlot>, 32> slots{};
    bool operator==(PegboardData const&) const = default;
};

struct DisplayCaseData {
    std::array<std::optional<StoredDisplaySlot>, 16> slots{};
    bool operator==(DisplayCaseData const&) const = default;
};

namespace detail {

inline void writeDisplaySlotArray(nlohmann::json& arr, std::span<std::optional<StoredDisplaySlot> const> slots) {
    arr = nlohmann::json::array();
    for (size_t i = 0; i < slots.size(); ++i) {
        if (!slots[i] || slots[i]->itemName.empty()) continue;
        nlohmann::json entry = nlohmann::json::object();
        entry["s"]           = static_cast<int>(i);
        entry["i"]           = slots[i]->itemName;
        if (!slots[i]->nbtJson.empty()) entry["n"] = slots[i]->nbtJson;
        int const r = ((slots[i]->rot % 8) + 8) % 8;
        if (r != 0) entry["r"] = r;
        arr.push_back(std::move(entry));
    }
}

inline void readDisplaySlotArray(nlohmann::json const& arr, std::span<std::optional<StoredDisplaySlot>> slots) {
    if (!arr.is_array()) return;
    for (auto const& entry : arr) {
        if (!entry.is_object()) continue;
        auto sIt = entry.find("s");
        auto iIt = entry.find("i");
        if (sIt == entry.end() || !sIt->is_number_integer() || iIt == entry.end() || !iIt->is_string()) continue;
        int const idx = sIt->get<int>();
        if (idx < 0 || static_cast<size_t>(idx) >= slots.size()) continue;
        auto const& itemName = iIt->get_ref<std::string const&>();
        if (itemName.empty()) continue;

        StoredDisplaySlot slot;
        slot.itemName = itemName;
        if (auto nIt = entry.find("n"); nIt != entry.end() && nIt->is_string()) {
            slot.nbtJson = nIt->get<std::string>();
        }
        if (auto rIt = entry.find("r"); rIt != entry.end() && rIt->is_number_integer()) {
            slot.rot = ((rIt->get<int>() % 8) + 8) % 8;
        }
        slots[static_cast<size_t>(idx)] = std::move(slot);
    }
}

} // namespace detail

inline std::string encodePegboardData(PegboardData const& data) {
    nlohmann::json j = nlohmann::json::object();
    if (data.color) j["c"] = (*data.color & 0xFFFFFF);
    if (data.color && data.inheritedColor) j["ic"] = true;
    if (data.slotShape != PegboardShape::Straight) j["ss"] = pegboardShapeToString(data.slotShape);
    nlohmann::json items;
    detail::writeDisplaySlotArray(items, data.slots);
    if (!items.empty()) j["it"] = std::move(items);
    return std::string(PegboardDataPrefix) + j.dump();
}

inline std::optional<PegboardData> decodePegboardData(std::string_view encoded) {
    if (!encoded.starts_with(PegboardDataPrefix)) return std::nullopt;
    auto parsed = nlohmann::json::parse(encoded.substr(PegboardDataPrefix.size()), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;

    PegboardData out;
    if (auto it = parsed.find("c"); it != parsed.end() && it->is_number_integer()) {
        int const c = it->get<int>();
        if (c >= 0) out.color = c & 0xFFFFFF;
    }
    if (out.color) {
        if (auto it = parsed.find("ic"); it != parsed.end() && it->is_boolean()) {
            out.inheritedColor = it->get<bool>();
        }
    }
    if (auto it = parsed.find("ss"); it != parsed.end() && it->is_string()) {
        out.slotShape = parsePegboardShape(it->get_ref<std::string const&>());
    }
    if (auto it = parsed.find("it"); it != parsed.end()) {
        detail::readDisplaySlotArray(*it, out.slots);
    }
    return out;
}

inline std::string encodeDisplayCaseData(DisplayCaseData const& data) {
    nlohmann::json j = nlohmann::json::object();
    nlohmann::json items;
    detail::writeDisplaySlotArray(items, data.slots);
    if (!items.empty()) j["it"] = std::move(items);
    return std::string(DisplayCaseDataPrefix) + j.dump();
}

inline std::optional<DisplayCaseData> decodeDisplayCaseData(std::string_view encoded) {
    if (!encoded.starts_with(DisplayCaseDataPrefix)) return std::nullopt;
    auto parsed = nlohmann::json::parse(encoded.substr(DisplayCaseDataPrefix.size()), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;

    DisplayCaseData out;
    if (auto it = parsed.find("it"); it != parsed.end()) {
        detail::readDisplaySlotArray(*it, out.slots);
    }
    return out;
}

inline std::array<std::string, 4> packSherdSlots(std::string_view prefix, std::string_view payload) {
    std::array<std::string, 4> out{};
    if (payload.starts_with(prefix)) {
        payload = payload.substr(prefix.size());
    }
    constexpr size_t kMaxChunk0 = 32000;
    constexpr size_t kMaxChunkN = 32000;
    size_t const     c0         = std::min(payload.size(), kMaxChunk0);
    out[0]                      = std::string(prefix) + std::string(payload.substr(0, c0));
    size_t offset               = c0;
    for (size_t i = 1; i < 4 && offset < payload.size(); ++i) {
        size_t const len = std::min(payload.size() - offset, kMaxChunkN);
        out[i]           = std::string(payload.substr(offset, len));
        offset += len;
    }
    return out;
}

inline std::optional<std::string> unpackSherdSlots(
    std::array<std::string, 4> const& sherds,
    std::string_view                  prefix
) {
    if (!sherds[0].starts_with(prefix)) return std::nullopt;
    std::string out = sherds[0];
    for (size_t i = 1; i < 4; ++i) {
        out += sherds[i];
    }
    return out;
}

} // namespace tacz::model::blocks
