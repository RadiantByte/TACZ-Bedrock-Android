#pragma once
#include <optional>
#include <vector>
#include "pack/GunPackLoader.h"
#include "model/BulletHole.h"
#include "model/HitSurfaceParticles.h"

namespace tacz::pack {
// Resolve captured display identity, never whichever gun is held at impact time.
glm::vec3 holeTracer(GunPackRegistry const& packs,model::hole::Message const& message);
bool holeEnabled(GunPackRegistry const& packs,model::hole::Message const& message);
std::optional<int> holeBlockParticleCount(GunPackRegistry const& packs,model::hole::Message const& message);
std::optional<std::vector<model::hitparticle::HitSurfaceParticle>>
holeSurfaceParticles(GunPackRegistry const& packs,model::hole::Message const& message);
}
