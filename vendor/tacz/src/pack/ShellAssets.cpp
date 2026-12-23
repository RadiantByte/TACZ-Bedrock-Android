#include "pack/ShellAssets.h"
#include "pack/GunPackParser.h"
#include "model/ShellEjection.h"

namespace tacz::pack {
ShellAssets loadShellAssets(GunPackRegistry const& packs,ResourceId const& gunId) {
    auto entry=packs.gun(gunId);
    auto shell=entry && entry->data.ammoId ? packs.ammoShell(*entry->data.ammoId) : nullptr;
    if (!shell || !shell->model || !shell->texture) throw ParseError("ammo shell model/texture not declared");
    auto text=packs.readFile(assetPath(*shell->model,"geo_models",".json"),ResourceLookup::Direct);
    auto png=packs.readFile(assetPath(*shell->texture,"textures",".png"),ResourceLookup::Direct);
    if (!text || !png) throw ParseError("ammo shell model/texture file missing");
    return {*shell->model,*shell->texture,model::shell::parseModel(parseJsonText(*text)),std::move(*png)};
}
}
