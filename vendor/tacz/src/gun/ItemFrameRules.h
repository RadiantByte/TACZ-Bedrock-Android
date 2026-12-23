#pragma once

#include <string_view>

namespace tacz::gun {

constexpr bool isItemFrameBlockName(std::string_view name) {
    return name == "minecraft:frame" || name == "frame"
        || name == "minecraft:glow_frame" || name == "glow_frame";
}

} // namespace tacz::gun
