#pragma once
#include "pack/GunPackLoader.h"
#include "model/GeoModel.h"

namespace tacz::pack {
struct ShellAssets {
    ResourceId modelId,textureId;
    model::GeoModel model;
    std::string png;
};
// Uses the same Listed display / Direct model+texture precedence as Java.
// Missing/invalid files report an error to the caller, never a substitute asset.
ShellAssets loadShellAssets(GunPackRegistry const&,ResourceId const& gun);
}
