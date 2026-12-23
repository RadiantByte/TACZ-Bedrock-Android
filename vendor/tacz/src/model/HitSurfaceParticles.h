#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "model/BulletHole.h"

namespace tacz::model::hitparticle {

inline constexpr int   MaxBlockParticleCount          = 32;
inline constexpr int   MaxDisplayParticleCountPerHit  = 64;
inline constexpr int   DefaultBlockParticleCount      = 3;
inline constexpr float DefaultSurfaceOffset           = 0.03f;
inline constexpr float DefaultRandomOffset            = 0.01f;
inline constexpr float DefaultBlockNormalSpeed        = 0.14f;
inline constexpr float DefaultBlockRandomSpeed        = 0.015f;
inline constexpr float DefaultBlockSpreadAngle        = 30.0f;

inline constexpr int   MaxCount       = 32;
inline constexpr int   MaxLifeTime    = 200;
inline constexpr float MaxOffset      = 1.0f;
inline constexpr float MaxSpeed       = 2.0f;
inline constexpr float MaxSpreadAngle = 89.0f;

inline constexpr glm::vec3 DefaultDustColor{1.0f, 0.35f, 0.1f};
inline constexpr std::string_view HitCloudEffectId     = "tacz:hit_surface_cloud";
inline constexpr std::string_view HitCloudResourcePath = "particles/tacz/hit_surface_cloud.particle.json";

struct HitSurfaceParticle {
    std::string                name;
    int                        count = 1;
    std::optional<int>         countMin;
    std::optional<int>         countMax;
    std::optional<int>         countRangeMin;
    std::optional<int>         countRangeMax;
    int                        lifeTime = 20;
    std::optional<std::string> color;
    std::optional<float>       alpha;
    std::optional<float>       scale;
    float                      surfaceOffset = 0.03f;
    float                      randomOffset  = 0.0f;
    float                      normalSpeed   = 0.08f;
    float                      randomSpeed   = 0.02f;
    float                      spreadAngle   = 30.0f;

    int clampedCount() const { return std::clamp(count, 0, MaxCount); }
    int clampedCountMin() const {
        if (countRangeMin) return std::clamp(*countRangeMin, 0, MaxCount);
        return countMin ? std::clamp(*countMin, 0, MaxCount) : clampedCount();
    }
    int clampedCountMax() const {
        if (countRangeMax) return std::clamp(*countRangeMax, 0, MaxCount);
        return countMax ? std::clamp(*countMax, 0, MaxCount) : clampedCount();
    }
    int   clampedLifeTime() const { return std::clamp(lifeTime, 1, MaxLifeTime); }
    float clampedSurfaceOffset() const { return std::clamp(surfaceOffset, 0.0f, MaxOffset); }
    float clampedRandomOffset() const { return std::clamp(randomOffset, 0.0f, MaxOffset); }
    float clampedNormalSpeed() const { return std::clamp(normalSpeed, 0.0f, MaxSpeed); }
    float clampedRandomSpeed() const { return std::clamp(randomSpeed, 0.0f, MaxSpeed); }
    float clampedSpreadAngle() const { return std::clamp(spreadAngle, 0.0f, MaxSpreadAngle); }
};

inline std::string_view trimAscii(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

inline std::optional<int> readInt(nlohmann::json const& obj, char const* key) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null() || !it->is_number()) return std::nullopt;
    double const v = it->get<double>();
    if (!std::isfinite(v)) return std::nullopt;
    return static_cast<int>(v);
}

inline std::optional<float> readFloat(nlohmann::json const& obj, char const* key) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null() || !it->is_number()) return std::nullopt;
    float const v = it->get<float>();
    if (!std::isfinite(v)) return std::nullopt;
    return v;
}

