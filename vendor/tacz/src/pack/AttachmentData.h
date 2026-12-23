#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "pack/MeleeData.h"
#include "pack/ResourceId.h"
#include "pack/SoundData.h"
#include "pack/TextShowData.h"

namespace tacz::pack {
struct AttachmentIndexData {
    std::string name, tooltip, type;
    std::optional<ResourceId> data, display;
    int sort = 0;
    bool hidden = false, builtinAttachment = false;
    // Java AttachmentItem fixes the stack limit independently of its index.
    static constexpr int stackSize = 1;
    nlohmann::json raw;
};
struct AttachmentData {
    float weight = 0;
    int extendedMagLevel = 0;
    std::optional<float> flashHider, smokeHider, smokeSpeedScale, smokeCountScale, smokeSpreadAngle, smokeSpread;
    nlohmann::json smokeDirection, smokeDirections;
    std::optional<AttachmentMeleeData> melee;
    // Preserve the entire source, including custom modifier IDs and function strings.
    // No modifier evaluation or script compilation happens in this release.
    nlohmann::json raw, modifier;
};
struct AttachmentDisplay {
    std::optional<ResourceId> slot, model, texture;
    std::optional<std::vector<float>> zoom, viewsFov;
    std::optional<std::vector<int>> views;
    bool scope = false, sight = false, showMuzzle = false, showMount = true;
    float fov = 70, idleScopeHeightAdjust = 0, muzzleFlashOffset = 0;
    // Shared Java AttachmentDisplay: variant "mode" (replace/overlay), slot adapter "mount_offset" and gun "adapter" node name.
    std::string variantMode = "replace";
    std::optional<std::array<float, 3>> mountOffset;
    std::optional<std::string> adapter;
    // "install", "uninstall" -> sound id; the file is tacz_sounds/<path>.ogg. soundData only holds object entries.
    std::map<std::string, ResourceId> sounds;
    std::map<std::string, SoundData> soundData;
    std::map<std::string, TextShowConfig> textShows;
    nlohmann::json raw;
};
} // namespace tacz::pack
