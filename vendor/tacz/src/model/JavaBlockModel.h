#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "model/GeoModel.h"

namespace tacz::model::javablock {

enum class FaceDir : uint8_t {
    Down  = 0,
    Up    = 1,
    North = 2,
    South = 3,
    West  = 4,
    East  = 5,
};

struct ElementRotation {
    glm::vec3 origin{8.0f, 8.0f, 8.0f};
    char      axis    = 'y';
    float     angle   = 0.0f;
    bool      rescale = false;
    bool operator==(ElementRotation const&) const = default;
};

struct FaceDef {
    bool                                present = false;
    std::optional<std::array<float, 4>> uv;
    std::string                         texture;
    int                                 rotation  = 0;
    int                                 tintIndex = -1;
    bool operator==(FaceDef const&) const = default;
};

struct Element {
    std::string                    name;
    glm::vec3                      from{0.0f, 0.0f, 0.0f};
    glm::vec3                      to{16.0f, 16.0f, 16.0f};
    std::optional<ElementRotation> rotation;
    std::array<FaceDef, 6>         faces{};
    bool operator==(Element const&) const = default;
};

struct JavaBlockModel {
    std::string                        parent;
    std::map<std::string, std::string> textures;
    std::vector<Element>               elements;

    [[nodiscard]] std::string resolveTexture(std::string_view ref) const {
        std::string cur(ref);
        for (int depth = 0; depth < 8 && !cur.empty() && cur.front() == '#'; ++depth) {
            auto it = textures.find(cur.substr(1));
            if (it == textures.end()) {
                return {};
            }
            cur = it->second;
        }
        if (!cur.empty() && cur.front() == '#') {
            return {};
        }
        return cur;
    }
};

struct BakedQuadBatch {
    std::string         textureId;
    bool                tinted     = false;
    bool                fullbright = false;
    std::vector<Vertex> vertices; // 4 vertices per quad (CCW outward)
};

constexpr int javaBlockYRotationForCardinal(std::string_view cardinal) {
    if (cardinal == "east") return 90;
    if (cardinal == "south") return 180;
    if (cardinal == "west") return 270;
    return 0;
}

inline std::string modelIdToBuiltinAssetPath(std::string_view modelId) {
    constexpr std::string_view kTaczPrefix = "tacz:";
    std::string_view           rel         = modelId;
    if (rel.starts_with(kTaczPrefix)) {
        rel = rel.substr(kTaczPrefix.size());
    }
    if (rel.empty()) return {};
    return "assets/tacz/models/" + std::string(rel) + ".json";
}

inline std::string textureIdToBuiltinAssetPath(std::string_view texId) {
    constexpr std::string_view kTaczPrefix = "tacz:";
    std::string_view           rel         = texId;
    if (rel.starts_with(kTaczPrefix)) {
        rel = rel.substr(kTaczPrefix.size());
    }
    if (rel.empty()) return {};
    return "assets/tacz/textures/" + std::string(rel) + ".png";
}

namespace detail {

inline constexpr std::array<std::pair<FaceDir, std::string_view>, 6> FaceKeys{{
    {FaceDir::Down, "down"},
    {FaceDir::Up, "up"},
    {FaceDir::North, "north"},
    {FaceDir::South, "south"},
    {FaceDir::West, "west"},
    {FaceDir::East, "east"},
}};

inline std::optional<glm::vec3> readVec3(nlohmann::json const& obj, std::string_view key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_array() || it->size() < 3) return std::nullopt;
    glm::vec3 out{};
    for (int i = 0; i < 3; ++i) {
        if (!(*it)[static_cast<size_t>(i)].is_number()) return std::nullopt;
        out[i] = (*it)[static_cast<size_t>(i)].get<float>();
    }
    return out;
}

inline std::optional<std::array<float, 4>> readVec4(nlohmann::json const& obj, std::string_view key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_array() || it->size() < 4) return std::nullopt;
    std::array<float, 4> out{};
    for (size_t i = 0; i < 4; ++i) {
        if (!(*it)[i].is_number()) return std::nullopt;
        out[i] = (*it)[i].get<float>();
    }
    return out;
}

