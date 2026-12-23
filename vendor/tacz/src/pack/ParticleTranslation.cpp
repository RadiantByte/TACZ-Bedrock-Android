#include "pack/ParticleTranslation.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tacz::pack {
namespace {

using Json = nlohmann::json;

Json const& field(Json const& value, std::string_view key) {
    static Json const missing;
    auto it = value.find(key);
    return it == value.end() ? missing : *it;
}

std::string_view text(Json const& value) {
    auto str = value.get_ptr<std::string const*>();
    return str ? std::string_view(*str) : std::string_view{};
}

std::string bedrockMaterial(std::string_view material) {
    if (material == "energy_swirl" || material == "add" || material == "particles_add") return "particles_add";
    if (material == "blend" || material == "particles_blend") return "particles_blend";
    if (material == "opaque" || material == "particles_opaque") return "particles_opaque";
    return "particles_alpha";
}

float smokeNumber(Json const& value) {
    return value.is_number() ? value.get<float>() : std::numeric_limits<float>::quiet_NaN();
}

bool inRange(float value, float low, float high) {
    return std::isfinite(value) && value >= low && value <= high;
}

std::optional<glm::vec3> angleDirection(Json const& value) {
    auto plane = smokeNumber(field(value, "plane_angle"));
    auto out = smokeNumber(field(value, "out_angle"));
    if (!inRange(plane, -180.f, 180.f) || !inRange(out, -90.f, 90.f)) return std::nullopt;

    auto p = glm::radians(double(plane));
    auto o = glm::radians(double(out));
    return glm::vec3(std::cos(o) * std::cos(p), std::cos(o) * std::sin(p), -std::sin(o));
}

std::optional<glm::vec3> legacyDirection(Json const& value) {
    if (!value.is_array() || value.size() != 3) return std::nullopt;
    auto basis = computeSmokeDirectionBasis({smokeNumber(value[0]), smokeNumber(value[1]), smokeNumber(value[2])});
    if (!basis.valid) return std::nullopt;
    return basis.dir;
}

std::optional<SmokeDirectionConfig> parseSmokeDirections(Json const& value, bool multiple, bool angleMode, float spread) {
    SmokeDirectionConfig result;
    result.count = multiple ? std::min(value.size(), MaxSmokeDirections) : 1;
    if (!result.count) return std::nullopt;
    result.spread = spread;
    result.angleMode = angleMode;
    for (std::size_t i = 0; i < result.count; ++i) {
        auto const& direction = multiple ? value[i] : value;
        auto parsed = angleMode ? angleDirection(direction) : legacyDirection(direction);
        if (!parsed) return std::nullopt;
        result.directions[i] = *parsed;
    }
    return result;
}

} // namespace

std::optional<SmokeDirectionConfig> parseSmokeDirectionConfig(Json const& obj) {
    auto const& angles = field(obj, "smoke_directions");
    auto spreadAngle = smokeNumber(field(obj, "smoke_spread_angle"));
    if (auto config = parseSmokeDirections(angles, angles.is_array(), true,
        inRange(spreadAngle, 0.f, 180.f) ? spreadAngle : 20.f)) return config;

    auto const& vectors = field(obj, "smoke_direction");
    auto spread = smokeNumber(field(obj, "smoke_spread"));
    return parseSmokeDirections(vectors, vectors.is_array() && !vectors.empty() && vectors[0].is_array(), false,
        inRange(spread, 0.f, std::numeric_limits<float>::max()) ? spread : 0.35f);
}

SmokeDirectionBasis computeSmokeDirectionBasis(glm::vec3 rawDir) {
    SmokeDirectionBasis result;
    if (!std::isfinite(rawDir.x) || !std::isfinite(rawDir.y) || !std::isfinite(rawDir.z)) return result;
    auto length = std::hypot(double(rawDir.x), double(rawDir.y), double(rawDir.z));
    if (length <= 1e-6f) return result;

    result.dir = glm::vec3(glm::dvec3(rawDir) / length);
    auto lateral = std::hypot(result.dir.x, result.dir.y);
    if (lateral > 1e-6f) result.u = {-result.dir.y / lateral, result.dir.x / lateral, 0.f};
    result.v = glm::cross(result.dir, result.u);
    result.valid = true;
    return result;
}

WorldSmokeDirections resolveWorldSmokeDirections(std::optional<SmokeDirectionConfig> const& config,
    glm::vec3 right, glm::vec3 up, glm::vec3 back) {
    if (config && config->count > 0 && config->count <= MaxSmokeDirections
        && inRange(config->spread, 0.f, config->angleMode ? 180.f : std::numeric_limits<float>::max())) {
        WorldSmokeDirections result{config->count, {}, config->spread, config->angleMode};
        for (std::size_t i = 0; i < result.count; ++i) {
            auto local = config->directions[i];
            result.bases[i] = computeSmokeDirectionBasis(local.x * right + local.y * up + local.z * back);
        }
        if (std::ranges::all_of(result.bases.begin(), result.bases.begin() + result.count,
            [](SmokeDirectionBasis const& basis) { return basis.valid; })) return result;
    }

    // A 180-degree cone samples the entire sphere uniformly.
    auto axis = computeSmokeDirectionBasis(-back);
    if (!axis.valid) axis = computeSmokeDirectionBasis({0.f, 0.f, 1.f});
    return {1, {axis}, 180.f, true};
}

