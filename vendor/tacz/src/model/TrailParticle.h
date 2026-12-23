#pragma once

#include <array>
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace tacz::model::trailparticle {
// One bounded eight-request run, on the existing owning-tick probe path.
inline constexpr std::array<char const*,8> Effects={
    "tacz:smoke_probe", "tacz:trail_exp_0", "tacz:trail_exp_1", "tacz:trail_exp_2",
    "tacz:trail_exp_3", "tacz:trail_exp_4", "tacz:trail_exp_5", "tacz:trail_campfire_signal_smoke"
};
inline constexpr std::array<char const*,8> Stages={
    "verified-probe-control", "trail-variables", "unclamped-lifetime", "unscaled-size",
    "random-acceleration", "java-alpha", "collision-original", "production-collision-off"
};
inline bool experimentEffect(std::string_view name) {
    return std::find(Effects.begin(),Effects.end(),name)!=Effects.end();
}
inline double alpha(double age,double life) {
    return .95-.3*std::max(0.,age-std::max(0.,life-3.));
}
// Deliberately a bounded structural preflight, NOT Bedrock's Molang compiler,
// native registry lookup, or an assertion that a definition has been loaded.
inline std::string validate(nlohmann::json const& j,std::string_view identifier) {
    try {
        if (j.at("format_version")!="1.26.10") return "format_version must be 1.26.10";
        auto const& e=j.at("particle_effect");
        if (e.at("description").at("identifier").get<std::string>()!=identifier) return "identifier mismatch";
        auto const& render=e.at("description").at("basic_render_parameters");
        if (render.at("material")!="particles_blend" || render.at("texture")!="textures/particle/campfire_smoke") return "render contract mismatch";
        auto const& c=e.at("components");
        auto molang=[](auto const& v) { return v.is_string() || (v.is_number() && std::isfinite(v.template get<double>())); };
        auto vector=[&](auto const& v,unsigned size) {
            return v.is_array() && v.size()==size && std::all_of(v.begin(),v.end(),molang);
        };
        if (c.at("minecraft:emitter_rate_instant").at("num_particles")!=1 ||
            c.at("minecraft:emitter_lifetime_once").at("active_time")!=.05) return "one-shot contract mismatch";
        if (!vector(c.at("minecraft:particle_initial_speed"),3)) return "initial_speed must be Molang[3]";
        if (!molang(c.at("minecraft:particle_lifetime_expression").at("max_lifetime"))) return "max_lifetime must be Molang";
        if (!vector(c.at("minecraft:particle_motion_dynamic").at("linear_acceleration"),3)) return "linear_acceleration must be Molang[3]";
        auto const& b=c.at("minecraft:particle_appearance_billboard");
        if (!vector(b.at("size"),2) || !vector(b.at("uv").at("uv"),2) || !vector(b.at("uv").at("uv_size"),2)) return "billboard vector type mismatch";
        if (b.at("facing_camera_mode")!="rotate_xyz" || b.at("uv").at("texture_height")!=12) return "billboard contract mismatch";
        if (!vector(c.at("minecraft:particle_appearance_tinting").at("color"),4)) return "tint must be Molang[4]";
        if (c.contains("minecraft:particle_motion_collision")) {
            auto const& col=c.at("minecraft:particle_motion_collision");
            for (auto const& [key,v]:col.items()) {
                if (key=="enabled") { if (!v.is_boolean() && !molang(v)) return "collision enabled type"; }
                else if (key=="expire_on_contact") { if (!v.is_boolean()) return "expire_on_contact must be bool"; }
                else if (key=="collision_drag" || key=="coefficient_of_restitution" || key=="collision_radius") {
                    if (!v.is_number() || !std::isfinite(v.get<double>()) || v.get<double>()<0) return "collision scalar range/type";
                    if (key=="collision_radius" && v.get<double>()>.5) return "collision_radius exceeds half block";
                } else if (key=="events") {
                    if (!v.is_array() && !v.is_object()) return "collision events type";
                } else return "unknown collision field: "+key;
            }
        }
        return {};
    } catch (std::exception const& e) { return std::string("missing/invalid particle structure: ")+e.what(); }
}
} // namespace tacz::model::trailparticle