inline std::array<float, 4> defaultFaceUv(FaceDir dir, glm::vec3 const& from, glm::vec3 const& to) {
    switch (dir) {
    case FaceDir::Down:  return {from.x, 16.0f - to.z, to.x, 16.0f - from.z};
    case FaceDir::Up:    return {from.x, from.z, to.x, to.z};
    case FaceDir::North: return {16.0f - to.x, 16.0f - to.y, 16.0f - from.x, 16.0f - from.y};
    case FaceDir::South: return {from.x, 16.0f - to.y, to.x, 16.0f - from.y};
    case FaceDir::West:  return {from.z, 16.0f - to.y, to.z, 16.0f - from.y};
    case FaceDir::East:  return {16.0f - to.z, 16.0f - to.y, 16.0f - from.z, 16.0f - from.y};
    }
    return {0.0f, 0.0f, 16.0f, 16.0f};
}

struct RawQuad {
    std::array<glm::vec3, 4> pos;
    std::array<glm::vec2, 4> uv;
    glm::vec3                normal;
};

inline RawQuad makeFaceQuad(
    FaceDir                     dir,
    glm::vec3 const&            minB,
    glm::vec3 const&            maxB,
    std::array<float, 4> const& uvPx,
    int                         uvRotDeg
) {
    RawQuad q{};
    switch (dir) {
    case FaceDir::North:
        q.pos    = {{{maxB.x, maxB.y, minB.z}, {maxB.x, minB.y, minB.z}, {minB.x, minB.y, minB.z}, {minB.x, maxB.y, minB.z}}};
        q.normal = {0.0f, 0.0f, -1.0f};
        break;
    case FaceDir::South:
        q.pos    = {{{minB.x, maxB.y, maxB.z}, {minB.x, minB.y, maxB.z}, {maxB.x, minB.y, maxB.z}, {maxB.x, maxB.y, maxB.z}}};
        q.normal = {0.0f, 0.0f, 1.0f};
        break;
    case FaceDir::West:
        q.pos    = {{{minB.x, maxB.y, minB.z}, {minB.x, minB.y, minB.z}, {minB.x, minB.y, maxB.z}, {minB.x, maxB.y, maxB.z}}};
        q.normal = {-1.0f, 0.0f, 0.0f};
        break;
    case FaceDir::East:
        q.pos    = {{{maxB.x, maxB.y, maxB.z}, {maxB.x, minB.y, maxB.z}, {maxB.x, minB.y, minB.z}, {maxB.x, maxB.y, minB.z}}};
        q.normal = {1.0f, 0.0f, 0.0f};
        break;
    case FaceDir::Up:
        q.pos    = {{{minB.x, maxB.y, minB.z}, {minB.x, maxB.y, maxB.z}, {maxB.x, maxB.y, maxB.z}, {maxB.x, maxB.y, minB.z}}};
        q.normal = {0.0f, 1.0f, 0.0f};
        break;
    case FaceDir::Down:
        q.pos    = {{{minB.x, minB.y, maxB.z}, {minB.x, minB.y, minB.z}, {maxB.x, minB.y, minB.z}, {maxB.x, minB.y, maxB.z}}};
        q.normal = {0.0f, -1.0f, 0.0f};
        break;
    }

    float const u1 = uvPx[0] / 16.0f;
    float const v1 = uvPx[1] / 16.0f;
    float const u2 = uvPx[2] / 16.0f;
    float const v2 = uvPx[3] / 16.0f;
    std::array<glm::vec2, 4> const baseUv{{{u1, v1}, {u1, v2}, {u2, v2}, {u2, v1}}};
    int const                      shift = (((uvRotDeg / 90) % 4) + 4) % 4;
    for (int i = 0; i < 4; ++i) {
        q.uv[static_cast<size_t>(i)] = baseUv[static_cast<size_t>((i + shift) % 4)];
    }
    return q;
}

