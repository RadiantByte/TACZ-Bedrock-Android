#pragma once
#include "pack/GunPackLoader.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <type_traits>
namespace tacz::pack {
// SDK IntTag/ByteTag only convert to integral types. Variant -> double silently
// returns 0 for them; read the concrete tag's scalar field instead.
template<class NumericTag> int tooltipTagInteger(NumericTag const& tag) {
    if constexpr (std::is_integral_v<std::remove_cvref_t<decltype(tag.data)>>) return static_cast<int>(tag.data);
    else {
        double n=tag.data;
        if (std::isnan(n)) return 0;
        return static_cast<int>(std::clamp(std::floor(n),double(std::numeric_limits<int>::min()),double(std::numeric_limits<int>::max())));
    }
}
inline constexpr std::string_view AmmoIconMarker="§r§0§r"; // formatting only; reserves no visible glyph
struct TooltipState {
    int ammo=0;
    bool chamber=false;
    std::optional<FireMode> mode;
    unsigned hideFlags=0;
    std::optional<int> dummy;
    std::optional<int> capacity; // effective attachment capacity, excluding chamber
    bool attachmentShift=false; // existing client input path; false for static callers
    std::optional<int> laserColor; // attachment stack's "LaserColor" IntTag; absent = display default
    double damageMultiplier=1.0;
    double armorIgnoreMultiplier=1.0;
    double headShotMultiplier=1.0;
    double weightSpeedMultiplier=0.015;
    std::string refitKey="Z";
};
struct TooltipLine {
    std::string text;
    float       gapBefore = 0.f;
    float       indentX   = 0.f;
    bool operator==(TooltipLine const&) const = default;
};
struct TooltipIconEntry {
    std::string path;
    size_t      anchorLine = 0;
    float       offsetX    = 0.f;
    float       offsetY    = 2.f;
    float       size       = 16.f;
    bool operator==(TooltipIconEntry const&) const = default;
};
struct RichTooltip {
    std::vector<TooltipLine>      lines;
    std::vector<TooltipIconEntry> icons;
    bool empty() const { return lines.empty(); }
    bool operator==(RichTooltip const&) const = default;
};
struct ItemTooltip {
    std::vector<std::string> lines;
    std::optional<std::string> ammoIcon;
    RichTooltip rich{};
    std::string text() const;
};
// Java lays out 16 gun icons per row, with no total cap. Bedrock's text
// adaptation bounds the names to one Java row, then states the omitted count.
inline constexpr size_t AttachmentGunNameLimit=16;
struct AttachmentTooltipVariants {
    std::string collapsed,expanded;
    std::string const& select(bool shift) const { return shift ? expanded : collapsed; }
};
struct SupportedGunIcon {
    ResourceId id;
    std::optional<std::string> icon;
    bool operator==(SupportedGunIcon const&) const = default;
};
struct AttachmentRichTooltip {
    std::vector<std::string> upperLines;
    std::string shiftHint;
    std::optional<std::string> supportBanner;
    std::vector<SupportedGunIcon> supportedGuns;
    std::vector<std::string> lowerLines;

    // Flatten the text sections for native hover content and its cache key.
    std::vector<std::string> textLines(bool shift) const;
    bool operator==(AttachmentRichTooltip const&) const = default;
};
std::vector<std::string> tooltipLines(std::string_view text);
std::optional<std::vector<std::string>> matchTooltipPrefix(std::string_view content, std::string_view cachedKey);
std::string tooltipIdentityMarker(std::string_view id);
std::optional<ResourceId> decodeTooltipIdentityMarker(std::string_view text);
ItemTooltip buildItemTooltip(GunPackRegistry const&,ItemIdentity const&,std::string const& locale,
    TooltipState const& state={},std::string const& customName={});
std::vector<SupportedGunIcon> buildSupportedGunIcons(GunPackRegistry const&,ResourceId const&);
AttachmentRichTooltip buildAttachmentTooltip(GunPackRegistry const&,ResourceId const&,std::string const& locale,
    TooltipState const& state={},std::string const& customName={},std::span<std::string const> lore={},
    bool includeSupportedGuns=true);
std::optional<int> tooltipAmmoIconLine(std::string_view drawn,std::string_view built);
std::vector<int> tooltipAmmoIconLines(std::string_view drawn,std::string_view built);
struct CustomBlockTooltipInput {
    std::optional<int>         pegboardColor;
    std::string_view           ammoStorageJson;
    std::string                customName;
    std::span<std::string const> lore;
    bool                       showAdvancedColorHex = false;
};
struct CustomBlockTooltipResult {
    std::string              text;
    std::vector<std::string> ammoIcons;
    RichTooltip              rich{};
};
std::optional<std::string_view> customBlockTitlePrefix(std::string_view blockTypeName);
std::optional<std::string_view> customBlockNameKey(std::string_view blockTypeName);
std::optional<CustomBlockTooltipResult> buildCustomBlockTooltip(
    GunPackRegistry const&         packs,
    std::string_view               blockTypeName,
    std::string const&             locale,
    CustomBlockTooltipInput const& input
);
std::optional<std::string> buildCustomBlockTooltipText(
    GunPackRegistry const&         packs,
    std::string_view               blockTypeName,
    std::string const&             locale,
    CustomBlockTooltipInput const& input
);
RichTooltip buildPackBlockRichTooltip(
    GunPackRegistry const&       packs,
    ResourceId const&            blockId,
    std::string const&           locale,
    std::string const&           customName = {},
    std::span<std::string const> lore       = {}
);
std::string packBlockTooltipText(RichTooltip const& rich);
struct AmmoBoxTooltipInput {
    int                          level                = 0;
    bool                         creative             = false;
    bool                         allTypeCreative      = false;
    std::optional<ResourceId>    ammoId;
    int                          ammoCount            = 0;
    std::optional<int>           color;
    std::string                  customName;
    std::span<std::string const> lore;
    bool                         showAdvancedColorHex = false;
};
struct AmmoBoxTooltipResult {
    std::string                text;
    std::optional<std::string> ammoIcon;
    RichTooltip                rich{};
};
AmmoBoxTooltipResult buildAmmoBoxTooltip(
    GunPackRegistry const&     packs,
    std::string const&         locale,
    AmmoBoxTooltipInput const& input
);
std::string buildAmmoBoxTooltipText(
    GunPackRegistry const&     packs,
    std::string const&         locale,
    AmmoBoxTooltipInput const& input
);
}
