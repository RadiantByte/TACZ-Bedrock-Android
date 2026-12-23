#include "pack/MuzzleAssets.h"
#include "pack/GunPackParser.h"

namespace tacz::pack {
MuzzleAssets loadMuzzleAssets(GunPackRegistry const& packs,ResourceId const& gunId) {
    auto gun=packs.gun(gunId);
    auto display=gun && gun->index.display ? packs.gunDisplay(*gun->index.display) : nullptr;
    if (!display || !display->muzzleFlash || !display->muzzleFlash->texture) throw ParseError("muzzle flash texture not declared");
    auto id=*display->muzzleFlash->texture;
    auto png=packs.readFile(assetPath(id,"textures",".png"),ResourceLookup::Direct);
    if (!png) throw ParseError("muzzle flash texture file missing");
    return {id,std::move(*png)};
}
}
