#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "model/GeoModel.h"
#include "pack/GunPackParser.h"

namespace tacz::model::workbench {

constexpr float blockYawDegrees(std::string_view cardinal) {
    if (cardinal == "north") return 0.f;
    if (cardinal == "west")  return 90.f;
    if (cardinal == "south") return 180.f;
    if (cardinal == "east")  return 270.f;
    return 0.f;
}

// World BlockActor transform matching Java GunSmithTableRenderer + tacz_bp cardinal_direction:
// GeoModel is y-down with foot centered at (0, [0.5..1.5], 0) and head at (+1, 0, 0).
// Rz(180) + T(0, 1.5, 0) flips y-up with foot in [0..1]^3 and head at (-1, 0, 0) ("north").
// Rotating around block center (0.5, 0, 0.5) by blockYawDegrees(cardinal) aligns head with footToHeadOffset(cardinal).
inline glm::mat4 blockModelTransform(std::string_view cardinal) {
    glm::mat4 m(1.f);
    m = glm::translate(m, {0.5f, 0.f, 0.5f});
    float const yaw = blockYawDegrees(cardinal);
    if (yaw != 0.f) {
        m = glm::rotate(m, glm::radians(yaw), {0.f, 1.f, 0.f});
    }
    m = glm::translate(m, {0.f, 1.5f, 0.f});
    return glm::rotate(m, glm::radians(180.f), {0.f, 0.f, 1.f});
}

inline pack::ItemTransform defaultGuiTransform() {
    return {
        {30.f, 225.f, 0.f},
        {0.f, 0.f, 0.f},
        {0.625f, 0.625f, 0.625f},
    };
}

inline pack::ItemTransform resolveDisplayTransform(pack::BlockDisplay const& display, std::string_view key) {
    if (auto it = display.transforms.find(std::string(key)); it != display.transforms.end()) {
        return it->second;
    }
    if (key == "gui") return defaultGuiTransform();
    return {};
}

// Java GunSmithTableItemRenderer: ItemRenderer centers [0,1]^3 at (0,0,0), applies ItemTransform
// (translation/16, JOML rotationXYZ = Rx*Ry*Rz, scale), then applies T(0, 1.0, 0) * Rz(180) to GeoModel.
inline glm::mat4 itemDisplayTransform(pack::ItemTransform const& tr) {
    auto finiteOr = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
    glm::vec3 const trans{
        finiteOr(tr.translation[0], 0.f) / 16.f,
        finiteOr(tr.translation[1], 0.f) / 16.f,
        finiteOr(tr.translation[2], 0.f) / 16.f,
    };
    glm::vec3 const rotDeg{
        finiteOr(tr.rotation[0], 0.f),
        finiteOr(tr.rotation[1], 0.f),
        finiteOr(tr.rotation[2], 0.f),
    };
    glm::vec3 const scl{
        finiteOr(tr.scale[0], 1.f),
        finiteOr(tr.scale[1], 1.f),
        finiteOr(tr.scale[2], 1.f),
    };

    glm::mat4 m(1.f);
    m = glm::translate(m, trans);
    if (rotDeg.x != 0.f) m = glm::rotate(m, glm::radians(rotDeg.x), {1.f, 0.f, 0.f});
    if (rotDeg.y != 0.f) m = glm::rotate(m, glm::radians(rotDeg.y), {0.f, 1.f, 0.f});
    if (rotDeg.z != 0.f) m = glm::rotate(m, glm::radians(rotDeg.z), {0.f, 0.f, 1.f});
    m = glm::scale(m, scl);
    m = glm::translate(m, {0.f, 1.f, 0.f});
    return glm::rotate(m, glm::radians(180.f), {0.f, 0.f, 1.f});
}

inline glm::vec3 firstPersonHandAnchor(bool rightHand) {
    return {rightHand ? 0.56f : -0.56f, -0.52f, -0.72f};
}

struct IconBitmap {
    int                  width  = 0;
    int                  height = 0;
    std::vector<uint8_t> rgba;
};

namespace detail {

inline std::array<uint8_t, 4> sampleNearestRgba(std::span<uint8_t const> texRgba, int texW, int texH, float u, float v) {
    auto toIndex = [](float coord, int dim) {
        if (!std::isfinite(coord)) return 0;
        if (coord < 0.f || coord > 1.f) {
            coord = coord - std::floor(coord);
        }
        return std::clamp(static_cast<int>(std::floor(coord * static_cast<float>(dim))), 0, dim - 1);
    };
    int const    tx  = toIndex(u, texW);
    int const    ty  = toIndex(v, texH);
    size_t const off = (static_cast<size_t>(ty) * static_cast<size_t>(texW) + static_cast<size_t>(tx)) * 4;
    return {texRgba[off], texRgba[off + 1], texRgba[off + 2], texRgba[off + 3]};
}

} // namespace detail

// Orthographic CPU Z-buffer rasterizer producing an outSize x outSize RGBA8 icon for GUI slots.
inline IconBitmap rasterizeGuiIcon(
    std::span<Vertex const>  vertices,
    pack::ItemTransform const& guiTransform,
    std::span<uint8_t const> texRgba,
    int                      texW,
    int                      texH,
    int                      outSize = 128
) {
    IconBitmap out;
    if (outSize <= 0 || texW <= 0 || texH <= 0) return out;
    size_t const expectedTexBytes = static_cast<size_t>(texW) * static_cast<size_t>(texH) * 4;
    if (texRgba.size() < expectedTexBytes) return out;

    out.width  = outSize;
    out.height = outSize;
    out.rgba.assign(static_cast<size_t>(outSize) * static_cast<size_t>(outSize) * 4, 0);
    std::vector<float> zBuffer(
        static_cast<size_t>(outSize) * static_cast<size_t>(outSize),
        -std::numeric_limits<float>::infinity()
    );

    glm::mat4 const mat     = itemDisplayTransform(guiTransform);
    glm::mat3 const normMat = glm::mat3(mat);
    glm::vec3 const light1  = glm::normalize(glm::vec3(0.2f, 1.0f, 0.7f));
    glm::vec3 const light2  = glm::normalize(glm::vec3(-0.2f, 0.8f, -0.7f));
    float const     sizeF   = static_cast<float>(outSize);

    auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };

