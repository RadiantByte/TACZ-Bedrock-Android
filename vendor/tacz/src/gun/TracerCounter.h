#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace tacz::gun::tracer {
// Per living entity and pellet; the caller clears on Java initialData/draw.
// Disabled ammo never counts.
// Unsigned wrap is defined; unlike Java int overflow there is no signed UB.
inline bool next(uint64_t& shootCount,int interval) {
    if (interval<0) return false;
    ++shootCount;
    return shootCount%(uint64_t(interval)+1)==0;
}
struct Beam { double length=0,width=0; bool visible=false; };
inline Beam beam(int age,double distance,double speed,bool ownFirstPerson,double size=1,double gateDistance=-1,bool firstPersonEnabled=true) {
    if ((ownFirstPerson && !firstPersonEnabled) || age<0 || !std::isfinite(distance) || !std::isfinite(speed) ||
        !std::isfinite(size) || distance<0 || speed<0 || size<=0) return {};
    Beam b{std::min(.85*speed,.8*distance),.005*size*std::max(1.,distance/3.5),false};
    if (gateDistance<0) gateDistance=distance;
    b.visible=std::isfinite(gateDistance) && (age>=5 || gateDistance>2) && b.length>0;
    return b;
}
// Java 1.2.0 GunItemRendererWrapper: compensate lateral axes, preserve depth.
inline double lateral(double itemTan,double worldTan) {
    return itemTan>1e-6 ? worldTan/itemTan : 1.;
}
inline glm::vec3 viewOffset(glm::vec3 locator,float itemFov,float worldFov) {
    auto ratio=static_cast<float>(lateral(std::tan(glm::radians(double(itemFov))*.5),
        std::tan(glm::radians(double(worldFov))*.5)));
    return {locator.x*ratio,locator.y*ratio,locator.z};
}
inline double offsetReducer(double distance) { return std::max(0.,50.-distance)/50.; }
struct FirstPersonLock {
    bool locked=false;
    glm::vec3 offset{};
    float camX=0,camY=0;
    bool capture(glm::vec3 muzzle,float pitch,float yaw) {
        if (locked) return false;
        offset=muzzle; camX=pitch; camY=yaw; locked=true; return true;
    }
    glm::mat4 transform(double distance) const {
        auto m=glm::rotate(glm::mat4(1),glm::radians(-(camY+180.f)),glm::vec3(0,1,0));
        m=glm::rotate(m,glm::radians(-camX),glm::vec3(1,0,0));
        m=glm::translate(m,offset*float(offsetReducer(distance)));
        m=glm::rotate(m,glm::radians(camX),glm::vec3(1,0,0));
        return glm::rotate(m,glm::radians(camY+180.f),glm::vec3(0,1,0));
    }
};
inline glm::vec3 beamTranslation(bool firstPerson,double length) {
    return {0,firstPerson ? 0.f : -.2f,float(length/2)};
}
} // namespace tacz::gun::tracer
