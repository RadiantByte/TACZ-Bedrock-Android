#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <glm/gtc/matrix_transform.hpp>
#include "model/GeoModel.h"
#include "pack/GunDisplay.h"

// Game-independent ShellRender math/state. Matrices are MODEL VIEW, never a cached
// camera basis, world origin or projective FOV correction.
namespace tacz::model::shell {
inline constexpr size_t WindowCap=129; // Java checks size > 128 BEFORE appending.
struct Request { int window=0; int64_t at=0; glm::vec3 randomOffset{}; bool diagnostic=false; };
struct DiagnosticBudget {
    uint64_t world=0;
    int remaining=0;
    int64_t until=0;
    void arm(uint64_t scope,int count,int64_t now) { world=scope; remaining=std::clamp(count,0,64); until=now+20000; }
    bool take(uint64_t scope,int64_t now) {
        if (!scope || world!=scope || now>=until || remaining<=0) return false;
        --remaining; return true;
    }
};
inline glm::vec3 vector(std::array<float,3> const& v) { return {v[0],v[1],v[2]}; }
inline bool valid(pack::ShellEjection const& s) {
    if (!std::isfinite(s.livingTime)) return false;
    for (auto const* v:{&s.initialVelocity,&s.randomVelocity,&s.acceleration,&s.angularVelocity})
        for (auto x:*v) if (!std::isfinite(x)) return false;
    return true;
}
inline int64_t lifetime(pack::ShellEjection const& s) {
    // Java multiplies as FLOAT, then converts to long (saturating at its limits).
    double ms=static_cast<double>(s.livingTime*1000.f);
    if (ms>=static_cast<double>(INT64_MAX)) return INT64_MAX;
    if (ms<=static_cast<double>(INT64_MIN)) return INT64_MIN;
    return static_cast<int64_t>(ms);
}
inline glm::vec3 randomOffset(pack::ShellEjection const& s,glm::dvec3 unit) {
    return glm::vec3(unit*glm::dvec3(vector(s.randomVelocity)));
}
inline double age(Request const& r,int64_t now) { return (static_cast<double>(now)-static_cast<double>(r.at))/1000.; }
inline glm::dvec3 displacement(pack::ShellEjection const& s,Request const& r,int64_t now) {
    double t=age(r,now);
    // Java adds the two float velocity terms BEFORE promoting to double.
    return glm::dvec3(vector(s.initialVelocity)+r.randomOffset)*t
        +.5*glm::dvec3(vector(s.acceleration))*t*t;
}
inline glm::mat4 motion(pack::ShellEjection const& s,Request const& r,int64_t now) {
    auto d=displacement(s,r,now);
    auto m=glm::translate(glm::mat4(1),glm::vec3(-d.x,-d.y,d.z));
    auto a=glm::vec3(age(r,now)*glm::dvec3(vector(s.angularVelocity)));
    m=glm::rotate(m,glm::radians(a.x),{-1,0,0});
    m=glm::rotate(m,glm::radians(a.y),{0,-1,0});
    m=glm::rotate(m,glm::radians(a.z),{0,0,1});
    return glm::translate(m,{0,-1.5f,0});
}
inline std::vector<int> windows(GeoModel const& model) {
    std::vector<int> result;
    for (int i=0;;++i) {
        int bone=model.find(i ? "shell_"+std::to_string(i) : "shell");
        if (bone<0) break; // Java stops at the first gap.
        result.push_back(bone);
    }
    return result;
}
inline glm::mat4 viewMatrix(glm::mat4 const& projectionCorrection,glm::mat4 const& captured,
    pack::ShellEjection const& settings,Request const& request,int64_t now) {
    return projectionCorrection*captured*motion(settings,request,now);
}
// Third-person world-space capture: cameraRelativeBone is (worldPos - cameraPos)
// with world orientation/scale; storing absolute world translation keeps ejected
// casings anchored in world space as the player and camera move.
inline glm::mat4 captureWorldPose(glm::mat4 const& cameraRelativeBone,glm::vec3 const& cameraPos) {
    glm::mat4 pose=cameraRelativeBone;
    pose[3]=glm::vec4(glm::vec3(cameraRelativeBone[3])+cameraPos,1.f);
    return pose;
}
inline glm::mat4 worldMatrix(glm::mat4 const& capturedWorldPose,glm::vec3 const& cameraPos,
    pack::ShellEjection const& settings,Request const& request,int64_t now) {
    glm::mat4 framePose=capturedWorldPose;
    framePose[3]=glm::vec4(glm::vec3(capturedWorldPose[3])-cameraPos,1.f);
    return framePose*motion(settings,request,now);
}
struct Instance { Request request; std::optional<glm::mat4> captured; };
struct Scope {
    uint64_t world=0,selection=0,resources=0;
    int dimension=0;
    auto operator<=>(Scope const&) const=default;
};
class Queue {
    std::optional<Scope> scope;
public:
    std::map<int,std::deque<Instance>> entries;
    void begin(Scope const& next) {
        if (!scope || *scope!=next) { entries.clear(); scope=next; }
    }
    bool enqueue(Request const& r,bool assetsAvailable) {
        if (!assetsAvailable || r.window<0) return false;
        auto& q=entries[r.window];
        if (q.size()>=WindowCap) q.pop_front();
        q.push_back({r,{}}); return true;
    }
    void capture(int window,glm::mat4 const& firstRenderedPose) {
        auto found=entries.find(window);
        if (found==entries.end()) return;
        for (auto& item:found->second) if (!item.captured) item.captured=firstRenderedPose;
    }
    void expire(pack::ShellEjection const& settings,int64_t now) {
        auto life=static_cast<double>(lifetime(settings));
        for (auto& [window,q]:entries)
            std::erase_if(q,[&](auto const& item) { return static_cast<double>(now)-static_cast<double>(item.request.at)>life; });
        std::erase_if(entries,[](auto const& item) { return item.second.empty(); });
    }
    void clear() { entries.clear(); scope.reset(); }
};
// Frame-to-render mailbox, same per-window bound as the actual Java queues. The
// animation adapter validates windows before enqueueing; drain is destructive.
class Mailbox {
    std::map<int,std::deque<Request>> pending;
public:
    bool push(Request const& r,size_t windowCount) {
        if (r.window<0 || static_cast<size_t>(r.window)>=windowCount) return false;
        auto& q=pending[r.window];
        if (q.size()>=WindowCap) q.pop_front();
        q.push_back(r); return true;
    }
    std::vector<Request> take() {
        std::vector<Request> out;
        for (auto const& [window,q]:pending) out.insert(out.end(),q.begin(),q.end());
        pending.clear(); return out;
    }
    void clear() { pending.clear(); }
};
// Shell-only normalization: Java's legacy ammo loader supports geometry.model
// with box UVs. Gun model support is deliberately unchanged.
GeoModel parseModel(nlohmann::json const& json);
} // namespace tacz::model::shell
