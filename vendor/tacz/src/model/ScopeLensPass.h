#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "model/GeoModel.h"
#include "model/TextShow.h"

namespace tacz::model::scope {

struct ScopeLensClipVertex {
    float clipPos[4];
    float uv[2];
};
static_assert(sizeof(ScopeLensClipVertex) == 24);

inline void packScopeLensClipTriangles(
    std::span<Vertex const>           clippedQuads,
    glm::mat4 const&                  clipFromScope,
    std::vector<ScopeLensClipVertex>& outVerts
) {
    auto emitTri = [&](Vertex const& a, Vertex const& b, Vertex const& c) {
        glm::vec4 const ca = clipFromScope * glm::vec4(a.pos, 1.0f);
        glm::vec4 const cb = clipFromScope * glm::vec4(b.pos, 1.0f);
        glm::vec4 const cc = clipFromScope * glm::vec4(c.pos, 1.0f);
        auto validVec4     = [](glm::vec4 const& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w) && v.w > 1e-5f;
        };
        if (!validVec4(ca) || !validVec4(cb) || !validVec4(cc)) return;
        glm::vec2 const na{ca.x / ca.w, ca.y / ca.w};
        glm::vec2 const nb{cb.x / cb.w, cb.y / cb.w};
        glm::vec2 const nc{cc.x / cc.w, cc.y / cc.w};
        float const     area2 = (nb.x - na.x) * (nc.y - na.y) - (nb.y - na.y) * (nc.x - na.x);
        if (std::abs(area2) < 1e-10f) return;
        outVerts.push_back(ScopeLensClipVertex{{ca.x, ca.y, ca.z, ca.w}, {a.uv.x, a.uv.y}});
        outVerts.push_back(ScopeLensClipVertex{{cb.x, cb.y, cb.z, cb.w}, {b.uv.x, b.uv.y}});
        outVerts.push_back(ScopeLensClipVertex{{cc.x, cc.y, cc.z, cc.w}, {c.uv.x, c.uv.y}});
    };

    for (size_t q = 0; q + 4 <= clippedQuads.size(); q += 4) {
        Vertex const& v0 = clippedQuads[q];
        Vertex const& v1 = clippedQuads[q + 1];
        Vertex const& v2 = clippedQuads[q + 2];
        Vertex const& v3 = clippedQuads[q + 3];
        emitTri(v0, v1, v2);
        glm::vec3 const d32 = v3.pos - v2.pos;
        if (glm::dot(d32, d32) > 1e-12f) {
            emitTri(v0, v2, v3);
        }
    }
}

inline void packHudQuadClipTriangles(
    float                             x,
    float                             y,
    float                             w,
    float                             h,
    float                             u0,
    float                             v0,
    float                             du,
    float                             dv,
    float                             screenW,
    float                             screenH,
    std::vector<ScopeLensClipVertex>& outVerts
) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h)
        || !std::isfinite(u0) || !std::isfinite(v0) || !std::isfinite(du) || !std::isfinite(dv)
        || !std::isfinite(screenW) || !std::isfinite(screenH)
        || screenW <= 1e-3f || screenH <= 1e-3f || w <= 0.0f || h <= 0.0f) {
        return;
    }
    auto const toNdcX = [screenW](float gx) { return (gx / screenW) * 2.0f - 1.0f; };
    auto const toNdcY = [screenH](float gy) { return 1.0f - (gy / screenH) * 2.0f; };
    float const nx0 = toNdcX(x);
    float const nx1 = toNdcX(x + w);
    float const ny0 = toNdcY(y);
    float const ny1 = toNdcY(y + h);
    float const u1  = u0 + du;
    float const v1  = v0 + dv;
    ScopeLensClipVertex const tl{{nx0, ny0, 0.0f, 1.0f}, {u0, v0}};
    ScopeLensClipVertex const bl{{nx0, ny1, 0.0f, 1.0f}, {u0, v1}};
    ScopeLensClipVertex const br{{nx1, ny1, 0.0f, 1.0f}, {u1, v1}};
    ScopeLensClipVertex const tr{{nx1, ny0, 0.0f, 1.0f}, {u1, v0}};
    outVerts.push_back(tl);
    outVerts.push_back(bl);
    outVerts.push_back(br);
    outVerts.push_back(tl);
    outVerts.push_back(br);
    outVerts.push_back(tr);
}

