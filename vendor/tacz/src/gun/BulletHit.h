#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include <glm/glm.hpp>

// Bullet-vs-entity geometry from TACZ (util/HitboxHelper.getFixedBoundingBox,
// util/EntityUtil.getHitResult), kept free of game types so it can be unit tested.
namespace tacz::gun {

struct Box {
    glm::dvec3 min{0};
    glm::dvec3 max{0};

    // Minecraft AABB.expandTowards: grows only on the side the vector points to.
    [[nodiscard]] Box expandTowards(glm::dvec3 v) const {
        Box b = *this;
        for (int i = 0; i < 3; ++i) {
            if (v[i] < 0) b.min[i] += v[i];
            else b.max[i] += v[i];
        }
        return b;
    }

    [[nodiscard]] Box move(glm::dvec3 v) const { return {min + v, max + v}; }

    [[nodiscard]] bool contains(glm::dvec3 p) const {
        return glm::all(glm::greaterThanEqual(p, min)) && glm::all(glm::lessThanEqual(p, max));
    }
};

// What getFixedBoundingBox needs to know about the target.
struct HitboxTarget {
    Box        box;              // the entity's collision box
    glm::dvec3 velocity{0};      // position change over the last tick
    bool       isPlayer   = false;
    bool       isCrouching = false;
    bool       isRiding   = false;
};

// EntityKineticBullet.TYPE has width/height 0.0625. EntityUtil expands its
// current box by the FULL velocity, then inflates by 1, before the narrow ray.
inline Box bulletScanBox(glm::dvec3 from, glm::dvec3 velocity) {
    Box bullet{from+glm::dvec3{-.03125,0,-.03125},from+glm::dvec3{.03125,.0625,.03125}};
    auto scan=bullet.expandTowards(velocity);
    return {scan.min-1.0,scan.max+1.0};
}

// TACZ config defaults (OtherConfig.SERVER_HITBOX_OFFSET).
inline constexpr double PlayerHitboxOffset = 3.0;

// getFixedBoundingBox without the player-vs-player latency rewind: the box grows a little for
// standing players, stretches along the target's motion, and is shifted back along it to match
// where clients draw moving entities.
inline Box fixedHitbox(HitboxTarget const& t, double playerOffset = PlayerHitboxOffset) {
    Box  box          = t.box;
    auto vel          = t.velocity;
    double expandHeight = t.isPlayer && !t.isCrouching ? 0.0625 : 0.0;
    box               = box.expandTowards({0, expandHeight, 0});
    box               = box.expandTowards(vel);
    if (t.isPlayer) {
        if (t.isRiding) box = box.move(vel * (playerOffset / 2.0));
        box = box.move(vel * playerOffset);
    }
    if (t.isRiding) box = box.move(vel * -2.5);
    return box.move(vel * -5.0);
}

// Minecraft AABB.clip: the point where the segment from -> to enters the box. A segment that
// starts inside the box does not hit it.
inline std::optional<glm::dvec3> clip(Box const& box, glm::dvec3 from, glm::dvec3 to) {
    // Vanilla AABB.getDirection/clipPoint tests the entering face of each axis.
    // It uses a 1e-7 tolerance on the OTHER coordinates and strict 0 < t < 1.
    // A slab intersection loses the edge tolerance and includes the endpoint.
    constexpr double epsilon=1.0e-7;
    auto d=to-from;
    double nearest=1.0;
    bool crossed=false;
    for (int i = 0; i < 3; ++i) {
        if (d[i] <= epsilon && d[i] >= -epsilon) continue;
        double face=d[i]>0 ? box.min[i] : box.max[i];
        double t=(face-from[i])/d[i];
        int j=(i+1)%3,k=(i+2)%3;
        double a=from[j]+t*d[j],b=from[k]+t*d[k];
        if (0<t && t<nearest && box.min[j]-epsilon<a && a<box.max[j]+epsilon
            && box.min[k]-epsilon<b && b<box.max[k]+epsilon) {
            nearest=t;
            crossed=true;
        }
    }
    if (!crossed) return std::nullopt; // started inside, or never reached a face
    return from+d*nearest;
}

// TACZ's default headshot rule: the hit lies within 0.25 blocks of the target's eye height.
inline bool isHeadshot(double hitY, double eyeY) { return hitY > eyeY - 0.25 && hitY < eyeY + 0.25; }

} // namespace tacz::gun
