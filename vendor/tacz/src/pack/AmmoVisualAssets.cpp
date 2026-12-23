#include "pack/AmmoVisualAssets.h"
#include "pack/GunPackParser.h"
#include "model/ShellEjection.h"
#include "pack/HoleAssets.h"

namespace tacz::pack {
std::vector<model::Vertex> tracerVertices() {
    auto vertices=model::boxVertices({-8,-8,-8},{16,16,16},{0,0},{64,64});
    constexpr glm::vec2 uv[4]={{0,0},{1,0},{1,1},{0,1}};
    for (size_t i=0;i<vertices.size();++i) vertices[i].uv=uv[i%4];
    return vertices;
}
glm::vec3 ammoTracerColour(GunPackRegistry const& packs,model::ammo::Message const& m) {
    model::hole::Message hole; hole.gun=m.gun; hole.display=m.display; hole.ammo=m.ammo;
    return holeTracer(packs,hole);
}
AmmoVisualAssets ammoVisualAssets(GunPackRegistry const& packs,model::ammo::Message const& m) {
    AmmoVisualAssets result;
    GunDisplay const* gunDisplay=nullptr;
    if (auto id=ResourceId::parse(m.display)) gunDisplay=packs.gunDisplay(*id);
    if (!gunDisplay) if (auto id=ResourceId::parse(m.gun)) if (auto* gun=packs.gun(*id))
        if (gun->index.display) gunDisplay=packs.gunDisplay(*gun->index.display);
    // Java resolves the gun display before BOTH model and particle selection.
    if (!gunDisplay) return result;
    result.gunResolved=true;
    bool gunParticle=false;
    if (auto ammoObj=gunDisplay->raw.find("ammo"); ammoObj!=gunDisplay->raw.end() && ammoObj->is_object()) {
        auto g=ammoObj->find("particle");
        gunParticle=g!=ammoObj->end() && !g->is_null();
        if (gunParticle) { result.particleDeclared=true; result.particle=model::ammo::particleConfig(*g); }
    }
    nlohmann::json ammo;
    if (auto id=ResourceId::parse(m.ammo)) if (auto* entry=packs.ammo(*id)) if (entry->index.display) {
        auto text=packs.readFile(assetPath(*entry->index.display,"display/ammo",".json"),ResourceLookup::Listed);
        if (text) try { ammo=parseJsonText(*text); } catch (...) { /* invalid ammo cannot suppress a gun particle */ }
    }
    if (auto it=ammo.find("entity"); it!=ammo.end() && it->is_object()) {
        result.entityDeclared=true;
        if (auto v=it->find("model"); v!=it->end() && v->is_string()) result.model=ResourceId::parse(v->get<std::string>());
        if (auto v=it->find("texture"); v!=it->end() && v->is_string()) result.texture=ResourceId::parse(v->get<std::string>());
    }
    // A selected but unsupported gun particle NEVER falls back to ammo.
    auto a=ammo.find("particle");
    auto selected=!gunParticle && a!=ammo.end() && !a->is_null() ? &*a : nullptr;
    if (selected) { result.particleDeclared=true; result.particle=model::ammo::particleConfig(*selected); }
    return result;
}
LoadedAmmoModel loadAmmoModel(GunPackRegistry const& packs,AmmoVisualAssets const& assets) {
    if (!assets.model || !assets.texture) throw model::ModelError("entity requires model and texture");
    auto text=packs.readFile(assetPath(*assets.model,"geo_models",".json"),ResourceLookup::Direct);
    auto png=packs.readFile(assetPath(*assets.texture,"textures",".png"),ResourceLookup::Direct);
    if (!text || !png) throw model::ModelError("ammo model/texture missing");
    auto geo=model::shell::parseModel(parseJsonText(*text)); // shared Java ammo legacy/new normalization
    auto vertices=model::bake(geo,[](auto const&,auto const*) { return model::Visit::Draw; });
    auto ground=model::positioningInverse(geo,geo.path(geo.find("ground")));
    for (auto& v:vertices) {
        v.pos=glm::vec3(ground*glm::vec4(v.pos,1));
        v.normal=glm::normalize(glm::mat3(ground)*v.normal);
    }
    if (vertices.empty()) throw model::ModelError("ammo geometry has no faces");
    return {std::move(vertices),std::move(*png)};
}
} // namespace tacz::pack