inline void packHudAsciiTextClipTriangles(
    std::string_view                  text,
    float                             x,
    float                             y,
    float                             scale,
    float                             screenW,
    float                             screenH,
    std::vector<ScopeLensClipVertex>& outVerts
) {
    if (text.empty() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(scale) || scale <= 0.0f
        || !std::isfinite(screenW) || !std::isfinite(screenH) || screenW <= 1e-3f || screenH <= 1e-3f) {
        return;
    }
    float       cursor = x;
    float const yTop   = y + static_cast<float>(textshow::FontGlyphRowOffset) * textshow::FontTexelToGuiPx * scale;
    float const gh     = static_cast<float>(textshow::FontGlyphRows) * textshow::FontTexelToGuiPx * scale;
    float const dv     = static_cast<float>(textshow::FontGlyphRows) / static_cast<float>(textshow::FontAtlasHeight);
    for (size_t i = 0; i < text.size(); ++i) {
        if (i + 2 < text.size()
            && static_cast<unsigned char>(text[i]) == 0xC2u
            && static_cast<unsigned char>(text[i + 1]) == 0xA7u) {
            i += 2;
            continue;
        }
        auto const uc = static_cast<unsigned char>(text[i]);
        if (uc >= 0x80u && uc < 0xC0u) continue;
        if (text[i] == ' ') {
            cursor += textshow::glyphAdvance(' ') * scale;
            continue;
        }
        float const adv = textshow::glyphAdvance(text[i]);
        float const w   = std::max(0.5f, adv - 1.0f);
        int const   idx = (uc >= 0x20u && uc <= 0x7Eu) ? static_cast<int>(uc - 0x20u) : ('?' - 0x20);
        if (idx != 0) {
            int const   col    = idx % textshow::FontAtlasCols;
            int const   row    = idx / textshow::FontAtlasCols;
            float const texelW = w / textshow::FontTexelToGuiPx;
            float const u0     = static_cast<float>(col * textshow::FontCellSize) / static_cast<float>(textshow::FontAtlasWidth);
            float const v0     = static_cast<float>(row * textshow::FontCellSize + textshow::FontGlyphRowOffset)
                             / static_cast<float>(textshow::FontAtlasHeight);
            float const du     = texelW / static_cast<float>(textshow::FontAtlasWidth);
            packHudQuadClipTriangles(cursor, yTop, w * scale, gh, u0, v0, du, dv, screenW, screenH, outVerts);
        }
        cursor += adv * scale;
    }
}

