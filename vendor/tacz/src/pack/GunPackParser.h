#pragma once

#include <array>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "pack/GunData.h"
#include "pack/GunDisplay.h"
#include "pack/AttachmentData.h"
#include "pack/AttachmentVariantData.h"

// JSON -> data model, mirroring TACZ's Gson setup (CommonAssetsManager.GSON):
// comments allowed, unknown keys ignored, unknown enum names become "unset",
// a field of the wrong type fails the whole file.
namespace tacz::pack {

class ParseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Parses JSON text with // and /* */ comments. Throws ParseError.
nlohmann::json parseJsonText(std::string_view text);

PackMeta      parsePackMeta(nlohmann::json const& json);
GunData       parseGunData(nlohmann::json const& json);
AttachmentMeleeData parseAttachmentMeleeData(nlohmann::json const& json);
GunIndexData  parseGunIndex(nlohmann::json const& json);
AmmoIndexData parseAmmoIndex(nlohmann::json const& json);
AttachmentIndexData parseAttachmentIndex(nlohmann::json const& json);
AttachmentData parseAttachmentData(nlohmann::json const& json);
AttachmentDisplay parseAttachmentDisplay(nlohmann::json const& json);
VariantIndexData parseVariantIndex(nlohmann::json const& json);
SlotAdapterIndexData parseSlotAdapterIndex(nlohmann::json const& json);
struct ItemTransform {
    std::array<float, 3> rotation{0.f, 0.f, 0.f};
    std::array<float, 3> translation{0.f, 0.f, 0.f};
    std::array<float, 3> scale{1.f, 1.f, 1.f};
    bool operator==(ItemTransform const&) const = default;
};

struct BlockDisplay {
    ResourceId                           model;
    ResourceId                           texture;
    std::map<std::string, ItemTransform> transforms;
};

GunDisplay    parseGunDisplay(nlohmann::json const& json);
BlockDisplay  parseBlockDisplay(nlohmann::json const& json);
AdsPreset     parseAdsPreset(nlohmann::json const& json);
std::optional<ShellDisplay> parseAmmoShell(nlohmann::json const& json);

} // namespace tacz::pack
