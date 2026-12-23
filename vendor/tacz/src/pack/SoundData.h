#pragma once

#include <algorithm>
#include <optional>

// One entry of a display's "sounds" map (TACZ client/resource/pojo/display/SoundData): volume and pitch
// overrides with optional random spread. The sound id itself is kept next to it in the display.
namespace tacz::pack {

struct SoundData {
    std::optional<float> volume, pitch;
    float volumeRandomRange = 0, pitchRandomRange = 0;
    // Unit samples in [0,1); caller supplies independent uniform draws.
    float resolveVolume(float fallback, float unit) const {
        return std::max(0.f, volume.value_or(fallback) + (unit * 2 - 1) * volumeRandomRange);
    }
    float resolvePitch(float fallback, float unit) const {
        return std::max(.0001f, pitch.value_or(fallback) + (unit * 2 - 1) * pitchRandomRange);
    }
};

} // namespace tacz::pack
