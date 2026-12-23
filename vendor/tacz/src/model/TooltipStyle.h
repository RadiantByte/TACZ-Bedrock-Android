#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace tacz::model::tooltip {

inline constexpr float PadLeft = 5.f;
inline constexpr float PadRight = 4.f;
inline constexpr float PadTop = 5.f;
inline constexpr float PadBottom = 3.f;
inline constexpr float OffsetX = 10.f;
inline constexpr float OffsetY = -10.f;
inline constexpr float ViewportMargin = 0.5f;
inline constexpr float TitleGap = 2.f;
inline constexpr float CollapsedShiftGap = 5.f;
inline constexpr float CollapsedFooterGap = 3.f;
inline constexpr float ExpandedFooterGap = 6.f;
inline constexpr float DefaultMaxTooltipTextWidth = 300.f;

struct SliceStyle {
    float w = 4.f, e = 4.f, n = 4.f, s = 4.f;
    std::array<float, 4> u{0.f, 0.25f, 0.75f, 1.f};
    std::array<float, 4> v{0.f, 0.25f, 0.75f, 1.f};
    std::uint32_t excluded = 0;

    bool operator==(SliceStyle const&) const = default;

    bool valid() const {
        auto validBorder = [](float border) { return std::isfinite(border) && border >= 0.f; };
        auto validUV = [](std::array<float, 4> const& cuts, float first, float last) {
            return std::all_of(cuts.begin(), cuts.end(), [](float cut) {
                return std::isfinite(cut) && cut >= 0.f && cut <= 1.f;
            }) && std::is_sorted(cuts.begin(), cuts.end())
                && (first == 0.f || cuts[1] > cuts[0]) && cuts[2] > cuts[1] && (last == 0.f || cuts[3] > cuts[2]);
        };
        return validBorder(w) && validBorder(e) && validBorder(n) && validBorder(s) && validUV(u, w, e) && validUV(v, n, s);
    }
};

inline constexpr SliceStyle DefaultSliceStyle{};

struct BoxLayout {
    float boxX = 0, boxY = 0, boxW = 0, boxH = 0;
    float textX = 0, textY = 0, textW = 0, textH = 0;
    float lineStep = 0, scale = 0;
    bool flippedLeft = false;
};

inline BoxLayout computeTooltipLayout(float cursorX, float cursorY, float rawContentW, float rawContentH,
    float viewportW, float viewportH) {
    if (!std::isfinite(cursorX) || !std::isfinite(cursorY) || !std::isfinite(rawContentW) || !std::isfinite(rawContentH)
        || !std::isfinite(viewportW) || !std::isfinite(viewportH) || rawContentW <= 0.f || rawContentH <= 0.f) return {};

    float const availableW = viewportW - 2.f * ViewportMargin;
    float const availableH = viewportH - 2.f * ViewportMargin;
    if (availableW <= 0.f || availableH <= 0.f) return {};

    float const rawBoxW = rawContentW + (PadLeft + PadRight);
    float const rawBoxH = rawContentH + (PadTop + PadBottom);
    if (!std::isfinite(rawBoxW) || !std::isfinite(rawBoxH)) return {};

    BoxLayout box;
    box.scale = std::min({1.f, availableW / rawBoxW, availableH / rawBoxH});
    if (box.scale <= 0.f) return {};
    box.textW = rawContentW * box.scale;
    box.textH = rawContentH * box.scale;
    box.boxW = rawBoxW * box.scale;
    box.boxH = rawBoxH * box.scale;

    float const right = cursorX + OffsetX;
    float const left = cursorX - OffsetX - box.boxW;
    box.flippedLeft = right + box.boxW > viewportW - ViewportMargin && left >= ViewportMargin;
    box.boxX = std::clamp(box.flippedLeft ? left : right, ViewportMargin,
        std::max(ViewportMargin, viewportW - ViewportMargin - box.boxW));
    box.boxY = std::clamp(cursorY + OffsetY, ViewportMargin,
        std::max(ViewportMargin, viewportH - ViewportMargin - box.boxH));
    box.textX = box.boxX + PadLeft * box.scale;
    box.textY = box.boxY + PadTop * box.scale;
    return box;
}

inline BoxLayout computeTooltipLayout(float cursorX, float cursorY, float rawTextW, float lineHeight,
    std::size_t lineCount, float viewportW, float viewportH) {
    if (!std::isfinite(lineHeight) || lineHeight <= 0.f || !lineCount) return {};
    auto box = computeTooltipLayout(cursorX, cursorY, rawTextW, lineHeight * static_cast<float>(lineCount), viewportW, viewportH);
    box.lineStep = lineHeight * box.scale;
    return box;
}

inline constexpr std::size_t SupportedGunColumns = 16;
inline constexpr float SupportedGunIconSize = 16.f;
inline constexpr float SupportedGunRowPitch = 18.f;
inline constexpr float SupportInset = 2.f;
inline constexpr float SupportBannerHeight = 11.f;

