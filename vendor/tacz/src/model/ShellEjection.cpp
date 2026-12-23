#include "model/ShellEjection.h"

namespace tacz::model::shell {
GeoModel parseModel(nlohmann::json const& j) {
    if (j.value("format_version",std::string{})!="1.10.0") return parseGeoModel(j);
    auto const& legacy=j.at("geometry.model");
    nlohmann::json geo={{"description",{{"texture_width",legacy.at("texturewidth")},
        {"texture_height",legacy.at("textureheight")}}}};
    if (legacy.contains("bones") && !legacy["bones"].is_null()) {
        geo["bones"]=legacy["bones"];
        for (auto& bone:geo["bones"]) if (bone.contains("cubes") && bone["cubes"].is_array())
            for (auto& cube:bone["cubes"]) {
                // Legacy Java ignores cube rotation/pivot and requires box UV.
                cube.erase("rotation"); cube.erase("pivot");
                if (!cube.contains("uv") || !cube["uv"].is_array()) throw ModelError("legacy shell requires box UV");
            }
    }
    return parseGeoModel({{"format_version","1.12.0"},{"minecraft:geometry",nlohmann::json::array({geo})}});
}
}
