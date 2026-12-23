#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "model/GeoModel.h"

namespace tacz::model {

// RGBA8 in top-to-bottom row order. GeoModel stores Java ModelPart coordinates.
inline GeoModel buildItemIconGeoModel(std::span<uint8_t const> rgba, int width, int height) {
    if (width <= 0 || height <= 0 || rgba.size() / 4 / height < static_cast<std::size_t>(width)) return {};

    GeoModel model;
    model.textureWidth = width;
    model.textureHeight = height;
    auto& root = model.bones.emplace_back();
    root.name = "root";
    model.roots.push_back(0);
    model.byName.emplace(root.name, 0);

    constexpr float front = 0.5f;
    constexpr float back = -0.5f;
    auto u = [width](float x) { return x / width; };
    auto v = [height](float y) { return y / height; };
    // The item basis flips X and maps stored Y=8..24 to Blockbench Y=16..0.
    auto pos = [](float u, float v, float z) -> glm::vec3 { return {8.f - 16.f * u, 8.f + 16.f * v, z}; };
    auto emit = [&](Quad quad, bool reverse) {
        if (reverse) {
            std::reverse(quad.pos.begin(), quad.pos.end());
            std::reverse(quad.uv.begin(), quad.uv.end());
        }
        root.quads.push_back(quad);
    };
    auto caps = [&](int x0, int x1, int y0, int y1) {
        float left = u(x0), right = u(x1), top = v(y0), bottom = v(y1);
        std::array<glm::vec2, 4> uv{{{left, top}, {right, top}, {right, bottom}, {left, bottom}}};
        emit({{pos(left, top, front), pos(right, top, front), pos(right, bottom, front), pos(left, bottom, front)},
            uv, {0, 0, 1}}, true);
        emit({{pos(left, top, back), pos(right, top, back), pos(right, bottom, back), pos(left, bottom, back)},
            uv, {0, 0, -1}}, false);
    };
    // Sample the edge texel at its center across the thickness to avoid sampling its neighbor.
    auto horizontalEdge = [&](int x0, int x1, int y, float sampleY, bool bottom) {
        float left = u(x0), right = u(x1), edge = v(y), sample = v(sampleY);
        emit({{pos(left, edge, front), pos(right, edge, front), pos(right, edge, back), pos(left, edge, back)},
            {{{left, sample}, {right, sample}, {right, sample}, {left, sample}}}, {0, bottom ? 1 : -1, 0}}, bottom);
    };
    auto verticalEdge = [&](int x, int y0, int y1, float sampleX, bool left) {
        float top = v(y0), bottom = v(y1), edge = u(x), sample = u(sampleX);
        emit({{pos(edge, bottom, front), pos(edge, bottom, back), pos(edge, top, back), pos(edge, top, front)},
            {{{sample, bottom}, {sample, bottom}, {sample, top}, {sample, top}}}, {left ? 1 : -1, 0, 0}}, left);
    };

    if (width > 64 || height > 64) {
        caps(0, width, 0, height);
        horizontalEdge(0, width, 0, 0.5f, false);
        horizontalEdge(0, width, height, height - 0.5f, true);
        verticalEdge(0, 0, height, 0.5f, true);
        verticalEdge(width, 0, height, width - 0.5f, false);
        return model;
    }

    auto opaque = [&](int x, int y) {
        return x >= 0 && x < width && y >= 0 && y < height
            && rgba[(static_cast<std::size_t>(y) * width + x) * 4 + 3] > 16;
    };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width;) {
            if (!opaque(x, y)) {
                ++x;
                continue;
            }
            int start = x++;
            while (opaque(x, y)) ++x;
            caps(start, x, y, y + 1);
            verticalEdge(start, y, y + 1, start + 0.5f, true);
            verticalEdge(x, y, y + 1, x - 0.5f, false);
            for (int i = start; i < x; ++i) {
                if (!opaque(i, y - 1)) horizontalEdge(i, i + 1, y, y + 0.5f, false);
                if (!opaque(i, y + 1)) horizontalEdge(i, i + 1, y + 1, y + 0.5f, true);
            }
        }
    }
    return model;
}

} // namespace tacz::model