float firstPersonWorldParticleScale(float modelFovDeg, float worldFovDeg) {
    if (!(modelFovDeg > 0.f && modelFovDeg < 180.f && worldFovDeg > 0.f && worldFovDeg < 180.f)) return 1.f;

    auto modelHalfTangent = std::tan(glm::radians(double(modelFovDeg) / 2.));
    auto worldHalfTangent = std::tan(glm::radians(double(worldFovDeg) / 2.));
    return static_cast<float>(std::clamp(worldHalfTangent / modelHalfTangent, 1., 2.5));
}

bool isParticleAssetId(ResourceId const& id) {
    if (!ResourceId::parse(id.toString()) || id.ns == "." || id.ns == "..") return false;
    std::string_view path = id.path;
    for (;;) {
        auto slash = path.find('/');
        auto segment = path.substr(0, slash);
        if (segment.empty() || segment == "." || segment == "..") return false;
        if (slash == std::string_view::npos) return true;
        path.remove_prefix(slash + 1);
    }
}

std::optional<TranslatedParticle> translateGunPackParticle(Json const& raw, std::string_view runtimePrefix) {
    auto const& effect = field(raw, "particle_effect");
    auto const& description = field(effect, "description");
    auto identifier = text(field(description, "identifier"));
    auto const& components = field(effect, "components");
    if (!ResourceId::parse(identifier) || !components.is_object()) return std::nullopt;

    auto const& render = field(description, "basic_render_parameters");
    TranslatedParticle out;
    out.identifier = identifier;
    out.bedrockMaterial = bedrockMaterial(text(field(render, "material")));
    bool litAdd = out.bedrockMaterial == "particles_add" && components.contains("minecraft:particle_appearance_lighting");
    auto const& texture = field(render, "texture");
    if (!texture.is_null()) {
        out.textureId = ResourceId::parse(text(texture));
        if (!out.textureId || !isParticleAssetId(*out.textureId)) return std::nullopt;
        // Particle effect texture names and TextureGroup keys omit the file extension.
        auto runtimeId = *out.textureId;
        if (runtimeId.path.ends_with(".png")) runtimeId.path.resize(runtimeId.path.size() - 4);
        if (!isParticleAssetId(runtimeId)) return std::nullopt;
        // An effect sharing this source PNG may still need its original alpha.
        auto textureVariant = litAdd ? "-lit-add/" : "/";
        out.runtimeTexturePath = "textures/particle/tacz_runtime/" + std::string(runtimePrefix) + textureVariant
            + runtimeId.ns + "/" + runtimeId.path;
    }

    out.componentsJson = Json::object();
    for (auto const& [name, component] : components.items()) {
        if (!name.starts_with("sbm:")) out.componentsJson[name] = component;
    }

    auto const& direction = field(field(components, "minecraft:emitter_shape_sphere"), "direction");
    if (direction.is_array() && direction.size() == 3
        && std::ranges::all_of(direction, [](Json const& axis) { return axis.is_string(); })
        && std::ranges::any_of(direction, [](Json const& axis) { return text(axis).find("smoke_dir_n") != std::string_view::npos; })) {
        out.hasSbmSmokeDirection = true;
        auto& sphere = out.componentsJson["minecraft:emitter_shape_sphere"];
        sphere["direction"] = "outwards";
        sphere["offset"] = Json::array({0, 0, 0});
    }

    // Keep short-lived flashes alive across a Bedrock tick.
    constexpr double minLifetime = 0.06;
    auto lifetime = out.componentsJson.find("minecraft:particle_lifetime_expression");
    if (lifetime != out.componentsJson.end()) {
        auto maxLifetime = lifetime->find("max_lifetime");
        if (maxLifetime != lifetime->end() && maxLifetime->is_number() && maxLifetime->get<double>() < minLifetime) {
            *maxLifetime = minLifetime;
        }
    }
    return out;
}

Json makeDirectedSmokeComponents(Json const& baseComponents) {
    auto components = baseComponents;
    components["minecraft:emitter_shape_sphere"]["direction"] = Json::array({
        "v.sdx + math.random(-1, 1) * v.ssp",
        "v.sdy + math.random(-1, 1) * v.ssp",
        "v.sdz + math.random(-1, 1) * v.ssp",
    });
    return components;
}

} // namespace tacz::pack
