#pragma once

#include <map>
#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <string>

#include <nlohmann/json.hpp>

#include "pack/ResourceId.h"
#include "pack/AdsPreset.h"
#include "pack/ParticleTranslation.h"
#include "pack/SoundData.h"
#include "pack/TextShowData.h"

// assets/<ns>/display/guns/*.json (TACZ client/resource/pojo/display/gun/GunDisplay).
// Only the fields the renderer uses so far; the rest stays in `raw`.
namespace tacz::pack {

struct ShellEjection {
    std::array<float,3> initialVelocity{8.f,5.f,-.5f};
    std::array<float,3> randomVelocity{2.5f,1.5f,.25f};
    std::array<float,3> acceleration{0.f,-20.f,0.f};
    std::array<float,3> angularVelocity{-720.f,-720.f,90.f};
    float livingTime=1.f;
};
struct ShellDisplay {
    std::optional<ResourceId> model, texture;
};
struct MuzzleFlash {
    enum class Type { Default, Renew };

    std::optional<ResourceId> texture;
    float scale=1.f;
    Type type=Type::Default;
    float smokeScale=0.f;
    float initialSpeedScale=1.f;
    float smokeParticleCount=0.f;
    std::optional<ResourceId> firstPersonFlash=ResourceId{"tacz", "muzzle_flash"};
    std::optional<ResourceId> firstPersonSmoke=ResourceId{"tacz", "muzzle_flash_smoke"};
    std::optional<ResourceId> thirdPersonFlash=ResourceId{"tacz", "muzzle_flash"};
    std::optional<ResourceId> thirdPersonSmoke=ResourceId{"tacz", "muzzle_flash_smoke"};
    std::optional<SmokeDirectionConfig> smokeDirection;
};
struct TransformScale {
    std::optional<std::array<float, 3>> thirdperson, ground, fixed;
};

struct LayerGunShow {
    std::array<float, 3> pos{-2.f, 20.f, 4.f};
    std::array<float, 3> rotate{0.f, 0.f, -30.f};
    std::array<float, 3> scale{0.6f, 0.6f, 0.6f};
};

struct GunDisplay {
    std::optional<ResourceId> model;      // geo_models/<path>.json
    std::optional<ResourceId> texture;    // textures/<path>.png
    std::optional<ResourceId> animation;  // animations/<path>.animation.json
    std::optional<ResourceId> defaultAnimation;
    std::optional<ResourceId> stateMachine;
    nlohmann::json            stateMachineParam = nlohmann::json::object();
    std::string               useDefaultAnimation;
    std::string               thirdPersonAnimation = "default";
    float                     ironZoom           = 1.2f;
    float                     zoomModelFov       = 70.0f;
    float                     modelFov           = 70.0f;
    std::optional<ResourceId> adsPreset;
    AdsPreset                 adsOverrides;
    AdsPreset                 ads=legacyAdsPreset(); // resolved once per registry generation
    bool                      enableTransparency = false;
    bool                      showCrosshair      = false;
    std::optional<ResourceId> hud, hudEmpty;
    bool                      ammoPercent = false;
    // "shoot", "reload_tactical", ... -> sound id; the file is tacz_sounds/<path>.ogg
    std::map<std::string, ResourceId> sounds;
    // Keys explicitly silenced with "" or null so defaults never overwrite them.
    std::set<std::string> mutedSounds;
    // Present only for object syntax; string entries retain the exact legacy path.
    std::map<std::string, SoundData> soundData;
    std::optional<ShellEjection>      shell;
    std::optional<MuzzleFlash>        muzzleFlash;
    std::map<std::string, TextShowConfig> textShows;
    nlohmann::json                    raw;
    TransformScale                    transformScale;
    LayerGunShow                      offhandShow;
    std::map<int, LayerGunShow>       hotbarShow;
};

// "assets/<ns>/<dir>/<path><ext>", the file a resource id points at.
inline std::string assetPath(ResourceId const& id, std::string_view dir, std::string_view ext) {
    return "assets/" + id.ns + "/" + std::string(dir) + "/" + id.path + std::string(ext);
}

} // namespace tacz::pack