    struct ScreenVert {
        float x, y, z, u, v;
    };

    auto rasterTri = [&](ScreenVert const& a, ScreenVert const& b, ScreenVert const& c, float shade) {
        float const area = edge(a.x, a.y, b.x, b.y, c.x, c.y);
        if (!std::isfinite(area) || std::abs(area) < 1e-6f) return;

        int const minX = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
        int const maxX = std::min(outSize - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
        int const minY = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
        int const maxY = std::min(outSize - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
        if (minX > maxX || minY > maxY) return;

        float const invArea = 1.0f / area;
        for (int py = minY; py <= maxY; ++py) {
            float const cy = static_cast<float>(py) + 0.5f;
            for (int px = minX; px <= maxX; ++px) {
                float const cx = static_cast<float>(px) + 0.5f;
                float const w0 = edge(b.x, b.y, c.x, c.y, cx, cy) * invArea;
                float const w1 = edge(c.x, c.y, a.x, a.y, cx, cy) * invArea;
                float const w2 = 1.0f - w0 - w1;
                if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;

                float const z   = w0 * a.z + w1 * b.z + w2 * c.z;
                size_t const idx = static_cast<size_t>(py) * static_cast<size_t>(outSize) + static_cast<size_t>(px);
                if (z <= zBuffer[idx]) continue;

                float const u      = w0 * a.u + w1 * b.u + w2 * c.u;
                float const v      = w0 * a.v + w1 * b.v + w2 * c.v;
                auto const  texel  = detail::sampleNearestRgba(texRgba, texW, texH, u, v);
                if (texel[3] < 26) continue; // Java entity cutout alpha threshold (0.1)

                zBuffer[idx]       = z;
                size_t const dst   = idx * 4;
                out.rgba[dst + 0]  = static_cast<uint8_t>(std::clamp<long>(std::lround(texel[0] * shade), 0, 255));
                out.rgba[dst + 1]  = static_cast<uint8_t>(std::clamp<long>(std::lround(texel[1] * shade), 0, 255));
                out.rgba[dst + 2]  = static_cast<uint8_t>(std::clamp<long>(std::lround(texel[2] * shade), 0, 255));
                out.rgba[dst + 3]  = 255;
            }
        }
    };

    for (size_t q = 0; q + 4 <= vertices.size(); q += 4) {
        std::array<ScreenVert, 4> sv{};
        std::array<glm::vec3, 4>  pos{};
        for (int k = 0; k < 4; ++k) {
            pos[k] = glm::vec3(mat * glm::vec4(vertices[q + k].pos, 1.0f));
            sv[k]  = {
                (pos[k].x + 0.5f) * sizeF,
                (0.5f - pos[k].y) * sizeF,
                pos[k].z,
                vertices[q + k].uv.x,
                vertices[q + k].uv.y,
            };
        }

        glm::vec3 n = normMat * vertices[q].normal;
        float const lenSq = glm::dot(n, n);
        if (lenSq > 1e-12f) {
            n /= std::sqrt(lenSq);
        } else {
            glm::vec3 g = glm::cross(pos[1] - pos[0], pos[2] - pos[0]);
            float const gLenSq = glm::dot(g, g);
            n = gLenSq > 1e-12f ? g / std::sqrt(gLenSq) : glm::vec3(0.f, 1.f, 0.f);
        }

        float const ndl1  = std::max(0.f, glm::dot(n, light1));
        float const ndl2  = std::max(0.f, glm::dot(n, light2));
        float const shade = std::clamp(0.45f + 0.45f * ndl1 + 0.20f * ndl2, 0.40f, 1.0f);

        rasterTri(sv[0], sv[1], sv[2], shade);
        rasterTri(sv[0], sv[2], sv[3], shade);
    }

    return out;
}

struct TextSegment {
    std::string text;
    bool        underlined = false;
    bool operator==(TextSegment const&) const = default;
};

// Parses UTF-8 '§' (0xC2 0xA7) formatting codes for Bedrock UI rendering:
// §n enables underline, §r resets underline, and all §<code> sequences are stripped.
inline std::vector<TextSegment> parseUnderlinedSegments(std::string_view input) {
    std::vector<TextSegment> out;
    bool                     underlined = false;
    std::string              current;

    auto flush = [&] {
        if (current.empty()) return;
        if (!out.empty() && out.back().underlined == underlined) {
            out.back().text += current;
        } else {
            out.push_back(TextSegment{std::move(current), underlined});
        }
        current.clear();
    };

    for (size_t i = 0; i < input.size();) {
        auto const b0 = static_cast<unsigned char>(input[i]);
        if (b0 == 0xC2 && i + 1 < input.size() && static_cast<unsigned char>(input[i + 1]) == 0xA7) {
            if (i + 2 < input.size()) {
                char const code = input[i + 2];
                if (code == 'n' || code == 'N') {
                    if (!underlined) {
                        flush();
                        underlined = true;
                    }
                } else if (code == 'r' || code == 'R') {
                    if (underlined) {
                        flush();
                        underlined = false;
                    }
                }
                i += 3;
            } else {
                i += 2;
            }
            continue;
        }
        current.push_back(input[i]);
        ++i;
    }
    flush();
    return out;
}

struct PreviewLayer {
    std::vector<model::Vertex> vertices;
    std::vector<uint8_t>       rgba;
    int                        texW = 0;
    int                        texH = 0;
    glm::mat4                  modelTransform{1.f};
};

inline IconBitmap rasterizeModelPreview(
    std::span<PreviewLayer const> layers,
    int                           width,
    int                           height,
    float                         scalePx,
    float                         pivotX,
    float                         pivotY,
    float                         pitchDeg,
    float                         yawDeg
) {
    IconBitmap out;
    if (width <= 0 || height <= 0 || layers.empty() || !(scalePx > 0.f)) return out;
    out.width  = width;
    out.height = height;
    out.rgba.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0);

    std::vector<float> zBuffer(
        static_cast<size_t>(width) * static_cast<size_t>(height),
        -std::numeric_limits<float>::infinity()
    );

    glm::mat4 rot(1.f);
    if (pitchDeg != 0.f) rot = glm::rotate(rot, glm::radians(pitchDeg), {1.f, 0.f, 0.f});
    if (yawDeg != 0.f) rot = glm::rotate(rot, glm::radians(yawDeg), {0.f, 1.f, 0.f});

    glm::vec3 const light1 = glm::normalize(glm::vec3{0.2f, 0.85f, 0.55f});
    glm::vec3 const light2 = glm::normalize(glm::vec3{-0.6f, 0.35f, 0.7f});

    struct ScreenVert {
        float x = 0, y = 0, z = 0, u = 0, v = 0;
    };
    auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };

