#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "model/GeoModel.h"

namespace tacz::model::ammo {
inline constexpr uint64_t GlobalMaximum=10000;
inline constexpr char JavaTracerMaterial[]="charged_creeper";
inline constexpr std::array<float, 4> JavaTracerUvAnim{15.f, 15.f, 1.f, 1.f};
inline std::vector<Vertex> buildJavaTracerVertices() {
    // basic_bullet.json, with the common 8-pixel Y center removed for the tracer pose.
    // Preserve the negative outer dimensions so its winding faces inward.
    auto halo = boxVertices({8, 8, 8}, {-16, -16, -16}, {0, 0}, {16, 16});
    auto core = boxVertices({-7, -7, -7}, {14, 14, 14}, {0, 0}, {16, 16});
    constexpr std::array<glm::vec2, 4> quadUV{{{0.5f, 0}, {0, 0}, {0, 0.5f}, {0.5f, 0.5f}}};
    for (size_t i = 0; i < halo.size(); ++i) {
        auto uv = quadUV[i % quadUV.size()];
        if (halo[i].normal.y != 0.f) uv = glm::vec2(0.5f) - uv;
        halo[i].uv = uv;
        core[i].uv = uv + glm::vec2(0.5f, 0);
        halo[i].normal = glm::vec3{0.f, 1.f, 0.f};
        core[i].normal = glm::vec3{0.f, 1.f, 0.f};
    }
    halo.insert(halo.end(), core.begin(), core.end());
    return halo;
}
inline uint16_t tracerSortKey(glm::vec3 camLocal) {
    if (!std::isfinite(camLocal.x) || !std::isfinite(camLocal.y) || !std::isfinite(camLocal.z)) return 0;
    auto base = buildJavaTracerVertices();
    uint16_t frontMask = 0;
    for (size_t q = 0; q < 12; ++q) {
        size_t i = q * 4;
        glm::vec3 center = 0.25f * (base[i].pos + base[i + 1].pos + base[i + 2].pos + base[i + 3].pos);
        // Centered box quad center points along the true outward normal (even when halo has negative size).
        if (glm::dot(center, camLocal) > glm::dot(center, center)) {
            frontMask = static_cast<uint16_t>(frontMask | (1u << q));
        }
    }
    return frontMask;
}
inline std::vector<Vertex> buildJavaTracerVertices(uint16_t frontMask) {
    auto base = buildJavaTracerVertices();
    std::vector<Vertex> sorted;
    sorted.reserve(base.size());
    auto append = [&](size_t beginQuad, size_t endQuad, bool wantFront) {
        for (size_t q = beginQuad; q < endQuad; ++q) {
            bool isFront = (frontMask & (1u << q)) != 0;
            if (isFront != wantFront) continue;
            auto it = base.begin() + static_cast<std::ptrdiff_t>(q * 4);
            sorted.insert(sorted.end(), it, it + 4);
        }
    };
    // Back-to-front across the two nested convex boxes so additive depth-writing passes all 4 layers.
    append(0, 6, false);
    append(6, 12, false);
    append(6, 12, true);
    append(0, 6, true);
    return sorted;
}
inline std::vector<Vertex> buildTransformedTracerVertices(uint16_t frontMask, glm::mat4 const& relModel) {
    auto verts = buildJavaTracerVertices(frontMask);
    for (auto& v : verts) {
        v.pos = glm::vec3(relModel * glm::vec4(v.pos, 1.0f));
    }
    return verts;
}
inline void tintTracerRgba(std::span<uint8_t> rgba, glm::vec3 colour) {
    float cr = std::clamp(colour.r, 0.f, 1.f);
    float cg = std::clamp(colour.g, 0.f, 1.f);
    float cb = std::clamp(colour.b, 0.f, 1.f);
    for (size_t i = 0; i + 4 <= rgba.size(); i += 4) {
        rgba[i]     = static_cast<uint8_t>(std::clamp<long>(std::lround(rgba[i]     * cr), 0, 255));
        rgba[i + 1] = static_cast<uint8_t>(std::clamp<long>(std::lround(rgba[i + 1] * cg), 0, 255));
        rgba[i + 2] = static_cast<uint8_t>(std::clamp<long>(std::lround(rgba[i + 2] * cb), 0, 255));
    }
}

inline glm::vec2 lightUV(int sky) {
    // SingleBlock UV1 is a packed word, not ordinary light-texture coordinates.
    return {0.f,float((15<<4)|std::clamp(sky,0,15))/65535.f};
}
inline glm::dvec3 lightProbe(glm::dvec3 position) {
    // Java Entity eye height is dimensions.height*.85; kinetic bullet height1/16.
    position.y+=double(.0625f*.85f); return position;
}
struct ParticleConfig {
    std::string name;
    int count=1, lifetime=20;
    glm::dvec3 delta{0};
    double speed=0;
};
inline std::optional<ParticleConfig> particleConfig(nlohmann::json const& j) {
    try {
    if (!j.is_object()) return {};
    ParticleConfig p;
    p.name=j.value("name",std::string{}); p.count=j.value("count",1);
    p.lifetime=j.value("life_time",20); p.speed=j.value("speed",0.);
    if (auto it=j.find("delta"); it!=j.end()) {
        if (!it->is_array() || it->size()!=3) return {};
        for (int i=0;i<3;++i) p.delta[i]=(*it)[i].get<double>();
    }
    if (p.name.empty() || p.count<0 || p.lifetime<0 || !std::isfinite(p.speed)) return {};
    for (int i=0;i<3;++i) if (!std::isfinite(p.delta[i])) return {};
    return p;
    } catch (...) { return {}; }
}
inline std::string_view normalizeJavaParticleName(std::string_view name) {
    if (name.starts_with("minecraft:")) name.remove_prefix(10);
    return name;
}
inline std::string_view bedrockParticle(std::string_view name) {
    name = normalizeJavaParticleName(name);
    if (name=="smoke" || name=="large_smoke") return "minecraft:basic_smoke_particle";
    if (name=="mycelium") return "minecraft:mycelium_dust_particle";
    if (name=="campfire_signal_smoke") return "minecraft:campfire_tall_smoke_particle";
    if (name=="campfire_cosy_smoke") return "minecraft:campfire_smoke_particle";
    if (name=="end_rod") return "minecraft:endrod";
    if (name=="crit") return "minecraft:basic_crit_particle";
    if (name=="flame") return "minecraft:basic_flame_particle";
    if (name=="lava") return "minecraft:lava_particle";
    if (name=="cloud" || name=="poof") return "minecraft:explosion_manual";
    if (name=="portal") return "minecraft:basic_portal_particle";
    if (name=="dragon_breath") return "minecraft:dragon_breath_trail";
    return {};
}
struct Candidate { glm::dvec3 position{}, velocity{}; };
// The zero-count branch deliberately ignores the owner, exactly as Java does.
inline Candidate zeroCandidate(ParticleConfig const& p,glm::dvec3 position) {
    return {position,p.speed*p.delta};
}
inline Candidate randomCandidate(ParticleConfig const& p,glm::dvec3 position,glm::dvec3 movement,
    double fraction,glm::dvec3 gaussianPosition,glm::dvec3 gaussianVelocity) {
    return {position+fraction*movement+gaussianPosition*p.delta,gaussianVelocity*p.speed};
}
inline bool outsideOwner(Candidate const& c,std::optional<glm::dvec3> owner) {
    return !owner || glm::dot(c.position-*owner,c.position-*owner)>9.;
}
inline uint64_t bulletBudget(ParticleConfig const& p) {
    // Inputs are non-negative int32; multiplication is widened before evaluating.
    return uint64_t(std::max(1,p.count))*uint64_t(std::max(1,p.lifetime));
}
// Read-only diagnostic mirror of Windows Level::addParticle's distance gate.
// This does not select visibility or bypass the native call.
inline float particleRadius(int viewDistanceChunks,float particleViewDistance) {
    return 32.f+(std::clamp(8.f*float(viewDistanceChunks),40.f,64.f)-32.f)*particleViewDistance;
}
struct EmissionCounts {
    unsigned candidates=0,owner=0,appended=0,reservation=0,distance=0,upstream=0,initializer=0,initializerFull=0;
    void rejected(bool entered,bool outside) {
        if (entered) ++initializer;
        else if (outside) ++distance;
        else ++upstream;
    }
    unsigned rejected() const { return reservation+distance+upstream+initializer; }
    unsigned accounted() const { return owner+appended+rejected(); }
};
inline double smoothRotation(double previous,double target) {
    while (target-previous < -180.) previous-=360.;
    while (target-previous >=180.) previous+=360.;
    return previous+.2*(target-previous);
}
struct Rotation {
    double yaw=0,pitch=0,previousYaw=0,previousPitch=0;
    void launch(glm::dvec3 v) {
        yaw=previousYaw=glm::degrees(std::atan2(v.x,v.z));
        pitch=previousPitch=glm::degrees(std::atan2(v.y,std::hypot(v.x,v.z)));
    }
    void tick(glm::dvec3 v) {
        previousYaw=yaw; previousPitch=pitch;
        auto y=glm::degrees(std::atan2(v.x,v.z));
        auto p=glm::degrees(std::atan2(v.y,std::hypot(v.x,v.z)));
        if (previousYaw==0 && previousPitch==0) {
            previousYaw=y; previousPitch=p; yaw=y; pitch=p;
        }
        yaw=smoothRotation(previousYaw,y); pitch=smoothRotation(previousPitch,p);
        // Entity.lerpRotation also wraps the old endpoint before frame lerp.
        while (yaw-previousYaw < -180.) previousYaw-=360.;
        while (yaw-previousYaw >=180.) previousYaw+=360.;
        while (pitch-previousPitch < -180.) previousPitch-=360.;
        while (pitch-previousPitch >=180.) previousPitch+=360.;
    }
};
inline glm::mat4 pose(Rotation const& r,float alpha) {
    auto yaw=float(r.previousYaw+(r.yaw-r.previousYaw)*alpha);
    auto pitch=float(r.previousPitch+(r.pitch-r.previousPitch)*alpha);
    auto m=glm::rotate(glm::mat4(1),glm::radians(yaw-180.f),glm::vec3(0,1,0));
    m=glm::rotate(m,glm::radians(pitch),glm::vec3(1,0,0));
    m=glm::translate(m,glm::vec3(0,1.5f,0));
    return glm::scale(m,glm::vec3(-1,-1,1));
}
struct TerminalSegment {
    glm::dvec3 from{}, to{};
    bool active = false;
};
inline TerminalSegment makeTerminalSegment(bool hasSimPos, glm::dvec3 simPos, glm::dvec3 tracerEnd, glm::dvec3 velocity) {
    glm::dvec3 from = hasSimPos ? simPos : (tracerEnd - velocity);
    if (!std::isfinite(from.x) || !std::isfinite(from.y) || !std::isfinite(from.z) ||
        !std::isfinite(tracerEnd.x) || !std::isfinite(tracerEnd.y) || !std::isfinite(tracerEnd.z)) {
        return {};
    }
    double len = glm::length(tracerEnd - from);
    if (!std::isfinite(len) || len < 1e-4) return {};
    return {from, tracerEnd, true};
}
inline glm::dvec3 interpolateTerminal(glm::dvec3 from, glm::dvec3 to, float alpha) {
    return glm::mix(from, to, double(alpha));
}
inline glm::vec2 interpolateActorRotation(glm::vec2 prev, glm::vec2 cur, float alpha) {
    float t = std::clamp(alpha, 0.f, 1.f);
    return {std::lerp(prev.x, cur.x, t), prev.y + std::remainder(cur.y - prev.y, 360.f) * t};
}
// Companion protocol: the tested 91-byte bullet-drive v1 is never reinterpreted.
struct Message {
    uint64_t serial=0,runtime=0;
    int64_t unique=0,owner=0;
    int dimension=0,age=0,life=0;
    bool removed=false,tracer=false;
    std::string ammo,gun,display;
    glm::dvec3 velocity{};
    float tracerSize=1;
    std::optional<glm::dvec3> tracerEnd;
};
inline std::string encode(Message const& m) {
    nlohmann::json j={{"v",1},{"serial",m.serial},{"runtime",m.runtime},{"unique",m.unique},
        {"owner",m.owner},{"dimension",m.dimension},{"age",m.age},{"life",m.life},
        {"removed",m.removed},{"tracer",m.tracer},{"ammo",m.ammo},{"gun",m.gun},{"display",m.display},
        {"velocity",{m.velocity.x,m.velocity.y,m.velocity.z}}};
    if (m.tracerSize!=1) j["tracer_size"]=m.tracerSize;
    if (m.tracerEnd) j["tracer_end"]={m.tracerEnd->x,m.tracerEnd->y,m.tracerEnd->z};
    return j.dump();
}
inline std::optional<Message> decode(std::string_view bytes) {
    // IDs and numeric records only; no pack data or geometry travels over the wire.
    if (bytes.size()>16384) return {};
    try {
        auto j=nlohmann::json::parse(bytes);
        if (j.at("v")!=1) return {};
        Message m;
        m.serial=j.at("serial"); m.runtime=j.at("runtime"); m.unique=j.at("unique");
        m.owner=j.at("owner"); m.dimension=j.at("dimension"); m.age=j.at("age"); m.life=j.at("life");
        m.removed=j.at("removed"); m.ammo=j.at("ammo"); m.gun=j.at("gun"); m.display=j.at("display");
        m.tracer=j.value("tracer",false);
        if (auto size=j.find("tracer_size");size!=j.end()) {
            if (!size->is_number()) return {};
            m.tracerSize=size->get<float>();
            if (!std::isfinite(m.tracerSize)) return {};
        }
        auto const& v=j.at("velocity"); if (!v.is_array() || v.size()!=3) return {};
        for (int i=0;i<3;++i) { m.velocity[i]=v[i].get<double>(); if (!std::isfinite(m.velocity[i])) return {}; }
        if (auto end=j.find("tracer_end");end!=j.end()) {
            if (!m.removed || !end->is_array() || end->size()!=3) return {};
            glm::dvec3 position;
            for (int i=0;i<3;++i) {
                position[i]=(*end)[i].get<double>();
                if (!std::isfinite(position[i])) return {};
            }
            m.tracerEnd=position;
        }
        if (!m.serial || !m.runtime || m.age<0 || m.life<1) return {};
        return m;
    } catch (...) { return {}; }
}
// Reservation accounting never retains native particle/emitter pointers. Holding
// through one extra native tick is conservative when the two tick phases differ.
class Reservations {
    struct Entry { uint64_t serial,until; };
    std::deque<Entry> entries;
public:
    void clear() { entries.clear(); }
    void retire(uint64_t tick) {
        std::erase_if(entries,[=](Entry const& e) { return e.until<=tick; });
    }
    bool available(uint64_t serial,uint64_t limit) const {
        if (entries.size()>=GlobalMaximum) return false;
        return uint64_t(std::count_if(entries.begin(),entries.end(),[=](Entry const& e) { return e.serial==serial; }))<limit;
    }
    void added(uint64_t serial,uint64_t tick,int lifetime) {
        entries.push_back({serial,tick+uint64_t(std::max(1,lifetime))+1});
    }
    size_t size() const { return entries.size(); }
};
} // namespace tacz::model::ammo