inline std::optional<HitSurfaceParticle> parseEntry(nlohmann::json const& j) {
    try {
        if (!j.is_object()) return std::nullopt;
        auto nameIt = j.find("name");
        if (nameIt == j.end() || !nameIt->is_string()) return std::nullopt;
        HitSurfaceParticle p;
        p.name = nameIt->get<std::string>();
        if (trimAscii(p.name).empty()) return std::nullopt;
        if (auto v = readInt(j, "count")) p.count = *v;
        p.countMin = readInt(j, "count_min");
        p.countMax = readInt(j, "count_max");
        if (auto rangeIt = j.find("count_range"); rangeIt != j.end() && rangeIt->is_array()) {
            if (!rangeIt->empty() && !(*rangeIt)[0].is_null() && (*rangeIt)[0].is_number()) {
                double const v = (*rangeIt)[0].get<double>();
                if (std::isfinite(v)) p.countRangeMin = static_cast<int>(v);
            }
            if (rangeIt->size() > 1 && !(*rangeIt)[1].is_null() && (*rangeIt)[1].is_number()) {
                double const v = (*rangeIt)[1].get<double>();
                if (std::isfinite(v)) p.countRangeMax = static_cast<int>(v);
            }
        }
        if (auto v = readInt(j, "life_time")) p.lifeTime = *v;
        if (auto colorIt = j.find("color"); colorIt != j.end() && colorIt->is_string()) {
            p.color = colorIt->get<std::string>();
        }
        p.alpha = readFloat(j, "alpha");
        p.scale = readFloat(j, "scale");
        if (auto v = readFloat(j, "surface_offset")) p.surfaceOffset = *v;
        if (auto v = readFloat(j, "random_offset")) p.randomOffset = *v;
        if (auto v = readFloat(j, "normal_speed")) p.normalSpeed = *v;
        if (auto v = readFloat(j, "random_speed")) p.randomSpeed = *v;
        if (auto v = readFloat(j, "spread_angle")) p.spreadAngle = *v;
        return p;
    } catch (...) {
        return std::nullopt;
    }
}

inline std::vector<HitSurfaceParticle> parseList(nlohmann::json const& j) {
    std::vector<HitSurfaceParticle> out;
    if (!j.is_array()) return out;
    for (auto const& item : j) {
        if (auto parsed = parseEntry(item)) out.push_back(std::move(*parsed));
    }
    return out;
}