inline glm::mat4 elementTransform(ElementRotation const& rot) {
    glm::vec3 const orig = rot.origin / 16.0f;
    glm::vec3       axisVec{0.0f, 1.0f, 0.0f};
    if (rot.axis == 'x') axisVec = {1.0f, 0.0f, 0.0f};
    else if (rot.axis == 'z') axisVec = {0.0f, 0.0f, 1.0f};

    glm::mat4 m(1.0f);
    m = glm::translate(m, orig);
    if (rot.rescale && rot.angle != 0.0f) {
        float const c = std::abs(std::cos(glm::radians(rot.angle)));
        if (c > 1e-4f) {
            float const s = 1.0f / c;
            glm::vec3   scaleVec{
                rot.axis == 'x' ? 1.0f : s,
                rot.axis == 'y' ? 1.0f : s,
                rot.axis == 'z' ? 1.0f : s,
            };
            m = glm::scale(m, scaleVec);
        }
    }
    m = glm::rotate(m, glm::radians(rot.angle), axisVec);
    return glm::translate(m, -orig);
}

inline glm::vec3 rotatePosYDeg(glm::vec3 const& p, int yRotNorm) {
    switch (yRotNorm) {
    case 90:  return {1.0f - p.z, p.y, p.x};
    case 180: return {1.0f - p.x, p.y, 1.0f - p.z};
    case 270: return {p.z, p.y, 1.0f - p.x};
    default:  return p;
    }
}

inline glm::vec3 rotateNormYDeg(glm::vec3 const& n, int yRotNorm) {
    switch (yRotNorm) {
    case 90:  return {-n.z, n.y, n.x};
    case 180: return {-n.x, n.y, -n.z};
    case 270: return {n.z, n.y, -n.x};
    default:  return n;
    }
}

} // namespace detail

inline std::optional<JavaBlockModel> parseJavaBlockModel(nlohmann::json const& j) {
    if (!j.is_object()) return std::nullopt;
    JavaBlockModel model;

    if (auto parIt = j.find("parent"); parIt != j.end() && parIt->is_string()) {
        model.parent = parIt->get<std::string>();
    }

    if (auto texIt = j.find("textures"); texIt != j.end() && texIt->is_object()) {
        for (auto const& [k, v] : texIt->items()) {
            if (v.is_string()) {
                model.textures.emplace(k, v.get<std::string>());
            }
        }
    }

    if (auto elemsIt = j.find("elements"); elemsIt != j.end() && elemsIt->is_array()) {
        for (auto const& el : *elemsIt) {
            if (!el.is_object()) continue;
            auto fromOpt = detail::readVec3(el, "from");
            auto toOpt   = detail::readVec3(el, "to");
            if (!fromOpt || !toOpt) continue;

            Element elem;
            if (auto nameIt = el.find("name"); nameIt != el.end() && nameIt->is_string()) {
                elem.name = nameIt->get<std::string>();
            }
            elem.from = *fromOpt;
            elem.to   = *toOpt;

            if (auto rotIt = el.find("rotation"); rotIt != el.end() && rotIt->is_object()) {
                ElementRotation rot;
                if (auto origOpt = detail::readVec3(*rotIt, "origin")) {
                    rot.origin = *origOpt;
                }
                if (auto axIt = rotIt->find("axis"); axIt != rotIt->end() && axIt->is_string()) {
                    auto const& ax = axIt->get_ref<std::string const&>();
                    if (ax == "x" || ax == "y" || ax == "z") rot.axis = ax[0];
                }
                if (auto angIt = rotIt->find("angle"); angIt != rotIt->end() && angIt->is_number()) {
                    rot.angle = angIt->get<float>();
                }
                if (auto resIt = rotIt->find("rescale"); resIt != rotIt->end() && resIt->is_boolean()) {
                    rot.rescale = resIt->get<bool>();
                }
                if (rot.angle != 0.0f) {
                    elem.rotation = rot;
                }
            }

            if (auto facesIt = el.find("faces"); facesIt != el.end() && facesIt->is_object()) {
                for (auto const& [dir, key] : detail::FaceKeys) {
                    auto fIt = facesIt->find(key);
                    if (fIt == facesIt->end() || !fIt->is_object()) continue;
                    FaceDef face;
                    face.present = true;
                    face.uv      = detail::readVec4(*fIt, "uv");
                    if (auto tIt = fIt->find("texture"); tIt != fIt->end() && tIt->is_string()) {
                        face.texture = tIt->get<std::string>();
                    }
                    if (auto rIt = fIt->find("rotation"); rIt != fIt->end() && rIt->is_number_integer()) {
                        face.rotation = rIt->get<int>();
                    }
                    if (auto tiIt = fIt->find("tintindex"); tiIt != fIt->end() && tiIt->is_number_integer()) {
                        face.tintIndex = tiIt->get<int>();
                    }
                    elem.faces[static_cast<size_t>(dir)] = std::move(face);
                }
            }

            model.elements.push_back(std::move(elem));
        }
    }

    return model;
}

