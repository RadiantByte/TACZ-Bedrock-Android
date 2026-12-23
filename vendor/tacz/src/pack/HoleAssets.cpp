#include "pack/HoleAssets.h"
#include "pack/GunPackParser.h"

namespace tacz::pack {
namespace {
GunDisplay const* resolveGunDisplay(GunPackRegistry const& packs,model::hole::Message const& m) {
    auto gunId=ResourceId::parse(m.gun),displayId=ResourceId::parse(m.display);
    GunDisplay const* display=nullptr;
    // Java's default-display sentinel is API semantics, not a pack special case.
    if (displayId && m.display!="tacz:default") display=packs.gunDisplay(*displayId);
    if (!display && gunId) if (auto gun=packs.gun(*gunId);gun && gun->index.display)
        display=packs.gunDisplay(*gun->index.display);
    return display;
}
std::optional<nlohmann::json> loadAmmoDisplay(GunPackRegistry const& packs,model::hole::Message const& m) {
    if (auto id=ResourceId::parse(m.ammo)) if (auto entry=packs.ammo(*id);entry && entry->index.display) {
        if (auto text=packs.readFile(assetPath(*entry->index.display,"display/ammo",".json"),ResourceLookup::Listed))
            try { return parseJsonText(*text); } catch (...) { return {}; }
    }
    return {};
}
} // namespace
glm::vec3 holeTracer(GunPackRegistry const& packs,model::hole::Message const& m) {
    auto* display=resolveGunDisplay(packs,m);
    auto parse=[](nlohmann::json const& j)->std::optional<glm::vec3> {
        if (!j.is_object()) return {};
        auto it=j.find("tracer_color");
        if (it==j.end() || !it->is_string()) return {};
        auto s=it->get<std::string>();
        if (s.find_first_not_of(" \t\r\n")==std::string::npos) return {};
        return model::hole::colour(s);
    };
    if (display) {
        auto ammo=display->raw.find("ammo");
        if (ammo!=display->raw.end() && ammo->is_object()) if (auto c=parse(*ammo)) return *c;
    }
    if (auto ammo=loadAmmoDisplay(packs,m)) if (auto c=parse(*ammo)) return *c;
    return glm::vec3(1);
}
bool holeEnabled(GunPackRegistry const& packs,model::hole::Message const& m) {
    auto parse=[](nlohmann::json const& j)->std::optional<bool> {
        if (!j.is_object()) return {};
        auto it=j.find("enable_bullet_hole");
        if (it==j.end() || !it->is_boolean()) return {};
        return it->get<bool>();
    };
    if (auto* display=resolveGunDisplay(packs,m)) {
        auto ammo=display->raw.find("ammo");
        if (ammo!=display->raw.end() && ammo->is_object()) if (auto enabled=parse(*ammo)) return *enabled;
    }
    if (auto ammo=loadAmmoDisplay(packs,m)) if (auto enabled=parse(*ammo)) return *enabled;
    return true;
}
std::optional<int> holeBlockParticleCount(GunPackRegistry const& packs,model::hole::Message const& m) {
    if (auto ammo=loadAmmoDisplay(packs,m); ammo && ammo->is_object()) {
        auto it=ammo->find("hit_block_particle_count");
        if (it!=ammo->end() && !it->is_null() && it->is_number()) {
            double const v=it->get<double>();
            if (std::isfinite(v)) return std::max(0,static_cast<int>(v));
        }
    }
    return {};
}
std::optional<std::vector<model::hitparticle::HitSurfaceParticle>>
holeSurfaceParticles(GunPackRegistry const& packs,model::hole::Message const& m) {
    if (auto* display=resolveGunDisplay(packs,m)) {
        auto ammo=display->raw.find("ammo");
        if (ammo!=display->raw.end() && ammo->is_object()) {
            auto it=ammo->find("hit_surface_particles");
            if (it!=ammo->end() && !it->is_null() && it->is_array()) {
                return model::hitparticle::parseList(*it);
            }
        }
    }
    if (auto ammo=loadAmmoDisplay(packs,m); ammo && ammo->is_object()) {
        auto it=ammo->find("hit_surface_particles");
        if (it!=ammo->end() && !it->is_null() && it->is_array()) {
            return model::hitparticle::parseList(*it);
        }
    }
    return {};
}
}
