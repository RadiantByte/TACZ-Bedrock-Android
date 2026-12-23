#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tacz::model::config {

/// Client-side TaCZ configuration matching Java TaCZ 1.2.0 ClientConfig + Bedrock hotkeys.
struct ClientConfig {
    // [key]
    bool holdToAim  = true;
    bool holdToCrawl = true;
    bool autoReload = false;

    // Keybindings (string representation parsed by gun::unload::parseKey)
    std::string openConfigKey = "Alt+T";
    std::string reloadKey     = "R";
    std::string inspectKey    = "H";
    std::string fireSelectKey = "G";
    std::string meleeKey      = "V";
    std::string zoomKey       = "V";
    std::string unloadKey     = "Alt+R";
    std::string interactKey   = "O";
    std::string crawlKey      = "C";
    std::string refitKey      = "Z";

    // [render]
    bool        enableLaserFadeOut                          = true;
    bool        renderMuzzleSmoke                           = true;
    bool        disableThirdPersonOffhandAndHotbarGunRender = false;
    int         gunLodRenderDistance                        = 0;
    int         bulletHoleParticleLife                      = 400;
    double      bulletHoleParticleFadeThreshold             = 0.98;
    bool        hitParticleEnable                           = true;
    bool        hitExtraParticleEnable                      = true;
    int         hitParticleMaxDistance                      = 64;
    std::string crosshairType                               = "dot_1";
    double      hitMarketStartPosition                      = 4.0;
    bool        headShotDebugHitbox                         = false;
    bool        gunHudEnable                                = true;
    bool        killAmountEnable                            = true;
    double      killAmountDurationSecond                    = 3.0;
    int         targetRenderDistance                        = 128;
    bool        firstPersonBulletTracerEnable               = true;
    bool        disableInteractHudText                      = false;
    bool        autoSelectGunSmithTableFilter               = true;
    bool        renderCreativePackSidebar                   = true;
    int         damageCounterResetTime                      = 2000;
    bool        disableMovementAttributeFov                 = true;
    double      gunHurtBobMultiplier                        = 0.1;
    bool        enableTaczIdInTooltip                       = true;
    bool        enableBlockEntityTranslucent                = false;
    bool        enableExperimentalDisplayGunVbo             = true;
    bool        enableStaticItemGunVbo                    = true;
    bool        enableExperimentalScopeLens                 = true;
    bool        enableScopeThermal                          = true;
    bool        enableOcularInflate                         = true;
    double      ocularInflate                               = 0.0005;

    // [resource]
    bool enableLazyClientAssetLoad = true;

    // [sound]
    int  hitSoundConcurrencyLimit           = 1;
    int  defaultSoundConcurrencyLimit       = 2;
    int  highFrequencySoundConcurrencyLimit = 4;
    bool firstPersonAnimationSoundTracking  = false;

    // [zoom]
    double screenDistanceCoefficient    = 1.33;
    double zoomSensitivityBaseMultiplier = 1.0;

    // Legacy client interact key whitelist/blacklist preserved from aim.json.
    std::vector<std::string> interactKeyWhitelistBlocks;
    std::vector<std::string> interactKeyBlacklistBlocks;
    std::vector<std::string> interactKeyWhitelistEntities;
    std::vector<std::string> interactKeyBlacklistEntities;

    void clamp();
    bool operator==(ClientConfig const&) const = default;
};

/// Server-authoritative gameplay + sync configuration matching Java CommonConfig + SyncConfig.
struct ServerGameplayConfig {
    // [gun]
    int  defaultGunFireSoundDistance            = 64;
    int  defaultGunSilenceSoundDistance         = 16;
    int  defaultGunOtherSoundDistance           = 16;
    bool enableGunSoundAnger                    = true;
    int  defaultGunSoundNeutralMobAngerDistance = 24;
    int  defaultGunSoundHostileMobAngerDistance = 32;
    bool creativePlayerConsumeAmmo              = true;
    bool autoReloadWhenRespawn                  = false;

