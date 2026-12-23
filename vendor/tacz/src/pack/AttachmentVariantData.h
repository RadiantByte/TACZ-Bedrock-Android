#pragma once

#include <optional>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "pack/ResourceId.h"

// Java AttachmentVariantIndexPOJO / SlotAdapterIndexPOJO. The data files (VariantData,
// SlotAdapterData) are empty classes in TACZ 1.2.0; their JSON is kept raw like attachment data.
namespace tacz::pack {

struct VariantIndexData {
    std::string name;
    std::optional<std::string> tooltip;
    std::optional<ResourceId> data, display;
    std::vector<ResourceId> targets, targetTags;
    int sort = 0;
    nlohmann::json raw;
};

struct SlotAdapterIndexData {
    std::string name;
    std::optional<std::string> tooltip;
    std::optional<ResourceId> data, display;
    std::string slot; // as written; the loader maps it to the AttachmentType constant
    std::vector<std::string> allowedAttachments; // "#tag" entries and ids; null entries are dropped
    int sort = 0;
    nlohmann::json raw;
};

struct VariantEntry {
    ResourceId id;
    VariantIndexData index;
    nlohmann::json data;
    std::string packName;
};

struct SlotAdapterEntry {
    ResourceId id;
    SlotAdapterIndexData index;
    std::string slot; // AttachmentType constant (SCOPE ... EXTENDED_MAG)
    nlohmann::json data;
    std::string packName;
};

} // namespace tacz::pack