struct AttachmentGridLayout {
    float contentWidth, contentHeight;
    float bannerY, iconsY, lowerTextY;
};

// All offsets are in unscaled GUI units relative to the tooltip content origin.
inline AttachmentGridLayout computeAttachmentGridLayout(float textMaxWidth, float lineHeight,
    std::size_t upperLines, std::size_t lowerLines, std::size_t gunCount) {
    auto const columns = std::min(gunCount, SupportedGunColumns);
    auto const rows = gunCount ? 1 + (gunCount - 1) / SupportedGunColumns : 0;
    float const width = columns ? std::max(textMaxWidth, columns * SupportedGunIconSize + 2.f * SupportInset) : textMaxWidth;
    float const upperHeight = upperLines * lineHeight + (upperLines > 1 ? TitleGap : 0.f);
    float const bannerY = upperHeight + 3.f;
    float const iconsY = bannerY + SupportBannerHeight + 4.f;
    float const lowerTextY = iconsY + (rows ? (rows - 1) * SupportedGunRowPitch + SupportedGunIconSize + ExpandedFooterGap : ExpandedFooterGap);
    return {width, lowerTextY + lowerLines * lineHeight, bannerY, iconsY, lowerTextY};
}

struct RichLineSpec {
    float width = 0.f;
    float gapBefore = 0.f;
    float indentX = 0.f;
};

struct RichIconSpec {
    std::size_t anchorLine = 0;
    float offsetX = 0.f;
    float offsetY = 2.f;
    float size = 16.f;
};

struct RichLayoutMetrics {
    float contentWidth = 0.f;
    float contentHeight = 0.f;
    std::vector<float> lineY;
};

inline RichLayoutMetrics computeRichTooltipMetrics(
    std::span<RichLineSpec const> lines,
    std::span<RichIconSpec const> icons,
    float lineHeight
) {
    RichLayoutMetrics out;
    if (lines.empty() || !std::isfinite(lineHeight) || lineHeight <= 0.f) return out;

    out.lineY.resize(lines.size(), 0.f);
    float y = 0.f;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        auto const& line = lines[i];
        float const gap = (i > 0 && std::isfinite(line.gapBefore) && line.gapBefore > 0.f) ? line.gapBefore : 0.f;
        float const indent = (std::isfinite(line.indentX) && line.indentX > 0.f) ? line.indentX : 0.f;
        float const w = (std::isfinite(line.width) && line.width > 0.f) ? line.width : 0.f;
        y += gap;
        out.lineY[i] = y;
        out.contentWidth = std::max(out.contentWidth, indent + w);
        y += lineHeight;
    }
    out.contentHeight = y;
    for (auto const& icon : icons) {
        if (icon.anchorLine >= out.lineY.size()) continue;
        float const size = (std::isfinite(icon.size) && icon.size > 0.f) ? icon.size : 0.f;
        float const ox = std::isfinite(icon.offsetX) ? icon.offsetX : 0.f;
        float const oy = std::isfinite(icon.offsetY) ? icon.offsetY : 0.f;
        out.contentWidth = std::max(out.contentWidth, ox + size);
        out.contentHeight = std::max(out.contentHeight, out.lineY[icon.anchorLine] + oy + size);
    }
    out.contentWidth = std::max(out.contentWidth, 1.f);
    return out;
}

struct NineSliceQuad {
    float x, y, w, h, u, v, du, dv;
};

struct NineSliceBatch {
    std::array<NineSliceQuad, 9> quads{};
    std::size_t count = 0;
};

inline NineSliceBatch buildNineSliceQuads(float boxX, float boxY, float boxW, float boxH, SliceStyle const& style) {
    NineSliceBatch batch;
    if (!(boxW > 0.f && boxH > 0.f) || !std::isfinite(boxX) || !std::isfinite(boxY)
        || !std::isfinite(boxX + boxW) || !std::isfinite(boxY + boxH) || !style.valid()) return batch;

    auto cuts = [](float origin, float size, float first, float last) -> std::array<float, 4> {
        double const borderSum = static_cast<double>(first) + last;
        if (size < borderSum) {
            float const split = static_cast<float>(size * (first / borderSum));
            return {origin, origin + split, origin + split, origin + size};
        }
        return {origin, origin + first, origin + (size - last), origin + size};
    };
    auto const x = cuts(boxX, boxW, style.w, style.e);
    auto const y = cuts(boxY, boxH, style.n, style.s);

    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            auto const idx = row * 3 + col;
            if (style.excluded & (1u << idx)) continue;
            NineSliceQuad const quad{x[col], y[row], x[col + 1] - x[col], y[row + 1] - y[row],
                style.u[col], style.v[row], style.u[col + 1] - style.u[col], style.v[row + 1] - style.v[row]};
            if (quad.w > 0.f && quad.h > 0.f && quad.du > 0.f && quad.dv > 0.f) batch.quads[batch.count++] = quad;
        }
    }
    return batch;
}

} // namespace tacz::model::tooltip
