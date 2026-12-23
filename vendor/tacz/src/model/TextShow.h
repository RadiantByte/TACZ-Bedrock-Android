#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "model/GeoModel.h"
#include "pack/GunPackLoader.h"
#include "pack/TextShowData.h"

namespace tacz::model::textshow {

inline constexpr float ModelTextScale = 2.0f / 300.0f;
inline constexpr float FallbackPredictionHalfHeight = 80.0f;
inline constexpr int FontLineHeight = 9;
inline constexpr int FontAtlasCols = 16;
inline constexpr int FontAtlasRows = 6;
inline constexpr int FontCellSize = 16;
inline constexpr int FontGlyphRows = 12;
inline constexpr int FontGlyphRowOffset = 2; // rows 2..13 of 16x16 cell; cap height at rows 4..13 (5 GUI px)
inline constexpr float FontTexelToGuiPx = 0.5f;
inline constexpr int FontAtlasWidth = FontAtlasCols * FontCellSize;
inline constexpr int FontAtlasHeight = FontAtlasRows * FontCellSize;

struct TextShowContext {
    int ammoCount = 0;
    std::string playerName;
    std::string rangefinderText = "---";
};

// Matches RangefinderManager.setDistanceText: round(distance) zero-padded to digit count of round(maxDistance).
std::string formatRangefinderDistance(double distance, float maxDistance);

// Matches RangefinderManager.calculateDrop (signed drop: negative when gravity pulls downward).
double calculateBallisticDrop(double distance, double lookY, float speedPerTick, float gravity, float friction);

// Matches RangefinderManager.updateImpactPrediction: tan(atan2(-drop, max(d, 0.001))) / tan(fov / 2).
std::optional<float> computeImpactProjectionY(double distance, double drop, float fovDegrees);

// Localizes textKey via packs and expands %ammo_count%, %player_name%, %rangefinder%.
std::string resolveTextShowString(
    pack::GunPackRegistry const& packs,
    std::string const& textKey,
    std::string const& locale,
    TextShowContext const& ctx
);

// Builds a procedural 256x96 RGBA bitmap atlas of printable ASCII glyphs (0x20..0x7E) in 16x16 cells
// matching Minecraft Unicode glyph_00.png half-width thin-stroke metrics (0.5 GUI px per texel).
std::vector<uint8_t> buildFontAtlasRgba();

// Glyph advance width in Minecraft GUI pixels (including 1.0 GUI px inter-glyph gap), ignoring §x codes.
float glyphAdvance(char c);
float measureTextWidth(std::string_view text);

// Emits shadow (if enabled) then foreground glyph quads in bone-local block coordinates
// matching Java TextShowRender (rotateZ(180) + scale(2/300*s, -2/300*s, -2/300)).
// Supports §0..§f color codes and §r reset to config.color.
struct GlyphVertex {
    Vertex vertex;
    glm::vec4 color{1.0f};
};
std::vector<GlyphVertex> buildTextShowVertices(std::string_view text, pack::TextShowConfig const& config);

// Builds the 4 hollow-square border quads for XM157 ballistic drop prediction in bone-local block coords.
std::vector<Vertex> buildImpactPredictionQuads(float yOffsetPixels, float boxScale);

} // namespace tacz::model::textshow
