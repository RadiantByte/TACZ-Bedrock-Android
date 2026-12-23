#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "gun/LaserColor.h"
#include "model/GeoModel.h"

namespace tacz::model::laser {

inline constexpr char AdditiveMaterial[] = "entity_beam_additive";
inline constexpr char AdditiveMaterialGroupName[] = "switchable";
inline constexpr bool usesAdditiveMaterial(int /*lighting*/) { return true; }

inline constexpr bool isGunLaserBone(std::string_view name) {
    return name == "laser_beam";
}

inline constexpr bool isAttachmentLaserBone(std::string_view name) {
    if (isGunLaserBone(name)) return true;
    constexpr std::string_view prefix = "laser_beam_";
    if (!name.starts_with(prefix) || name.size() == prefix.size()) return false;
    for (char digit : name.substr(prefix.size())) {
        if (digit < '0' || digit > '9') return false;
    }
    return true;
}

inline std::vector<int> attachmentLaserBones(GeoModel const& model) {
    std::vector<int> bones;
    for (std::size_t i = 0; i < model.bones.size(); ++i) {
        if (isAttachmentLaserBone(model.bones[i].name)) bones.push_back(static_cast<int>(i));
    }
    return bones;
}

inline int gunLaserBone(GeoModel const& model) {
    return model.find("laser_beam");
}

struct BeamDimensions {
    float length;
    float width;
};

inline std::optional<BeamDimensions> firstPersonDimensions(std::optional<gun::laser::Config> const& config = std::nullopt) {
    auto settings = config.value_or(gun::laser::Config{});
    if (settings.length <= 0 || !std::isfinite(settings.width) || settings.width <= 0.f) return std::nullopt;
    return BeamDimensions{static_cast<float>(settings.length), settings.width};
}

inline std::optional<BeamDimensions> thirdPersonDimensions(std::optional<gun::laser::Config> const& config = std::nullopt) {
    auto settings = config.value_or(gun::laser::Config{});
    float length = settings.thirdPersonLength;
    float width = settings.thirdPersonWidth;
    if (!std::isfinite(length) || length <= 0.f || !std::isfinite(width) || width <= 0.f) return std::nullopt;
    return BeamDimensions{length, width};
}

struct BeamVertex {
    glm::vec3 pos;
    glm::vec2 uv;
    glm::vec3 normal;
    float alpha;
};

// Four open sides in Java BeamRenderer's order, with a reversed quad on each side.
inline std::array<BeamVertex, 32> unitBeamVertices(bool fadeOut = true) {
    constexpr std::array<glm::vec2, 4> corners{{{-.5f, -.5f}, {-.5f, .5f}, {.5f, .5f}, {.5f, -.5f}}};
    constexpr std::array<glm::vec3, 4> normals{{{-1, 0, 0}, {0, 1, 0}, {1, 0, 0}, {0, -1, 0}}};
    std::array<BeamVertex, 32> vertices;
    const float endAlpha = fadeOut ? 0.f : 1.f;
    for (std::size_t side = 0; side < corners.size(); ++side) {
        auto from = corners[side];
        auto to = corners[(side + 1) % corners.size()];
        auto normal = normals[side];
        auto* quad = vertices.data() + side * 8;
        quad[0] = {{from, 0}, {0, 0}, normal, 1.f};
        quad[1] = {{to, 0}, {0, 1}, normal, 1.f};
        quad[2] = {{to, -1}, {1, 1}, normal, endAlpha};
        quad[3] = {{from, -1}, {1, 0}, normal, endAlpha};
        for (std::size_t i = 0; i < 4; ++i) {
            quad[4 + i] = quad[3 - i];
            quad[4 + i].normal = -normal;
        }
    }
    return vertices;
}

inline std::array<Vertex, 32> unitBeamQuadVertices() {
    auto const src = unitBeamVertices(true);
    std::array<Vertex, 32> out{};
    for (std::size_t i = 0; i < src.size(); ++i) {
        out[i] = Vertex{src[i].pos, src[i].uv, src[i].normal};
    }
    return out;
}

inline float beamFadeAlpha(float u, bool fadeOut) {
    return fadeOut ? std::clamp(1.0f - u, 0.0f, 1.0f) : 1.0f;
}

inline glm::vec3 normalizedRgb(int color) {
    auto rgb = static_cast<unsigned>(gun::laser::rgb(color));
    return {float(rgb >> 16) / 255.f, float((rgb >> 8) & 0xff) / 255.f, float(rgb & 0xff) / 255.f};
}

inline int resolveColor(std::optional<int> previewColor, int resolvedItemColor) {
    return previewColor.value_or(resolvedItemColor);
}

inline std::vector<Vertex> transformBeamVertices(std::span<Vertex const> src, glm::mat4 const& xform) {
    std::vector<Vertex> out;
    out.reserve(src.size());
    glm::mat3 const nmat(xform);
    for (auto const& v : src) {
        Vertex tv = v;
        tv.pos    = glm::vec3(xform * glm::vec4(v.pos, 1.0f));
        glm::vec3 const tn = nmat * v.normal;
        float const     nl = glm::length(tn);
        tv.normal = (nl > 1e-6f && std::isfinite(nl)) ? (tn / nl) : v.normal;
        out.push_back(tv);
    }
    return out;
}

} // namespace tacz::model::laser
