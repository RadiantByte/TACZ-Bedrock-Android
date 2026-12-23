#pragma once
#include "pack/GunPackLoader.h"
#include "model/AmmoVisual.h"
#include "model/GeoModel.h"

namespace tacz::pack {
struct AmmoVisualAssets {
    bool gunResolved=false,entityDeclared=false,particleDeclared=false;
    std::optional<ResourceId> model,texture;
    std::optional<model::ammo::ParticleConfig> particle;
};
AmmoVisualAssets ammoVisualAssets(GunPackRegistry const&,model::ammo::Message const&);
glm::vec3 ammoTracerColour(GunPackRegistry const&,model::ammo::Message const&);
struct LoadedAmmoModel {
    std::vector<model::Vertex> vertices;
    std::string png;
};
// Six unit box quads and a non-degenerate UV basis for native tangent generation.
std::vector<model::Vertex> tracerVertices();
LoadedAmmoModel loadAmmoModel(GunPackRegistry const&,AmmoVisualAssets const&);
} // namespace tacz::pack