inline std::optional<JavaBlockModel> parseJavaBlockModelText(std::string_view text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF
        && static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }
    auto parsed = nlohmann::json::parse(text, nullptr, false);
    if (parsed.is_discarded()) return std::nullopt;
    return parseJavaBlockModel(parsed);
}

template <class AssetLookup>
inline std::optional<JavaBlockModel> parseJavaBlockModelText(
    std::string_view text,
    AssetLookup&&    lookupAsset,
    int              depth = 0
) {
    auto model = parseJavaBlockModelText(text);
    if (!model) return std::nullopt;
    if (depth < 8 && !model->parent.empty()) {
        std::string const parentPath = modelIdToBuiltinAssetPath(model->parent);
        if (!parentPath.empty()) {
            if (auto parentText = lookupAsset(parentPath)) {
                if (auto parentModel = parseJavaBlockModelText(*parentText, lookupAsset, depth + 1)) {
                    for (auto const& [k, v] : parentModel->textures) {
                        model->textures.try_emplace(k, v);
                    }
                    if (model->elements.empty()) {
                        model->elements = std::move(parentModel->elements);
                    }
                }
            }
        }
    }
    return model;
}

inline void appendBakedJavaBlockModel(
    std::vector<BakedQuadBatch>& out,
    JavaBlockModel const&        model,
    int                          yRotDeg = 0
) {
    int const yRotNorm = ((yRotDeg % 360) + 360) % 360;

    auto findOrCreateBatch = [&](std::string const& texId, bool tinted, bool fullbright) -> BakedQuadBatch& {
        for (auto& b : out) {
            if (b.textureId == texId && b.tinted == tinted && b.fullbright == fullbright) {
                return b;
            }
        }
        out.push_back(BakedQuadBatch{texId, tinted, fullbright, {}});
        return out.back();
    };

    for (auto const& elem : model.elements) {
        glm::vec3 const minB       = elem.from / 16.0f;
        glm::vec3 const maxB       = elem.to / 16.0f;
        bool const      fullbright = (elem.name == "light");
        bool const      hasElemRot = elem.rotation.has_value() && elem.rotation->angle != 0.0f;
        glm::mat4 const elemMat    = hasElemRot ? detail::elementTransform(*elem.rotation) : glm::mat4(1.0f);
        glm::mat3       elemNorm(elemMat);
        if (hasElemRot && std::abs(glm::determinant(elemNorm)) > 1e-12f) {
            elemNorm = glm::transpose(glm::inverse(elemNorm));
        }

        for (auto const& [dir, _] : detail::FaceKeys) {
            FaceDef const& face = elem.faces[static_cast<size_t>(dir)];
            if (!face.present) continue;
            std::string const texId = model.resolveTexture(face.texture);
            if (texId.empty()) continue;

            std::array<float, 4> const uvPx = face.uv ? *face.uv : detail::defaultFaceUv(dir, elem.from, elem.to);
            detail::RawQuad const      q    = detail::makeFaceQuad(dir, minB, maxB, uvPx, face.rotation);

            bool const      tinted = face.tintIndex >= 0;
            BakedQuadBatch& batch  = findOrCreateBatch(texId, tinted, fullbright);

            glm::vec3 n = hasElemRot ? elemNorm * q.normal : q.normal;
            float const nLenSq = glm::dot(n, n);
            if (nLenSq > 1e-12f) {
                n /= std::sqrt(nLenSq);
            }
            n = detail::rotateNormYDeg(n, yRotNorm);

            for (size_t k = 0; k < 4; ++k) {
                glm::vec3 p = hasElemRot ? glm::vec3(elemMat * glm::vec4(q.pos[k], 1.0f)) : q.pos[k];
                p           = detail::rotatePosYDeg(p, yRotNorm);
                batch.vertices.push_back(Vertex{p, q.uv[k], n});
            }
        }
    }
}

inline std::vector<BakedQuadBatch> bakeJavaBlockModel(JavaBlockModel const& model, int yRotDeg = 0) {
    std::vector<BakedQuadBatch> out;
    appendBakedJavaBlockModel(out, model, yRotDeg);
    return out;
}