inline std::optional<glm::vec3> parseColorHex(std::string_view text) {
    text = trimAscii(text);
    if (text.empty()) return std::nullopt;
    if (text.starts_with('#')) text.remove_prefix(1);
    else if (text.starts_with("0x") || text.starts_with("0X")) text.remove_prefix(2);
    if (text.size() != 6) return std::nullopt;
    uint32_t value = 0;
    for (char c : text) {
        int digit = -1;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        if (digit < 0) return std::nullopt;
        value = (value << 4) | static_cast<uint32_t>(digit);
    }
    return glm::vec3{
        static_cast<float>((value >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((value >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(value & 0xFFu) / 255.0f
    };
}

inline std::string normalizeParticleId(std::string_view raw) {
    raw = trimAscii(raw);
    if (raw.empty()) return {};
    size_t end = 0;
    while (end < raw.size() && !std::isspace(static_cast<unsigned char>(raw[end]))) ++end;
    std::string token(raw.substr(0, end));
    for (char& c : token) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (token.find(':') == std::string::npos) return "minecraft:" + token;
    return token;
}

inline bool usesScaleInParticleOptions(std::string_view name) {
    std::string const id = normalizeParticleId(name);
    return id == "minecraft:dust" || id == "minecraft:dust_color_transition";
}

inline float positiveScale(HitSurfaceParticle const& p) {
    return p.scale ? std::max(*p.scale, 0.0f) : 1.0f;
}

enum class Kind { Unsupported, Block, FallingDust, Dust, DustColorTransition, Standard };

enum class StandardId {
    None,
    Smoke,
    LargeSmoke,
    Flame,
    BlueFlame,
    Lava,
    Crit,
    ElectricSpark,
    EndRod,
    Explode,
    HugeExplosion,
    CampfireSmoke,
    CampfireSmokeTall,
    MyceliumDust,
    Portal,
    DragonBreath,
    WaterSplash,
    Bubble,
    WhiteSmoke,
    DustPlume,
    Snowflake,
    Soul,
    SculkSoul,
    Wax,
    CherryLeaves
};

struct ResolvedKind {
    Kind       kind     = Kind::Unsupported;
    StandardId standard = StandardId::None;
};

inline ResolvedKind classifyParticle(std::string_view rawName) {
    std::string const id = normalizeParticleId(rawName);
    if (id.empty() || id == "minecraft:item") return {};
    if (id == "minecraft:block") return {Kind::Block, StandardId::None};
    if (id == "minecraft:falling_dust") return {Kind::FallingDust, StandardId::None};
    if (id == "minecraft:dust") return {Kind::Dust, StandardId::None};
    if (id == "minecraft:dust_color_transition") return {Kind::DustColorTransition, StandardId::None};
    if (id == "minecraft:smoke") return {Kind::Standard, StandardId::Smoke};
    if (id == "minecraft:large_smoke") return {Kind::Standard, StandardId::LargeSmoke};
    if (id == "minecraft:flame") return {Kind::Standard, StandardId::Flame};
    if (id == "minecraft:soul_fire_flame") return {Kind::Standard, StandardId::BlueFlame};
    if (id == "minecraft:lava") return {Kind::Standard, StandardId::Lava};
    if (id == "minecraft:crit" || id == "minecraft:enchanted_hit" || id == "minecraft:damage_indicator")
        return {Kind::Standard, StandardId::Crit};
    if (id == "minecraft:electric_spark" || id == "minecraft:flash")
        return {Kind::Standard, StandardId::ElectricSpark};
    if (id == "minecraft:end_rod") return {Kind::Standard, StandardId::EndRod};
    if (id == "minecraft:cloud" || id == "minecraft:poof" || id == "minecraft:explosion")
        return {Kind::Standard, StandardId::Explode};
    if (id == "minecraft:explosion_emitter") return {Kind::Standard, StandardId::HugeExplosion};
    if (id == "minecraft:campfire_cosy_smoke") return {Kind::Standard, StandardId::CampfireSmoke};
    if (id == "minecraft:campfire_signal_smoke") return {Kind::Standard, StandardId::CampfireSmokeTall};
    if (id == "minecraft:mycelium") return {Kind::Standard, StandardId::MyceliumDust};
    if (id == "minecraft:portal" || id == "minecraft:reverse_portal")
        return {Kind::Standard, StandardId::Portal};
    if (id == "minecraft:dragon_breath") return {Kind::Standard, StandardId::DragonBreath};
    if (id == "minecraft:splash" || id == "minecraft:rain") return {Kind::Standard, StandardId::WaterSplash};
    if (id == "minecraft:bubble" || id == "minecraft:bubble_pop") return {Kind::Standard, StandardId::Bubble};
    if (id == "minecraft:white_smoke") return {Kind::Standard, StandardId::WhiteSmoke};
    if (id == "minecraft:dust_plume") return {Kind::Standard, StandardId::DustPlume};
    if (id == "minecraft:snowflake") return {Kind::Standard, StandardId::Snowflake};
    if (id == "minecraft:soul") return {Kind::Standard, StandardId::Soul};
    if (id == "minecraft:sculk_soul") return {Kind::Standard, StandardId::SculkSoul};
    if (id == "minecraft:wax_on" || id == "minecraft:wax_off" || id == "minecraft:scrape")
        return {Kind::Standard, StandardId::Wax};
    if (id == "minecraft:cherry_leaves") return {Kind::Standard, StandardId::CherryLeaves};
    return {};
}

template <class IntFn>
inline int randomCount(HitSurfaceParticle const& particle, IntFn&& nextInt) {
    int min = particle.clampedCountMin();
    int max = particle.clampedCountMax();
    if (max < min) std::swap(min, max);
    if (max == min) return min;
    return min + nextInt(max - min + 1);
}

inline glm::dvec3 randomPosition(
    glm::dvec3 hitPos,
    uint8_t    face,
    float      surfaceOffset,
    float      randomOffset,
    glm::dvec3 gaussian3
) {
    glm::dvec3 const normal(hole::normals[std::min<uint8_t>(face, 5)]);
    glm::dvec3 const jitter = (randomOffset == 0.0f) ? glm::dvec3{0.0} : gaussian3 * static_cast<double>(randomOffset);
    return hitPos + normal * static_cast<double>(surfaceOffset) + jitter;
}

inline glm::dvec3 randomVelocity(
    uint8_t    face,
    float      normalSpeed,
    float      randomSpeed,
    float      spreadAngle,
    double     gaussT,
    double     gaussB,
    glm::dvec3 gauss3
) {
    glm::dvec3 const normal(hole::normals[std::min<uint8_t>(face, 5)]);
    glm::dvec3 const tangent = std::abs(normal.y) > 0.9
                                 ? glm::dvec3{1.0, 0.0, 0.0}
                                 : glm::normalize(glm::cross(normal, glm::dvec3{0.0, 1.0, 0.0}));
    glm::dvec3 const bitangent = glm::normalize(glm::cross(normal, tangent));
    double const     spread    = std::tan(glm::radians(static_cast<double>(spreadAngle)));
    glm::dvec3 const coneDir   = normal + tangent * (gaussT * spread) + bitangent * (gaussB * spread);
    double const     coneLen   = glm::length(coneDir);
    glm::dvec3 const unitCone  = (coneLen > 1e-9) ? (coneDir / coneLen) : normal;
    glm::dvec3 const cone      = unitCone * static_cast<double>(normalSpeed);
    return cone + gauss3 * static_cast<double>(randomSpeed);
}

inline bool isCloseEnough(glm::dvec3 playerPos, glm::dvec3 hitPos, int maxDistance) {
    if (maxDistance <= 0) return true;
    glm::dvec3 const d = playerPos - hitPos;
    return glm::dot(d, d) <= static_cast<double>(maxDistance) * static_cast<double>(maxDistance);
}

inline constexpr bool usesCustomCloudEffect(StandardId id) {
    switch (id) {
    case StandardId::Smoke:
    case StandardId::LargeSmoke:
    case StandardId::Explode:
    case StandardId::WhiteSmoke:
    case StandardId::DustPlume:
        return true;
    default:
        return false;
    }
}

inline glm::vec3 resolveCloudColor(
    StandardId                      id,
    std::optional<glm::vec3> const& configuredColor,
    float                           randUnit
) {
    if (configuredColor) return *configuredColor;
    float const clamped = std::clamp(randUnit, 0.0f, 1.0f);
    if (id == StandardId::Smoke || id == StandardId::LargeSmoke) {
        float const v = 0.15f + clamped * 0.15f;
        return {v, v, v};
    }
    // Java PlayerCloudParticle base brightness: (1 - rand*0.3) ~ [0.70, 0.90] when untinted.
    float const v = 0.70f + clamped * 0.20f;
    return {v, v, v};
}

inline float resolveCloudSize(StandardId id, std::optional<float> configuredScale, float randUnit) {
    float const clamped = std::clamp(randUnit, 0.0f, 1.0f);
    // Java SingleQuadParticle starts with quadSize = 0.1f * (rand * 0.5f + 0.5f) * 2.0f -> [0.10, 0.20].
    // PlayerCloudParticle / LargeSmokeParticle / ExplodeParticle then scale by 2.5f -> [0.25, 0.50]; Smoke stays 1.0x.
    float const factor = (id == StandardId::Smoke) ? 0.1f : 0.25f;
    float const base   = factor * (0.5f * clamped + 0.5f) * 2.0f;
    float const scaled = base * (configuredScale && *configuredScale > 0.0f ? *configuredScale : 1.0f);
    return std::clamp(scaled, 0.04f, 2.0f);
}

inline float resolveCloudAccelY(StandardId id) {
    return (id == StandardId::Smoke || id == StandardId::LargeSmoke) ? 0.08f : 0.0f;
}

class HitSoundThrottle {
public:
    bool tryAcquire(uint64_t tick, std::string_view key) {
        if (key.empty()) return false;
        if (!hasTick_ || tick != lastTick_) {
            playedThisTick_.clear();
            lastTick_ = tick;
            hasTick_  = true;
        }
        return playedThisTick_.emplace(key).second;
    }

    void reset() {
        playedThisTick_.clear();
        lastTick_ = 0;
        hasTick_  = false;
    }

private:
    bool                  hasTick_  = false;
    uint64_t              lastTick_ = 0;
    std::set<std::string> playedThisTick_;
};

} // namespace tacz::model::hitparticle
