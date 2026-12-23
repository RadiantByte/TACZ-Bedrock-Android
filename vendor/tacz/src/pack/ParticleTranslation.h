#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "pack/ResourceId.h"

namespace tacz::pack {

inline constexpr std::size_t MaxSmokeDirections = 4;

struct SmokeDirectionConfig {
    std::size_t count = 0;
    std::array<glm::vec3, MaxSmokeDirections> directions{}; // +X right, +Y up, -Z forward
    float spread = 0.35f;
    bool angleMode = false;
};

std::optional<SmokeDirectionConfig> parseSmokeDirectionConfig(nlohmann::json const& obj);

struct SmokeDirectionBasis {
    glm::vec3 dir{0, 0, 1};
    glm::vec3 u{1, 0, 0};
    glm::vec3 v{0, 1, 0};
    bool valid = false;
};

SmokeDirectionBasis computeSmokeDirectionBasis(glm::vec3 rawDir);

struct WorldSmokeDirections {
    std::size_t count = 0;
    std::array<SmokeDirectionBasis, MaxSmokeDirections> bases{};
    float spread = 0.f;
    bool angleMode = false;
};

WorldSmokeDirections resolveWorldSmokeDirections(std::optional<SmokeDirectionConfig> const& config,
    glm::vec3 right, glm::vec3 up, glm::vec3 back);

// Invalid FOVs use the neutral scale.
float firstPersonWorldParticleScale(float modelFovDeg, float worldFovDeg);

struct TranslatedParticle {
    std::string identifier;
    std::string bedrockMaterial;
    std::optional<ResourceId> textureId;
    std::string runtimeTexturePath;
    nlohmann::json componentsJson;
    bool hasSbmSmokeDirection = false;
};

std::optional<TranslatedParticle> translateGunPackParticle(nlohmann::json const& raw, std::string_view runtimePrefix);
nlohmann::json makeDirectedSmokeComponents(nlohmann::json const& baseComponents);

// ResourceId accepts dots and slashes. Pack files need nonempty relative path segments.
bool isParticleAssetId(ResourceId const& id);

} // namespace tacz::pack
