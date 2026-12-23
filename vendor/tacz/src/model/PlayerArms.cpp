#include "model/PlayerArms.h"
#include "model/SkinPixelRules.h"

#include <cmath>
#include <numbers>

#include "model/GunModelRules.h"
#include "model/PackedUV.h"

namespace tacz::model {

std::vector<Vertex> playerArmVertices(Arm side, bool slim, bool sleeve,
    glm::uvec2 textureSize, float insetTexels) {
    bool left = side == Arm::Left;
    float width = slim ? 3.0f : 4.0f;
    // Includes the vanilla part pivot, NOT a guessed shoulder-centred box. Modern left-arm
    // UVs have their own island: PlayerModel replaces the mirrored HumanoidModel left arm.
    glm::vec3 origin{left ? 4.0f : (slim ? -7.0f : -8.0f), 0, -2};
    glm::vec2 uv = left ? (sleeve ? glm::vec2{48, 48} : glm::vec2{32, 48})
                        : (sleeve ? glm::vec2{40, 32} : glm::vec2{40, 16});
    auto vertices = boxVertices(origin, {width, 12, 4}, uv, {64, 64}, sleeve ? 0.25f : 0.0f);
    if (!sleeve || insetTexels == 0) return vertices;
    if (!textureSize.x || !textureSize.y || !std::isfinite(insetTexels) || insetTexels < 0)
        throw ModelError("invalid sleeve UV inset or texture size");
    for (size_t face = 0; face < vertices.size(); face += 4) {
        glm::vec2 lo(1), hi(0);
        for (size_t k = 0; k < 4; ++k) {
            lo = glm::min(lo, vertices[face + k].uv);
            hi = glm::max(hi, vertices[face + k].uv);
        }
        for (int axis = 0; axis < 2; ++axis) {
            double inset = double(insetTexels) / textureSize[axis];
            double lower = double(lo[axis]) + inset, upper = double(hi[axis]) - inset;
            if (lower >= upper) throw ModelError("sleeve UV inset collapses face");
            float first = static_cast<float>(lower);
            if (first < lower) first = std::nextafter(first, 1.0f);
            // Native ceil(uv*65535) would push the maximum edge outside the safe
            // half-texel boundary. Align inward by less than one UNORM16 step,
            // then check both float and decoded values (float multiply can round).
            float last = static_cast<float>(std::floor(upper * 65535.0) / 65535.0);
            while (last > upper || double(packUV16(last)) / 65535.0 > upper)
                last = std::nextafter(last, 0.0f);
            for (size_t k = 0; k < 4; ++k) {
                auto& value = vertices[face + k].uv[axis];
                value = value == lo[axis] ? first : last;
            }
        }
    }
    return vertices;
}

std::optional<glm::mat4> playerArmTransform(GeoModel const& model, std::span<int const> path,
    animation::Pose const& pose) {
    if (path.empty()) return std::nullopt;
    glm::mat4 result(1);
    GunRenderState state;
    for (size_t i = 0; i < path.size(); ++i) {
        auto index = path[i];
        if (index < 0 || static_cast<size_t>(index) >= model.bones.size()) return std::nullopt;
        auto const& bone = model.bones[index];
        if (i && bone.parent != path[i - 1]) return std::nullopt;
        if (!i && bone.parent != -1) return std::nullopt;
        if (i + 1 != path.size() && gunVisibility(bone,
            bone.parent < 0 ? nullptr : &model.bones[bone.parent], state) == Visit::Hide) return std::nullopt;
        auto p = pose.find(bone.name);
        result *= partTransform(bone, p == pose.end() ? nullptr : &p->second);
    }
    // LeftHandRender and RightHandRender BOTH append exactly this Z rotation. No extra
    // negative scale, guessed 0.9375 player-body scale, or independent hand sway.
    result = glm::rotate(result, std::numbers::pi_v<float>, glm::vec3{0, 0, 1});
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        if (!std::isfinite(result[c][r])) return std::nullopt;
    if (std::abs(glm::determinant(glm::mat3(result))) < 1e-12f) return std::nullopt;
    return result;
}

std::optional<glm::mat4> playerArmTransformFromFrame(GeoModel const& model,std::span<int const> path,BoneFrame const& frame) {
    if (path.empty() || frame.world.size()<model.bones.size() || frame.parentVisible.size()<model.bones.size()) return std::nullopt;
    for (size_t i=0;i<path.size();++i) {
        int index=path[i];
        if (index<0 || static_cast<size_t>(index)>=model.bones.size()
            || model.bones[index].parent!=(i ? path[i-1] : -1)) return std::nullopt;
    }
    int node=path.back();
    if (!frame.parentVisible[node]) return std::nullopt; // replace own functional-node cubes
    auto result=glm::rotate(frame.world[node],std::numbers::pi_v<float>,glm::vec3{0,0,1});
    for (int c=0;c<4;++c) for (int r=0;r<4;++r) if (!std::isfinite(result[c][r])) return std::nullopt;
    if (std::abs(glm::determinant(glm::mat3(result)))<1e-12f) return std::nullopt;
    return result;
}

bool isClassicArmSkin(uint32_t width, uint32_t height, size_t bytes, bool persona,
    bool animated, std::string_view geometry) {
    return !persona && !animated && renderArmSkinLayout(width, height, geometry).has_value()
        && bytes == static_cast<size_t>(width) * height * 4;
}

std::optional<bool> renderArmSkinLayout(uint32_t width, uint32_t height, std::string_view geometry) {
    if ((width != 64 && width != 128) || height != width) return std::nullopt;
    // These two identifiers/layouts are verified in the installed vanilla geometry.json.
    // Do not admit unverified aliases or a square Persona atlas by dimensions alone.
    if (geometry == "geometry.humanoid.customSlim") return true;
    if (geometry == "geometry.humanoid.custom") return false;
    return std::nullopt;
}

void makeArmSkinBaseOpaque(std::span<uint8_t> rgba, uint32_t width, uint32_t height) {
    if ((width != 64 && width != 128) || height != width || rgba.size() != size_t(width) * height * 4) return;
    unsigned scale = width / 64;
    for (auto uv : {glm::uvec2{40, 16}, glm::uvec2{32, 48}}) {
        for (unsigned y = uv.y * scale; y < (uv.y + 16) * scale; ++y)
            for (unsigned x = uv.x * scale; x < (uv.x + 16) * scale; ++x)
                rgba[(size_t(y) * width + x) * 4 + 3] = 255;
    }
}

uint64_t armSkinHash(std::span<uint8_t const> rgba) {
    return skinPixelHash(rgba);
}

} // namespace tacz::model