inline void decodeUtf8Codepoints(std::string_view text, std::vector<uint32_t>& out) {
    out.clear();
    for (size_t i = 0; i < text.size();) {
        auto const b0 = static_cast<unsigned char>(text[i]);
        if (b0 < 0x80u) {
            out.push_back(b0);
            ++i;
        } else if (b0 < 0xC0u) {
            ++i;
        } else if (b0 < 0xE0u && i + 1 < text.size()) {
            auto const b1 = static_cast<unsigned char>(text[i + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                out.push_back(((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu));
                i += 2;
            } else {
                out.push_back('?');
                ++i;
            }
        } else if (b0 < 0xF0u && i + 2 < text.size()) {
            auto const b1 = static_cast<unsigned char>(text[i + 1]);
            auto const b2 = static_cast<unsigned char>(text[i + 2]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                out.push_back(((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu));
                i += 3;
            } else {
                out.push_back('?');
                ++i;
            }
        } else if (b0 < 0xF8u && i + 3 < text.size()) {
            auto const b1 = static_cast<unsigned char>(text[i + 1]);
            auto const b2 = static_cast<unsigned char>(text[i + 2]);
            auto const b3 = static_cast<unsigned char>(text[i + 3]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                out.push_back(((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu));
                i += 4;
            } else {
                out.push_back('?');
                ++i;
            }
        } else {
            out.push_back('?');
            ++i;
        }
    }
}

struct UnicodeGlyphBounds {
    uint32_t xMin  = 0;
    uint32_t xMax  = 0;
    bool     empty = true;
};

inline UnicodeGlyphBounds scanUnicodeGlyphBounds(
    uint8_t const* rgba,
    uint32_t       texW,
    uint32_t       texH,
    uint32_t       codepoint
) {
    if (!rgba || texW < 16u || texH < 16u || (texW % 16u) != 0u || (texH % 16u) != 0u) {
        return {};
    }
    uint32_t const cellW = texW / 16u;
    uint32_t const cellH = texH / 16u;
    uint32_t const idx   = codepoint & 0xFFu;
    uint32_t const col   = idx & 15u;
    uint32_t const row   = (idx >> 4) & 15u;
    uint32_t const baseX = col * cellW;
    uint32_t const baseY = row * cellH;
    uint32_t       minX  = cellW;
    uint32_t       maxX  = 0;
    bool           found = false;
    for (uint32_t py = 0; py < cellH; ++py) {
        size_t const rowOff = static_cast<size_t>(baseY + py) * texW;
        for (uint32_t px = 0; px < cellW; ++px) {
            uint8_t const a = rgba[(rowOff + baseX + px) * 4u + 3u];
            if (a > 0u) {
                found = true;
                minX  = std::min(minX, px);
                maxX  = std::max(maxX, px);
            }
        }
    }
    if (!found) return {};
    return UnicodeGlyphBounds{minX, maxX, false};
}

inline void computeUnicodeGlyphMetrics(
    UnicodeGlyphBounds const& b,
    uint32_t                  cellW,
    uint32_t                  codepoint,
    float&                    outSrcX,
    float&                    outInkW,
    float&                    outDrawW,
    float&                    outAdvance
) {
    if (codepoint == ' ') {
        outSrcX    = 0.0f;
        outInkW    = 0.0f;
        outDrawW   = 0.0f;
        outAdvance = 4.0f;
        return;
    }
    if (codepoint == 0x3000u) {
        outSrcX    = 0.0f;
        outInkW    = 0.0f;
        outDrawW   = 0.0f;
        outAdvance = 8.0f;
        return;
    }
    if (b.empty || cellW == 0u) {
        outSrcX    = 0.0f;
        outInkW    = 0.0f;
        outDrawW   = 0.0f;
        outAdvance = 4.0f;
        return;
    }
    outSrcX                  = static_cast<float>(b.xMin);
    outInkW                  = static_cast<float>(b.xMax - b.xMin + 1u);
    float const unitPerTexel = 8.0f / static_cast<float>(cellW);
    outDrawW                 = outInkW * unitPerTexel;
    outAdvance               = outDrawW + 1.0f;
}

inline std::string resolveUnicodeFontPrefix(std::string_view unicodeFontSource) {
    if (unicodeFontSource.empty()) return "font/glyph_";
    if (unicodeFontSource.ends_with(".png")) {
        unicodeFontSource.remove_suffix(4);
    }
    auto isHex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    if (unicodeFontSource.size() >= 8) {
        auto const tail = unicodeFontSource.substr(unicodeFontSource.size() - 8);
        if (tail.starts_with("glyph_") && isHex(tail[6]) && isHex(tail[7])) {
            unicodeFontSource.remove_suffix(2);
            return std::string(unicodeFontSource);
        }
    }
    if (unicodeFontSource.ends_with("glyph_")) {
        return std::string(unicodeFontSource);
    }
    if (unicodeFontSource.ends_with("glyph")) {
        return std::string(unicodeFontSource) + "_";
    }
    return "font/glyph_";
}

inline void adjustThermalDepthProjectionForArke(
    float  d3dP22,
    float  d3dP32,
    float  fallbackD3dP22,
    float  fallbackD3dP32,
    float& outP22,
    float& outP32
) {
    // ARKE's Iris/OpenGL-converted depthtex0 uses near = 0.05 (2x Bedrock's 0.025).
    // Doubling near for a D3D12 [0,1] projection (-f/(f-n), -fn/(f-n)) maps to
    // (2*P22 + 1, 2*P32), matching both raw OpenGL [-1,1] projection and Iris near=0.05.
    float const baseP22 = (std::abs(fallbackD3dP32) > 1e-6f) ? fallbackD3dP22 : d3dP22;
    float const baseP32 = (std::abs(fallbackD3dP32) > 1e-6f) ? fallbackD3dP32 : d3dP32;
    outP22              = 2.0f * baseP22 + 1.0f;
    outP32              = 2.0f * baseP32;
}

struct DepthDiagRgb {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

inline DepthDiagRgb encodeThermalDepthDiagColor(float sceneZ, float dScene, float minValidSceneZ) {
    if (!std::isfinite(sceneZ) || sceneZ <= 0.0f) {
        return DepthDiagRgb{40u, 0u, 40u};
    }
    if (minValidSceneZ > 0.0f && sceneZ <= minValidSceneZ) {
        float const t = std::clamp(sceneZ / minValidSceneZ, 0.0f, 1.0f);
        return DepthDiagRgb{255u, static_cast<uint8_t>(t * 96.0f), 0u};
    }
    if (sceneZ >= 0.9999f || !std::isfinite(dScene) || dScene <= 0.0f) {
        return DepthDiagRgb{0u, 0u, 0u};
    }
    if (dScene < 1.0f) {
        return DepthDiagRgb{255u, 0u, 255u};
    }
    auto u8 = [](float x) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    if (dScene < 4.0f) {
        float const t = (dScene - 1.0f) / 3.0f;
        return DepthDiagRgb{0u, 255u, u8(1.0f - t)};
    }
    if (dScene < 16.0f) {
        float const t = (dScene - 4.0f) / 12.0f;
        return DepthDiagRgb{u8(t), 255u, 0u};
    }
    float const t = std::clamp((dScene - 16.0f) / (128.0f - 16.0f), 0.0f, 1.0f);
    return DepthDiagRgb{u8((1.0f - t) * 0.9f), u8((1.0f - t) * 0.7f), u8(0.35f + 0.65f * t)};
}

inline void packThermalSkinnedTriangles(
    std::span<glm::vec3 const>        positions,
    std::span<uint16_t const>         boneIds,
    std::span<uint32_t const>         indices,
    bool                              isQuadList,
    bool                              useBones,
    std::span<glm::mat4 const>        boneMatrices,
    glm::mat4 const&                  clipFromActor,
    std::vector<ScopeLensClipVertex>& outVerts,
    size_t                            maxVerts,
    std::span<glm::vec2 const>        uvs = {}
) {
    if (positions.empty() || outVerts.size() + 3 > maxVerts) return;

    auto boneIsActive = [&](uint16_t b) -> bool {
        if (!useBones || b >= boneMatrices.size()) return true;
        auto const& m  = boneMatrices[b];
        float const s2 = glm::dot(glm::vec3(m[0]), glm::vec3(m[0]))
                       + glm::dot(glm::vec3(m[1]), glm::vec3(m[1]))
                       + glm::dot(glm::vec3(m[2]), glm::vec3(m[2]));
        return s2 > 1e-10f;
    };

    auto vertexBoneActive = [&](uint32_t idx) -> bool {
        if (!useBones || idx >= boneIds.size()) return true;
        return boneIsActive(boneIds[idx]);
    };

    auto xform = [&](uint32_t idx) -> glm::vec4 {
        glm::vec4 p4(positions[idx], 1.0f);
        if (useBones && idx < boneIds.size()) {
            uint16_t const b = boneIds[idx];
            if (b < boneMatrices.size()) {
                p4 = boneMatrices[b] * p4;
            }
        }
        return clipFromActor * p4;
    };

    auto uvOf = [&](uint32_t idx) -> glm::vec2 {
        return idx < uvs.size() ? uvs[idx] : glm::vec2{0.0f, 0.0f};
    };

    auto finiteVec4 = [](glm::vec4 const& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
    };

    auto emitTriIdx = [&](uint32_t ia, uint32_t ib, uint32_t ic) -> bool {
        if (outVerts.size() + 3 > maxVerts) return false;
        if (ia >= positions.size() || ib >= positions.size() || ic >= positions.size()) return true;
        if (useBones && !boneIds.empty() && (!vertexBoneActive(ia) || !vertexBoneActive(ib) || !vertexBoneActive(ic))) {
            return true;
        }
        glm::vec4 const ca = xform(ia);
        glm::vec4 const cb = xform(ib);
        glm::vec4 const cc = xform(ic);
        if (!finiteVec4(ca) || !finiteVec4(cb) || !finiteVec4(cc)) return true;
        if (ca.w <= 0.0f && cb.w <= 0.0f && cc.w <= 0.0f) return true;
        if (ca.x < -ca.w && cb.x < -cb.w && cc.x < -cc.w) return true;
        if (ca.x > ca.w && cb.x > cb.w && cc.x > cc.w) return true;
        if (ca.y < -ca.w && cb.y < -cb.w && cc.y < -cc.w) return true;
        if (ca.y > ca.w && cb.y > cb.w && cc.y > cc.w) return true;
        glm::vec2 const uva = uvOf(ia);
        glm::vec2 const uvb = uvOf(ib);
        glm::vec2 const uvc = uvOf(ic);
        outVerts.push_back(ScopeLensClipVertex{{ca.x, ca.y, ca.z, ca.w}, {uva.x, uva.y}});
        outVerts.push_back(ScopeLensClipVertex{{cb.x, cb.y, cb.z, cb.w}, {uvb.x, uvb.y}});
        outVerts.push_back(ScopeLensClipVertex{{cc.x, cc.y, cc.z, cc.w}, {uvc.x, uvc.y}});
        return true;
    };

    if (!indices.empty()) {
        size_t const step = isQuadList ? 4u : 3u;
        for (size_t i = 0; i + step <= indices.size(); i += step) {
            uint32_t const i0 = indices[i];
            uint32_t const i1 = indices[i + 1];
            uint32_t const i2 = indices[i + 2];
            if (!emitTriIdx(i0, i1, i2)) break;
            if (isQuadList) {
                uint32_t const i3 = indices[i + 3];
                if (i3 != i2 && i3 < positions.size() && i2 < positions.size()) {
                    glm::vec3 const d32 = positions[i3] - positions[i2];
                    if (glm::dot(d32, d32) > 1e-12f) {
                        if (!emitTriIdx(i0, i2, i3)) break;
                    }
                }
            }
        }
    } else {
        uint32_t const total = static_cast<uint32_t>(positions.size());
        uint32_t const step  = isQuadList ? 4u : 3u;
        for (uint32_t i = 0; i + step <= total; i += step) {
            if (!emitTriIdx(i, i + 1, i + 2)) break;
            if (isQuadList) {
                glm::vec3 const d32 = positions[i + 3] - positions[i + 2];
                if (glm::dot(d32, d32) > 1e-12f) {
                    if (!emitTriIdx(i, i + 2, i + 3)) break;
                }
            }
        }
    }
}

inline void packScopeLensRawClipTriangles(
    std::span<Vertex const>           quads,
    glm::mat4 const&                  clipFromBone,
    std::vector<ScopeLensClipVertex>& outVerts
) {
    auto emitTri = [&](Vertex const& a, Vertex const& b, Vertex const& c) {
        glm::vec4 const ca = clipFromBone * glm::vec4(a.pos, 1.0f);
        glm::vec4 const cb = clipFromBone * glm::vec4(b.pos, 1.0f);
        glm::vec4 const cc = clipFromBone * glm::vec4(c.pos, 1.0f);
        auto finiteVec4    = [](glm::vec4 const& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
        };
        if (!finiteVec4(ca) || !finiteVec4(cb) || !finiteVec4(cc)) return;
        if (ca.w <= 0.0f && cb.w <= 0.0f && cc.w <= 0.0f) return;
        if (ca.z < -ca.w && cb.z < -cb.w && cc.z < -cc.w) return;
        if (ca.z > ca.w && cb.z > cb.w && cc.z > cc.w) return;
        outVerts.push_back(ScopeLensClipVertex{{ca.x, ca.y, ca.z, ca.w}, {a.uv.x, a.uv.y}});
        outVerts.push_back(ScopeLensClipVertex{{cb.x, cb.y, cb.z, cb.w}, {b.uv.x, b.uv.y}});
        outVerts.push_back(ScopeLensClipVertex{{cc.x, cc.y, cc.z, cc.w}, {c.uv.x, c.uv.y}});
    };

    for (size_t q = 0; q + 4 <= quads.size(); q += 4) {
        Vertex const& v0 = quads[q];
        Vertex const& v1 = quads[q + 1];
        Vertex const& v2 = quads[q + 2];
        Vertex const& v3 = quads[q + 3];
        emitTri(v0, v1, v2);
        glm::vec3 const d32 = v3.pos - v2.pos;
        if (glm::dot(d32, d32) > 1e-12f) {
            emitTri(v0, v2, v3);
        }
    }
}

struct LensScreenBounds {
    bool  valid   = false;
    float centerU = 0.5f;
    float centerV = 0.5f;
    float radiusU = 0.0f;
    float radiusV = 0.0f;
};

inline LensScreenBounds computeLensScreenBounds(
    std::span<Vertex const> vertsInScopeSpace,
    glm::mat4 const&        clipFromScope
) {
    LensScreenBounds out;
    if (vertsInScopeSpace.empty()) return out;

    float minU = std::numeric_limits<float>::infinity();
    float minV = std::numeric_limits<float>::infinity();
    float maxU = -std::numeric_limits<float>::infinity();
    float maxV = -std::numeric_limits<float>::infinity();

    for (auto const& v : vertsInScopeSpace) {
        glm::vec4 const c = clipFromScope * glm::vec4(v.pos, 1.0f);
        if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) || !std::isfinite(c.w) || c.w <= 1e-4f) {
            return LensScreenBounds{};
        }
        float const u = (c.x / c.w) * 0.5f + 0.5f;
        float const vUv = 0.5f - (c.y / c.w) * 0.5f;
        minU = std::min(minU, u);
        maxU = std::max(maxU, u);
        minV = std::min(minV, vUv);
        maxV = std::max(maxV, vUv);
    }

    if (!std::isfinite(minU) || !std::isfinite(minV) || !std::isfinite(maxU) || !std::isfinite(maxV)) {
        return LensScreenBounds{};
    }
    if ((maxU - minU) <= 1e-5f || (maxV - minV) <= 1e-5f) {
        return LensScreenBounds{};
    }
    out.valid   = true;
    out.centerU = 0.5f * (minU + maxU);
    out.centerV = 0.5f * (minV + maxV);
    out.radiusU = 0.5f * (maxU - minU);
    out.radiusV = 0.5f * (maxV - minV);
    return out;
}

template <typename Payload>
class ScopeLensFrameRing {
public:
    void publish(void const* frameKey, Payload&& payload) {
        if (!frameKey) return;
        std::lock_guard lock(mMutex);
        uint64_t const  seq = ++mSeq;
        for (auto& slot : mSlots) {
            if (slot.occupied && slot.key == frameKey) {
                slot.payload = std::move(payload);
                slot.seq     = seq;
                return;
            }
        }
        size_t target = 0;
        bool   foundEmpty = false;
        for (size_t i = 0; i < mSlots.size(); ++i) {
            if (!mSlots[i].occupied) {
                target     = i;
                foundEmpty = true;
                break;
            }
            if (mSlots[i].seq < mSlots[target].seq) {
                target = i;
            }
        }
        (void)foundEmpty;
        mSlots[target].key      = frameKey;
        mSlots[target].seq      = seq;
        mSlots[target].payload  = std::move(payload);
        mSlots[target].occupied = true;
    }

    std::optional<Payload> consume(void const* frameKey) {
        if (!frameKey) return std::nullopt;
        std::lock_guard lock(mMutex);
        for (auto& slot : mSlots) {
            if (slot.occupied && slot.key == frameKey) {
                Payload out     = std::move(slot.payload);
                slot.occupied   = false;
                slot.key        = nullptr;
                slot.seq        = 0;
                return out;
            }
        }
        return std::nullopt;
    }

    std::optional<Payload> consumeExactOrLatest(void const* frameKey, bool& outExactHit) {
        outExactHit = false;
        std::lock_guard lock(mMutex);
        if (frameKey) {
            for (auto& slot : mSlots) {
                if (slot.occupied && slot.key == frameKey) {
                    Payload out   = std::move(slot.payload);
                    slot.occupied = false;
                    slot.key      = nullptr;
                    slot.seq      = 0;
                    outExactHit   = true;
                    return out;
                }
            }
        }
        size_t bestIdx = mSlots.size();
        for (size_t i = 0; i < mSlots.size(); ++i) {
            if (!mSlots[i].occupied) continue;
            if (bestIdx == mSlots.size() || mSlots[i].seq > mSlots[bestIdx].seq) {
                bestIdx = i;
            }
        }
        if (bestIdx == mSlots.size()) return std::nullopt;
        Payload out = std::move(mSlots[bestIdx].payload);
        for (auto& slot : mSlots) {
            slot.occupied = false;
            slot.key      = nullptr;
            slot.seq      = 0;
            slot.payload  = Payload{};
        }
        return out;
    }

    void clear() {
        std::lock_guard lock(mMutex);
        for (auto& slot : mSlots) {
            slot.occupied = false;
            slot.key      = nullptr;
            slot.seq      = 0;
            slot.payload  = Payload{};
        }
    }

private:
    struct Slot {
        void const* key      = nullptr;
        uint64_t    seq      = 0;
        bool        occupied = false;
        Payload     payload{};
    };

    std::mutex           mMutex;
    uint64_t             mSeq = 0;
    std::array<Slot, 4>  mSlots{};
};

template <typename Payload, size_t Capacity = 8>
class ScopeLensFrameNumberRing {
public:
    void publish(uint32_t frameNum, uint32_t predRet, Payload&& payload) {
        std::lock_guard lock(mMutex);
        uint64_t const  seq = ++mSeq;
        for (auto& slot : mSlots) {
            if (slot.occupied && slot.frameNum == frameNum) {
                slot.predRet = predRet;
                slot.payload = std::move(payload);
                slot.seq     = seq;
                return;
            }
        }
        size_t target = 0;
        for (size_t i = 0; i < mSlots.size(); ++i) {
            if (!mSlots[i].occupied) {
                target = i;
                break;
            }
            if (mSlots[i].seq < mSlots[target].seq) {
                target = i;
            }
        }
        mSlots[target].frameNum = frameNum;
        mSlots[target].predRet  = predRet;
        mSlots[target].seq      = seq;
        mSlots[target].payload  = std::move(payload);
        mSlots[target].occupied = true;
    }

    void rekey(uint32_t oldFrameNum, uint32_t newFrameNum) {
        if (oldFrameNum == newFrameNum) return;
        std::lock_guard lock(mMutex);
        size_t          srcIdx = mSlots.size();
        for (size_t i = 0; i < mSlots.size(); ++i) {
            if (mSlots[i].occupied && mSlots[i].frameNum == oldFrameNum) {
                srcIdx = i;
                break;
            }
        }
        if (srcIdx == mSlots.size()) return;
        for (size_t i = 0; i < mSlots.size(); ++i) {
            if (i != srcIdx && mSlots[i].occupied && mSlots[i].frameNum == newFrameNum) {
                mSlots[i].occupied = false;
                mSlots[i].frameNum = 0;
                mSlots[i].predRet  = 0;
                mSlots[i].seq      = 0;
                mSlots[i].payload  = Payload{};
            }
        }
        mSlots[srcIdx].frameNum = newFrameNum;
    }

    bool singleUnconsumedPredRet(uint32_t& outPredRet) const {
        std::lock_guard lock(mMutex);
        size_t          count = 0;
        uint32_t        pred  = 0;
        for (auto const& slot : mSlots) {
            if (!slot.occupied) continue;
            ++count;
            pred = slot.predRet;
        }
        if (count == 1 && pred != 0) {
            outPredRet = pred;
            return true;
        }
        return false;
    }

    std::optional<Payload> consumeExact(uint32_t renderFrameNum) {
        std::lock_guard        lock(mMutex);
        std::optional<Payload> out;
        for (auto& slot : mSlots) {
            if (!slot.occupied) continue;
            if (slot.frameNum == renderFrameNum) {
                out           = std::move(slot.payload);
                slot.occupied = false;
                slot.frameNum = 0;
                slot.predRet  = 0;
                slot.seq      = 0;
                slot.payload  = Payload{};
            } else if (static_cast<int32_t>(slot.frameNum - renderFrameNum) < 0) {
                // Prune only strictly older frames; never wipe newer in-flight frames.
                slot.occupied = false;
                slot.frameNum = 0;
                slot.predRet  = 0;
                slot.seq      = 0;
                slot.payload  = Payload{};
            }
        }
        return out;
    }

    size_t size() const {
        std::lock_guard lock(mMutex);
        size_t          count = 0;
        for (auto const& slot : mSlots) {
            if (slot.occupied) ++count;
        }
        return count;
    }

    void clear() {
        std::lock_guard lock(mMutex);
        for (auto& slot : mSlots) {
            slot.occupied = false;
            slot.frameNum = 0;
            slot.predRet  = 0;
            slot.seq      = 0;
            slot.payload  = Payload{};
        }
    }

private:
    struct Slot {
        uint32_t frameNum = 0;
        uint32_t predRet  = 0;
        uint64_t seq      = 0;
        bool     occupied = false;
        Payload  payload{};
    };

    mutable std::mutex           mMutex;
    uint64_t                     mSeq = 0;
    std::array<Slot, Capacity>   mSlots{};
};

inline constexpr char kScopeLensHlsl[] = R"hlsl(
Texture2D<float4>  gAuxTex          : register(t0);
Texture2D<float4>  gSceneTex        : register(t1);
Texture2D<float4>  gThermalTex      : register(t2);
Texture2D<float>   gWorldDepthTex   : register(t3);
Texture2DMS<float> gWorldDepthTexMS : register(t4);
SamplerState       gSampler         : register(s0);
SamplerState       gPointSampler    : register(s1);

cbuffer LensParams : register(b0) {
    float4 gP0; // Optical: screenW, screenH, centerU, centerV; Thermal: screenW, screenH, depthW, depthH
    float4 gP1; // Optical: distortion, aberration, edgeWidth, vigStr; Thermal: signedP22, signedP32, depthValid, sampleCount
    float4 gP2; // Optical: vigWidth, visionMode, visionGain, visionNoise; Thermal: useAlphaTex, minValidSceneZ, flipDepthY, 0
    float4 gP3; // Optical: tintR, tintG, tintB, sensorTime
};

struct VSIn {
    float4 clipPos : POSITION;
    float2 uv      : TEXCOORD0;
};

struct PSIn {
    float4 pos         : SV_POSITION;
    float2 uv          : TEXCOORD0;
    float  linearDepth : TEXCOORD1;
};

PSIn VSMain(VSIn input) {
    PSIn output;
    output.pos         = float4(input.clipPos.x, input.clipPos.y, 0.0f, input.clipPos.w);
    output.uv          = input.uv;
    output.linearDepth = input.clipPos.w;
    return output;
}

PSIn VSMainDepth(VSIn input) {
    PSIn output;
    float zD3d = 0.5f * input.clipPos.z + 0.5f * input.clipPos.w;
    output.pos = float4(
        input.clipPos.x + gP0.x * input.clipPos.w,
        input.clipPos.y + gP0.y * input.clipPos.w,
        zD3d,
        input.clipPos.w
    );
    output.uv          = input.uv;
    output.linearDepth = input.clipPos.w;
    return output;
}

PSIn VSMainThermal(VSIn input) {
    PSIn output;
    output.pos         = float4(input.clipPos.x, input.clipPos.y, 0.5f * input.clipPos.z + 0.5f * input.clipPos.w, input.clipPos.w);
    output.uv          = input.uv;
    output.linearDepth = input.clipPos.w;
    return output;
}

float4 PSAlphaCutoutDepth(PSIn input) : SV_TARGET {
    float a = gAuxTex.Sample(gPointSampler, input.uv).a;
    if (a < gP1.x) discard;
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
}

float4 PSMaskNoop(PSIn input) : SV_TARGET {
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
}

float4 PSThermalWhite(PSIn input) : SV_TARGET {
    return float4(1.0f, 1.0f, 1.0f, 1.0f);
}

int2 thermalDepthCoord(float2 posXy) {
    float2 depthSize = max(gP0.zw, float2(1.0f, 1.0f));
    float2 scale     = depthSize / max(gP0.xy, float2(1.0f, 1.0f));
    int2   maxCoord  = int2(depthSize) - int2(1, 1);
    int2   coord     = clamp(int2(posXy * scale), int2(0, 0), maxCoord);
    if (gP2.z > 0.5f) {
        coord.y = maxCoord.y - coord.y;
    }
    return coord;
}

bool thermalDepthOccluded(float sceneZ, float dEntity) {
    if (gP2.y > 0.0f && sceneZ <= gP2.y) {
        return false;
    }
    float denom  = sceneZ + gP1.x;
    float dScene = (abs(denom) < 1e-7f) ? 1e6f : (gP1.y / denom);
    float bias   = max(0.25f, dEntity * 0.04f);
    return (dScene > 0.0f) && (dEntity > dScene + bias);
}

float4 PSThermalMask(PSIn input) : SV_TARGET {
    if (gP2.x > 0.5f && gAuxTex.Sample(gPointSampler, input.uv).a < 0.5f) {
        discard;
    }
    if (gP1.z > 0.5f) {
        float sceneZ = gWorldDepthTex.Load(int3(thermalDepthCoord(input.pos.xy), 0));
        if (thermalDepthOccluded(sceneZ, input.linearDepth)) {
            discard;
        }
    }
    return float4(1.0f, 1.0f, 1.0f, 1.0f);
}

float4 PSThermalMaskMS(PSIn input) : SV_TARGET {
    if (gP2.x > 0.5f && gAuxTex.Sample(gPointSampler, input.uv).a < 0.5f) {
        discard;
    }
    if (gP1.z > 0.5f) {
        int2  dCoord      = thermalDepthCoord(input.pos.xy);
        int   sampleCount = clamp((int)round(gP1.w), 1, 16);
        bool  reverseZ    = (gP1.y > 0.0f);
        float sceneZ      = reverseZ ? 1.0f : 0.0f;
        [unroll]
        for (int s = 0; s < 16; ++s) {
            if (s < sampleCount) {
                float sz = gWorldDepthTexMS.Load(dCoord, s);
                sceneZ   = reverseZ ? min(sceneZ, sz) : max(sceneZ, sz);
            }
        }
        if (thermalDepthOccluded(sceneZ, input.linearDepth)) {
            discard;
        }
    }
    return float4(1.0f, 1.0f, 1.0f, 1.0f);
}

float2 clampUv(float2 uv, float2 screenSize) {
    float2 halfTexel = 0.5f / max(screenSize, float2(1.0f, 1.0f));
    return clamp(uv, halfTexel, 1.0f - halfTexel);
}

float luminance(float3 c) {
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float grain(float2 fragCoord, float sensorTime) {
    float2 pixel = floor(fragCoord);
    float frame = floor(sensorTime * 30.0f);
    return frac(sin(dot(pixel, float2(12.9898f, 78.233f)) + frame * 37.719f) * 43758.5453f) - 0.5f;
}

float3 ironbow(float heat) {
    float3 cold   = float3(0.015f, 0.01f,  0.06f);
    float3 purple = float3(0.30f,  0.025f, 0.48f);
    float3 red    = float3(0.90f,  0.10f,  0.035f);
    float3 yellow = float3(1.0f,   0.82f,  0.12f);
    if (heat < 0.35f) return lerp(cold,   purple, heat / 0.35f);
    if (heat < 0.65f) return lerp(purple, red,    (heat - 0.35f) / 0.30f);
    if (heat < 0.85f) return lerp(red,    yellow, (heat - 0.65f) / 0.20f);
    return lerp(yellow, float3(1.0f, 1.0f, 1.0f), (heat - 0.85f) / 0.15f);
}

float4 PSMain(PSIn input) : SV_TARGET {
    float3 lens = gAuxTex.Sample(gSampler, input.uv).rgb;
    float3 mult = lerp(float3(1.0f, 1.0f, 1.0f), lens, gP0.x);
    return float4(mult, 1.0f);
}

float4 PSOpticalLens(PSIn input) : SV_TARGET {
    float2 screenSize = max(gP0.xy, float2(1.0f, 1.0f));
    float2 lensCenter = gP0.zw;
    float  distortion = gP1.x;
    float  aberration = gP1.y;
    float  edgeWidth  = gP1.z;
    float  vigStr     = gP1.w;
    float  vigWidth   = gP2.x;
    int    visionMode = (int)round(gP2.y);
    float  visionGain = gP2.z;
    float  visionNoise = gP2.w;
    float3 lensTint   = gP3.xyz;
    float  sensorTime = gP3.w;

    float2 uv       = input.pos.xy / screenSize;
    float2 relative = uv - lensCenter;

    float ramp = 0.0f;
    float edge = 0.0f;
    if (edgeWidth > 0.0f || (vigStr > 0.0f && vigWidth > 0.0f)) {
        float dist = gAuxTex.Sample(gSampler, input.uv).r * 2.0f;
        if (edgeWidth > 0.0f) {
            float width = 0.155f * edgeWidth;
            ramp = 1.0f - smoothstep(0.0f, min(width * 3.0f, 1.0f), dist);
        }
        if (vigStr > 0.0f && vigWidth > 0.0f) {
            float falloff = dist / (0.155f * vigWidth);
            edge = exp(-falloff * falloff) * vigStr;
        }
    }

    float2 sampleUv = uv - relative * distortion * ramp;
    bool   digital  = (visionMode == 1 || visionMode == 2 || visionMode >= 3);
    float2 split    = digital ? float2(0.0f, 0.0f) : (relative * aberration * ramp);

    float3 scene = float3(
        gSceneTex.Sample(gSampler, clampUv(sampleUv - split, screenSize)).r,
        gSceneTex.Sample(gSampler, clampUv(sampleUv, screenSize)).g,
        gSceneTex.Sample(gSampler, clampUv(sampleUv + split, screenSize)).b
    );

    float3 color = scene * lensTint;
    if (visionMode == 1 || visionMode == 2) {
        float  lum      = max(luminance(scene), 0.0f);
        float  boost    = (lum > 1e-6f) ? pow(lum, 0.65f) : 0.0f;
        float  signal   = saturate(1.0f - exp(-boost * visionGain) + grain(input.pos.xy, sensorTime) * visionNoise);
        float3 phosphor = (visionMode == 1) ? float3(0.18f, 1.0f, 0.28f) : float3(0.82f, 0.94f, 1.0f);
        color = phosphor * signal;
    } else if (visionMode >= 3) {
        float detail = saturate(luminance(scene));
        float target = gThermalTex.Sample(gSampler, clampUv(sampleUv, screenSize)).r;
        float heat   = lerp(0.06f + detail * 0.24f, 0.78f + detail * 0.20f, target);
        heat         = saturate(heat + grain(input.pos.xy, sensorTime) * visionNoise);
        if (visionMode == 3) {
            color = float3(heat, heat, heat);
        } else if (visionMode == 4) {
            color = float3(1.0f - heat, 1.0f - heat, 1.0f - heat);
        } else {
            color = ironbow(heat);
        }
    }

    return float4(color * (1.0f - edge), 1.0f);
}

float4 PSReticle(PSIn input) : SV_TARGET {
    float4 tex = gAuxTex.Sample(gPointSampler, input.uv);
    float  outAlpha = tex.a * gP0.w;
    if (outAlpha < gP1.x) discard;
    return float4(tex.rgb * gP0.xyz, outAlpha);
}
)hlsl";

} // namespace tacz::model::scope