    for (auto const& layer : layers) {
        if (layer.vertices.empty() || layer.rgba.empty() || layer.texW <= 0 || layer.texH <= 0) continue;

        glm::mat4 const mat = rot * layer.modelTransform;
        glm::mat3 const m3(mat);
        float const     det     = glm::determinant(m3);
        glm::mat3 const normMat = std::abs(det) > 1e-8f ? glm::mat3(glm::transpose(glm::inverse(m3))) : m3;

        auto rasterTri = [&](ScreenVert const& a, ScreenVert const& b, ScreenVert const& c, float shade) {
            float const area = edge(a.x, a.y, b.x, b.y, c.x, c.y);
            if (std::abs(area) < 1e-5f) return;

            int const minX = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
            int const maxX = std::min(width - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
            int const minY = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
            int const maxY = std::min(height - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
            if (minX > maxX || minY > maxY) return;

            float const invArea = 1.f / area;
            for (int py = minY; py <= maxY; ++py) {
                float const cy = static_cast<float>(py) + 0.5f;
                for (int px = minX; px <= maxX; ++px) {
                    float const cx = static_cast<float>(px) + 0.5f;
                    float const w0 = edge(b.x, b.y, c.x, c.y, cx, cy) * invArea;
                    float const w1 = edge(c.x, c.y, a.x, a.y, cx, cy) * invArea;
                    float const w2 = 1.0f - w0 - w1;
                    if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;

                    float const  z   = w0 * a.z + w1 * b.z + w2 * c.z;
                    size_t const idx = static_cast<size_t>(py) * static_cast<size_t>(width) + static_cast<size_t>(px);
                    if (z <= zBuffer[idx]) continue;

                    float const u     = w0 * a.u + w1 * b.u + w2 * c.u;
                    float const v     = w0 * a.v + w1 * b.v + w2 * c.v;
                    auto const  texel = detail::sampleNearestRgba(layer.rgba, layer.texW, layer.texH, u, v);
                    if (texel[3] < 26) continue;

                    zBuffer[idx]       = z;
                    size_t const dst   = idx * 4;
                    out.rgba[dst + 0]  = static_cast<uint8_t>(std::clamp<long>(std::lround(texel[0] * shade), 0, 255));
                    out.rgba[dst + 1]  = static_cast<uint8_t>(std::clamp<long>(std::lround(texel[1] * shade), 0, 255));
                    out.rgba[dst + 2]  = static_cast<uint8_t>(std::clamp<long>(std::lround(texel[2] * shade), 0, 255));
                    out.rgba[dst + 3]  = 255;
                }
            }
        };

        for (size_t q = 0; q + 4 <= layer.vertices.size(); q += 4) {
            std::array<ScreenVert, 4> sv{};
            std::array<glm::vec3, 4>  pos{};
            for (int k = 0; k < 4; ++k) {
                pos[k] = glm::vec3(mat * glm::vec4(layer.vertices[q + k].pos, 1.0f));
                sv[k]  = {
                    pivotX + pos[k].x * scalePx,
                    pivotY - pos[k].y * scalePx,
                    pos[k].z,
                    layer.vertices[q + k].uv.x,
                    layer.vertices[q + k].uv.y,
                };
            }

            glm::vec3   n     = normMat * layer.vertices[q].normal;
            float const lenSq = glm::dot(n, n);
            if (lenSq > 1e-12f) {
                n /= std::sqrt(lenSq);
            } else {
                glm::vec3   g      = glm::cross(pos[1] - pos[0], pos[2] - pos[0]);
                float const gLenSq = glm::dot(g, g);
                n                  = gLenSq > 1e-12f ? g / std::sqrt(gLenSq) : glm::vec3(0.f, 1.f, 0.f);
            }

            float const ndl1  = std::max(0.f, glm::dot(n, light1));
            float const ndl2  = std::max(0.f, glm::dot(n, light2));
            float const shade = std::clamp(0.45f + 0.45f * ndl1 + 0.20f * ndl2, 0.40f, 1.0f);

            rasterTri(sv[0], sv[1], sv[2], shade);
            rasterTri(sv[0], sv[2], sv[3], shade);
        }
    }

    return out;
}

} // namespace tacz::model::workbench
