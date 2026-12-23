#pragma once
#include "pack/GunPackLoader.h"

namespace tacz::pack {
struct MuzzleAssets { ResourceId textureId; std::string png; };
MuzzleAssets loadMuzzleAssets(GunPackRegistry const&,ResourceId const& gun);
}
