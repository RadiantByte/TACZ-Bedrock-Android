#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "pack/ResourceId.h"

namespace tacz::model {
namespace detail {

inline std::size_t labPbrRgbaByteCount(std::size_t availableBytes, int width, int height) {
    if (width <= 0 || height <= 0) return 0;
    auto w = static_cast<std::size_t>(width);
    auto h = static_cast<std::size_t>(height);
    if (w > availableBytes / 4 / h) return 0;
    return w * h * 4;
}

} // namespace detail

inline std::vector<uint8_t> convertLabPbrSpecularToMers(std::span<uint8_t const> labS, int width, int height) {
    std::vector<uint8_t> mers(detail::labPbrRgbaByteCount(labS.size(), width, height));
    for (std::size_t i = 0; i < mers.size(); i += 4) {
        int porosityOrSubsurface = labS[i + 2];
        uint8_t const f0 = labS[i + 1];
        mers[i] = f0 >= 231 ? 204 : (f0 == 230 ? 166 : 0);
        mers[i + 1] = labS[i + 3] < 255
            ? static_cast<uint8_t>((static_cast<int>(labS[i + 3]) * 255 + 127) / 254)
            : 0;
        mers[i + 2] = 255 - labS[i];
        mers[i + 3] = porosityOrSubsurface >= 65
            ? static_cast<uint8_t>(((porosityOrSubsurface - 65) * 255 + 95) / 190) : 0;
    }
    return mers;
}

inline std::vector<uint8_t> convertLabPbrNormalToBedrock(std::span<uint8_t const> labN, int width, int height) {
    std::size_t const byteCount = detail::labPbrRgbaByteCount(labN.size(), width, height);
    std::vector<uint8_t> normal(byteCount);
    if (byteCount == 0) return normal;

    uint8_t minH = 255, maxH = 0;
    for (std::size_t i = 0; i < byteCount; i += 4) {
        uint8_t const a = labN[i + 3];
        if (a > 0) {
            minH = std::min(minH, a);
            maxH = std::max(maxH, a);
        }
    }
    bool const hasHeightVariation = minH < maxH;

    auto heightAt = [&](int sx, int sy, float fallback) -> float {
        int const cx = std::clamp(sx, 0, width - 1);
        int const cy = std::clamp(sy, 0, height - 1);
        uint8_t const a = labN[(static_cast<std::size_t>(cy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(cx)) * 4 + 3];
        return a > 0 ? static_cast<float>(a) / 255.0f : fallback;
    };

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            std::size_t const i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
            float nx = 0.0f;
            float ny = 0.0f;
            float nz = 1.0f;
            if (!(labN[i] == 0 && labN[i + 1] == 0)) {
                nx = (labN[i] / 255.f) * 2.f - 1.f;
                ny = (labN[i + 1] / 255.f) * 2.f - 1.f;
                float const lenSq = nx * nx + ny * ny;
                if (lenSq > 1.0f) {
                    float const invLen = 1.0f / std::sqrt(lenSq);
                    nx *= invLen;
                    ny *= invLen;
                    nz = 0.0f;
                } else {
                    nz = std::sqrt(std::max(0.0f, 1.0f - lenSq));
                }
            }

            if (hasHeightVariation && labN[i + 3] > 0) {
                float const c  = static_cast<float>(labN[i + 3]) / 255.0f;
                float const tl = heightAt(x - 1, y - 1, c);
                float const t  = heightAt(x,     y - 1, c);
                float const tr = heightAt(x + 1, y - 1, c);
                float const l  = heightAt(x - 1, y,     c);
                float const r  = heightAt(x + 1, y,     c);
                float const bl = heightAt(x - 1, y + 1, c);
                float const b  = heightAt(x,     y + 1, c);
                float const br = heightAt(x + 1, y + 1, c);
                float const gx = ((tr + 2.0f * r + br) - (tl + 2.0f * l + bl)) / 8.0f;
                float const gy = ((bl + 2.0f * b + br) - (tl + 2.0f * t + tr)) / 8.0f;
                if (std::abs(gx) > 1e-5f || std::abs(gy) > 1e-5f) {
                    glm::vec3 const hn = glm::normalize(glm::vec3{-gx * 2.0f, gy * 2.0f, 1.0f});
                    if (std::abs(nx) < 0.01f && std::abs(ny) < 0.01f) {
                        nx = hn.x;
                        ny = hn.y;
                        nz = hn.z;
                    } else {
                        glm::vec3 const blended = glm::normalize(glm::vec3{nx + hn.x, ny + hn.y, nz * hn.z});
                        nx = blended.x;
                        ny = blended.y;
                        nz = blended.z;
                    }
                }
            }

            normal[i]     = static_cast<uint8_t>(std::clamp(std::lround((nx * 0.5f + 0.5f) * 255.f), 0l, 255l));
            normal[i + 1] = static_cast<uint8_t>(std::clamp(std::lround((ny * 0.5f + 0.5f) * 255.f), 0l, 255l));
            normal[i + 2] = static_cast<uint8_t>(std::clamp(std::lround((nz * 0.5f + 0.5f) * 255.f), 0l, 255l));
            normal[i + 3] = 255;
        }
    }
    return normal;
}

inline std::string pbrCompanionAssetPath(pack::ResourceId const& textureId, std::string_view suffix) {
    std::string_view path = textureId.path;
    if (path.ends_with(".png")) path.remove_suffix(4);
    auto asset = "assets/" + textureId.ns + "/textures/";
    asset.append(path).append(suffix).append(".png");
    return asset;
}

} // namespace tacz::model