    // [ammo]
    bool                     explosiveAmmoDestroysBlock    = true;
    bool                     explosiveAmmoFire             = false;
    bool                     explosiveAmmoKnockBack        = true;
    int                      explosiveAmmoVisibleDistance  = 192;
    std::vector<std::string> passThroughBlocks;
    bool                     destroyGlass                  = true;
    std::vector<std::string> destroyBlocks{"#forge:glass", "#forge:glass_panes"};
    double                   destroyBlockHardnessThreshold = 1.0;
    bool                     igniteBlock                   = true;
    bool                     igniteEntity                  = true;
    bool                     ignoreTeamFriendlyFire        = false;
    bool                     enableBulletDamageIgnoreList  = false;
    std::vector<std::string> bulletDamageIgnoreList{"minecraft:painting", "minecraft:item_frame", "minecraft:glow_item_frame"};
    double                   globalBulletSpeedModifier     = 2.0;

    // [other]
    bool   defaultPackDebug             = false;
    int    targetSoundDistance          = 128;
    double serverHitboxOffset           = 3.0;
    bool   serverHitboxLatencyFix       = true;
    double serverHitboxLatencyMaxSaveMs = 1000.0;

    // [sync]
    std::vector<std::string> interactKeyWhitelistBlocks;
    std::vector<std::string> interactKeyBlacklistBlocks;
    std::vector<std::string> interactKeyWhitelistEntities;
    std::vector<std::string> interactKeyBlacklistEntities;
    std::vector<std::string> gunPegboardWhitelistItems;
    std::vector<std::string> gunPegboardBlacklistItems;
    double damageBaseMultiplier               = 1.0;
    double armorIgnoreBaseMultiplier          = 1.0;
    double headShotBaseMultiplier             = 1.0;
    double weightSpeedMultiplier              = 0.015;
    int    ammoBoxStackSize                   = 3;
    bool   enableCrawl                        = true;
    bool   enableCrawlWithoutGun              = true;
    double crawlMaxUpAngle                    = 45.0;
    double crawlMaxDownAngle                  = 30.0;
    bool   useHipFireInaccuracyWhileAirborne  = false;
    bool   enableDefaultGunSmithTableFilter   = true;
    int    bulletHitBlockEffectSendDistance   = 128;
    bool   serverShootNetworkCheck            = true;
    bool   serverShootCooldownCheck           = true;
    bool   debugMode                          = false;

    void clamp();
    bool operator==(ServerGameplayConfig const&) const = default;
};

nlohmann::json toJson(ClientConfig const& cfg);
ClientConfig   clientConfigFromJson(nlohmann::json const& j);

nlohmann::json       toJson(ServerGameplayConfig const& cfg);
ServerGameplayConfig serverConfigFromJson(nlohmann::json const& j);

std::string                       encodeJson(ClientConfig const& cfg);
std::string                       encodeJson(ServerGameplayConfig const& cfg);
std::optional<ClientConfig>         decodeClientConfig(std::string_view text);
std::optional<ServerGameplayConfig> decodeServerConfig(std::string_view text);

/// Applies legacy aim.json / render.json / hud.json / crawl.json fields on top of cfg.
void mergeLegacyAimJson(ClientConfig& cfg, nlohmann::json const& j);
void mergeLegacyRenderJson(ClientConfig& cfg, nlohmann::json const& j);
void mergeLegacyHudJson(ClientConfig& cfg, nlohmann::json const& j);
void mergeLegacyCrawlClientJson(ClientConfig& cfg, nlohmann::json const& j);

/// Applies legacy crawl.json / workbench.json / server_config.json / preload.json fields on top of cfg.
void mergeLegacyCrawlServerJson(ServerGameplayConfig& cfg, nlohmann::json const& j);
void mergeLegacyWorkbenchJson(ServerGameplayConfig& cfg, nlohmann::json const& j);
void mergeLegacyServerConfigJson(ServerGameplayConfig& cfg, nlohmann::json const& j);
void mergeLegacyPreloadJson(ServerGameplayConfig& cfg, nlohmann::json const& j);
void mergeLegacyClientInteractLists(ServerGameplayConfig& cfg, nlohmann::json const& j);

} // namespace tacz::model::config