// Exact match to _reference/TACZ-1.2.0/src/main/resources/assets/tacz/blockstates/gun_display_case.json.
inline std::vector<std::string> displayCaseModelParts(bool left, bool right, bool up, bool down, bool locked) {
    std::vector<std::string> parts;
    parts.reserve(7);
    parts.emplace_back("tacz:block/display_case_core");
    parts.emplace_back("tacz:block/display_case_back_panel");

    if (!left && !right && !up && !down) {
        parts.emplace_back("tacz:block/display_case_corner_right_up");
        parts.emplace_back("tacz:block/display_case_corner_left_up");
        parts.emplace_back("tacz:block/display_case_corner_right_down");
        parts.emplace_back("tacz:block/display_case_corner_left_down");
    } else if (left && !right && !up && !down) {
        parts.emplace_back("tacz:block/display_case_corner_left_up");
        parts.emplace_back("tacz:block/display_case_corner_left_down");
    } else if (!left && right && !up && !down) {
        parts.emplace_back("tacz:block/display_case_corner_right_up");
        parts.emplace_back("tacz:block/display_case_corner_right_down");
    } else if (left && right && !up && !down) {
        parts.emplace_back("tacz:block/display_case_edge_up");
        parts.emplace_back("tacz:block/display_case_edge_down");
    } else if (!left && !right && up && !down) {
        parts.emplace_back("tacz:block/display_case_corner_right_down");
        parts.emplace_back("tacz:block/display_case_corner_left_down");
    } else if (left && !right && up && !down) {
        parts.emplace_back("tacz:block/display_case_corner_left_down");
    } else if (!left && right && up && !down) {
        parts.emplace_back("tacz:block/display_case_corner_right_down");
    } else if (left && right && up && !down) {
        parts.emplace_back("tacz:block/display_case_edge_down");
    } else if (!left && !right && !up && down) {
        parts.emplace_back("tacz:block/display_case_corner_right_up");
        parts.emplace_back("tacz:block/display_case_corner_left_up");
    } else if (left && !right && !up && down) {
        parts.emplace_back("tacz:block/display_case_corner_left_up");
    } else if (!left && right && !up && down) {
        parts.emplace_back("tacz:block/display_case_corner_right_up");
    } else if (left && right && !up && down) {
        parts.emplace_back("tacz:block/display_case_edge_up");
    } else if (!left && !right && up && down) {
        parts.emplace_back("tacz:block/display_case_edge_right");
        parts.emplace_back("tacz:block/display_case_edge_left");
    } else if (left && !right && up && down) {
        parts.emplace_back("tacz:block/display_case_edge_left");
    } else if (!left && right && up && down) {
        parts.emplace_back("tacz:block/display_case_edge_right");
    }

    if (locked) {
        unsigned const mask = (left ? 8u : 0u) | (right ? 4u : 0u) | (up ? 2u : 0u) | (down ? 1u : 0u);
        static constexpr std::array<std::string_view, 16> GlassModels{{
            "tacz:block/display_case_glass_single",                    // 0000
            "tacz:block/display_case_glass_single_down",               // 0001
            "tacz:block/display_case_glass_single_up",                 // 0010
            "tacz:block/display_case_glass_single_center_vertical",    // 0011
            "tacz:block/display_case_glass_single_left",               // 0100
            "tacz:block/display_case_glass_corner_right_up",           // 0101
            "tacz:block/display_case_glass_corner_right_down",         // 0110
            "tacz:block/display_case_glass_edge_right",                // 0111
            "tacz:block/display_case_glass_single_right",              // 1000
            "tacz:block/display_case_glass_corner_left_up",            // 1001
            "tacz:block/display_case_glass_corner_left_down",          // 1010
            "tacz:block/display_case_glass_edge_left",                 // 1011
            "tacz:block/display_case_glass_single_center_horizontal",  // 1100
            "tacz:block/display_case_glass_edge_up",                   // 1101
            "tacz:block/display_case_glass_edge_down",                 // 1110
            "tacz:block/display_case_glass_center",                    // 1111
        }};
        parts.emplace_back(GlassModels[mask]);
    }

    return parts;
}

} // namespace tacz::model::javablock
