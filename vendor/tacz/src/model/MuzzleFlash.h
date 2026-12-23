#pragma once

#include <cmath>
#include <optional>
#include "model/ShellEjection.h"
#include "gun/TracerCounter.h"

namespace tacz::model::muzzle {
using Scope=shell::Scope; // same world/selection/dimension/resource invalidation as casings
inline constexpr int64_t DurationMs=50;
struct Request {
    uint64_t serial=0;
    int64_t at=0;
    float rotation=0; // one U[0,360) sample per presented round
    bool diagnostic=false;
};
inline bool visible(Request const& shot,int64_t now) {
    return now-shot.at<=DurationMs; // Java: renders AT 50 ms, gone at 51 ms
}
inline float scale(float configured,double ageMs) {
    float full=.5f*configured;
    return ageMs<25. ? full*static_cast<float>(ageMs/25.) : full;
}
// Stage 7 seam: caller supplies the installed muzzle's resolved flash scale.
// Do not infer suppression from gun IDs, sound names or animation clips.
inline bool suppressedByAttachment(float scale=1.f) { return scale<=0; }
inline bool available(std::optional<pack::MuzzleFlash> const& settings,int locator) {
    return settings && settings->texture && std::isfinite(settings->scale) && locator>=0;
}
// Java has ONE shared last-shot timestamp/rotation, not an accumulating flash queue.
// Multiple rounds before a rendered frame replace the mark with the latest round.
class Mailbox {
    std::optional<Request> latest;
public:
    enum class Event { Shot,DryFire,Reload,Bolt };
    void event(Event kind,Request const& request) { if (kind==Event::Shot) latest=request; }
    std::optional<Request> take() { auto out=latest; latest.reset(); return out; }
    void clear() { latest.reset(); }
};
class State {
    std::optional<Scope> scope;
public:
    std::optional<Request> shot;
    std::optional<glm::mat4> captured;
    void begin(Scope const& next) {
        if (!scope || *scope!=next) { clear(); scope=next; }
    }
    bool trigger(Request const& request,bool assetsAvailable) {
        shot.reset(); captured.reset();
        if (!assetsAvailable) return false;
        shot=request; return true;
    }
    bool expire(int64_t now) {
        if (shot && !visible(*shot,now)) { shot.reset(); captured.reset(); }
        return shot.has_value();
    }
    bool capture(glm::mat4 const& firstRenderedPose) {
        if (!shot || captured) return false;
        captured=firstRenderedPose; return true;
    }
    void clear() { shot.reset(); captured.reset(); scope.reset(); }
};
// SlotModel(true): south face of (-16,-16,9.5)+(16,16,0),
// translated by the part's (8,24,-10), then converted from pixels to blocks.
inline std::vector<Vertex> slotVertices() {
    return {{{-.5f,.5f,-.03125f},{1,0},{0,0,1}},
        {{.5f,.5f,-.03125f},{0,0},{0,0,1}},
        {{.5f,1.5f,-.03125f},{0,1},{0,0,1}},
        {{-.5f,1.5f,-.03125f},{1,1},{0,0,1}}};
}
inline glm::mat4 layerTransform(float configured,double ageMs,float rotation,bool glow) {
    float s=scale(configured,ageMs)*(glow ? .5f : 1.f);
    auto m=glm::scale(glm::mat4(1),glm::vec3(s));
    m=glm::rotate(m,glm::radians(rotation),{0,0,1});
    return glm::translate(m,{0,glow ? -.9f : -1.f,0});
}
// Legacy depth compensation, retained for existing callers/tests.
// Tracers use the separate Java 1.2.0 lateral compensation below.
inline std::optional<glm::vec3> viewOffset(glm::mat4 const& posedLocator,float itemFov,float worldFov) {
    if (!std::isfinite(itemFov) || !std::isfinite(worldFov) || itemFov<=0 || itemFov>=180 || worldFov<=0 || worldFov>=180) return {};
    auto v=glm::vec3(posedLocator[3]);
    v.z=static_cast<float>(v.z*std::tan(glm::radians(static_cast<double>(itemFov))*.5)
        /std::tan(glm::radians(static_cast<double>(worldFov))*.5));
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return {};
    return v;
}
inline std::optional<glm::vec3> tracerViewOffset(glm::mat4 const& posedLocator,float itemFov,float worldFov) {
    if (!std::isfinite(itemFov) || !std::isfinite(worldFov) || itemFov<=0 || itemFov>=180 || worldFov<=0 || worldFov>=180) return {};
    auto v=gun::tracer::viewOffset(glm::vec3(posedLocator[3]),itemFov,worldFov);
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return {};
    return v;
}
struct Offset {
    Scope scope;
    uint64_t frame=0;
    pack::ResourceId gun;
    glm::vec3 view{};
    float itemFov=0,worldFov=0;
    glm::vec3 tracerView{};
};
class OffsetCache {
    std::optional<Offset> value;
public:
    void publish(Scope scope,uint64_t frame,pack::ResourceId const& gun,glm::mat4 const& locator,float itemFov,float worldFov) {
        auto view=viewOffset(locator,itemFov,worldFov);
        auto tracerView=tracerViewOffset(locator,itemFov,worldFov);
        value.reset();
        if (view && tracerView) value=Offset{scope,frame,gun,*view,itemFov,worldFov,*tracerView};
    }
    std::optional<Offset> get(Scope scope,uint64_t frame,pack::ResourceId const& gun) const {
        return value && value->scope==scope && value->frame==frame && value->gun==gun ? value : std::nullopt;
    }
    // Entity effects may precede this frame's hand pass. Java also reads the
    // most recently rendered muzzle; allow exactly one prior animation frame.
    std::optional<Offset> getForTracer(Scope scope,uint64_t frame,pack::ResourceId const& gun) const {
        return value && value->scope==scope && value->gun==gun && value->frame<=frame && frame-value->frame<=1 ? value : std::nullopt;
    }
    void clear() { value.reset(); }
};
} // namespace tacz::model::muzzle
