#include "model/TaczConfig.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <string_view>

#include "gun/UnloadKey.h"
#include "model/GunHud.h"

namespace tacz::model::config {
namespace {

std::string normalizeKeyString(std::string_view raw, std::string_view fallback) {
    if (auto parsed = gun::unload::parseKey(raw)) {
        return parsed->text();
    }
    return std::string(fallback);
}

std::string normalizeOptionalKeyString(std::string_view raw, std::string_view fallback) {
    if (raw.size() == 8) {
        std::string lower;
        lower.reserve(8);
        for (char c : raw) {
            lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        if (lower == "disabled") return "Disabled";
    }
    if (auto parsed = gun::unload::parseKey(raw)) {
        return parsed->text();
    }
    return std::string(fallback);
}

void readBool(nlohmann::json const& j, char const* key, bool& dst) {
    if (auto it = j.find(key); it != j.end() && it->is_boolean()) {
        dst = it->get<bool>();
    }
}

void readInt(nlohmann::json const& j, char const* key, int& dst) {
    if (auto it = j.find(key); it != j.end() && it->is_number_integer()) {
        dst = it->get<int>();
    }
}

void readDouble(nlohmann::json const& j, char const* key, double& dst) {
    if (auto it = j.find(key); it != j.end() && it->is_number()) {
        double const v = it->get<double>();
        if (std::isfinite(v)) dst = v;
    }
}

void readString(nlohmann::json const& j, char const* key, std::string& dst) {
    if (auto it = j.find(key); it != j.end() && it->is_string()) {
        dst = it->get<std::string>();
    }
}

void readStringArray(nlohmann::json const& j, char const* key, std::vector<std::string>& dst) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_array()) return;
    dst.clear();
    for (auto const& el : *it) {
        if (el.is_string()) dst.push_back(el.get<std::string>());
    }
}

void sanitizeStringList(std::vector<std::string>& list, size_t maxEntries = 256, size_t maxEntryLen = 128) {
    std::vector<std::string> cleaned;
    cleaned.reserve(std::min(list.size(), maxEntries));
    for (auto const& raw : list) {
        size_t first = 0;
        while (first < raw.size() && std::isspace(static_cast<unsigned char>(raw[first]))) ++first;
        size_t last = raw.size();
        while (last > first && std::isspace(static_cast<unsigned char>(raw[last - 1]))) --last;
        if (first >= last) continue;
        std::string entry = raw.substr(first, std::min(last - first, maxEntryLen));
        if (std::find(cleaned.begin(), cleaned.end(), entry) != cleaned.end()) continue;
        cleaned.push_back(std::move(entry));
        if (cleaned.size() >= maxEntries) break;
    }
    list = std::move(cleaned);
}

int clampInt(int v, int lo, int hi) { return std::clamp(v, lo, hi); }

double clampFinite(double v, double lo, double hi, double fallback) {
    if (!std::isfinite(v)) return fallback;
    return std::clamp(v, lo, hi);
}

} // namespace

void ClientConfig::clamp() {
    openConfigKey = normalizeKeyString(openConfigKey, "Alt+T");
    reloadKey     = normalizeKeyString(reloadKey, "R");
    inspectKey    = normalizeKeyString(inspectKey, "H");
    fireSelectKey = normalizeKeyString(fireSelectKey, "G");
    meleeKey      = normalizeOptionalKeyString(meleeKey, "V");
    zoomKey       = normalizeKeyString(zoomKey, "V");
    unloadKey     = normalizeKeyString(unloadKey, "Alt+R");
    interactKey   = normalizeOptionalKeyString(interactKey, "O");
    crawlKey      = normalizeOptionalKeyString(crawlKey, "C");
    refitKey      = normalizeKeyString(refitKey, "Z");

    gunLodRenderDistance            = std::max(0, gunLodRenderDistance);
    bulletHoleParticleLife          = std::max(0, bulletHoleParticleLife);
    bulletHoleParticleFadeThreshold = clampFinite(bulletHoleParticleFadeThreshold, 0.0, 1.0, 0.98);
    hitParticleMaxDistance          = std::max(0, hitParticleMaxDistance);
    crosshairType                   = hud::crosshairType(crosshairType);
    hitMarketStartPosition          = clampFinite(hitMarketStartPosition, -1024.0, 1024.0, 4.0);
    killAmountDurationSecond        = clampFinite(killAmountDurationSecond, 0.1, 60.0, 3.0);
    targetRenderDistance            = std::max(0, targetRenderDistance);
    damageCounterResetTime          = std::max(10, damageCounterResetTime);
    gunHurtBobMultiplier            = clampFinite(gunHurtBobMultiplier, 0.0, 2.0, 0.1);
    ocularInflate                   = clampFinite(ocularInflate, 0.0, 0.1, 0.0005);

    hitSoundConcurrencyLimit           = clampInt(hitSoundConcurrencyLimit, 0, 128);
    defaultSoundConcurrencyLimit       = clampInt(defaultSoundConcurrencyLimit, 0, 128);
    highFrequencySoundConcurrencyLimit = clampInt(highFrequencySoundConcurrencyLimit, 0, 128);

    screenDistanceCoefficient     = clampFinite(screenDistanceCoefficient, 0.0, 3.0, 1.33);
    zoomSensitivityBaseMultiplier = clampFinite(zoomSensitivityBaseMultiplier, 0.0, 2.0, 1.0);
    sanitizeStringList(interactKeyWhitelistBlocks);
    sanitizeStringList(interactKeyBlacklistBlocks);
    sanitizeStringList(interactKeyWhitelistEntities);
    sanitizeStringList(interactKeyBlacklistEntities);
}

void ServerGameplayConfig::clamp() {
    defaultGunFireSoundDistance            = clampInt(defaultGunFireSoundDistance, 0, 1024);
    defaultGunSilenceSoundDistance         = clampInt(defaultGunSilenceSoundDistance, 0, 1024);
    defaultGunOtherSoundDistance           = clampInt(defaultGunOtherSoundDistance, 0, 1024);
    defaultGunSoundNeutralMobAngerDistance = clampInt(defaultGunSoundNeutralMobAngerDistance, 0, 64);
    defaultGunSoundHostileMobAngerDistance = clampInt(defaultGunSoundHostileMobAngerDistance, 0, 64);

    explosiveAmmoVisibleDistance  = clampInt(explosiveAmmoVisibleDistance, 0, 1024);
    sanitizeStringList(passThroughBlocks);
    sanitizeStringList(destroyBlocks);
    destroyBlockHardnessThreshold = clampFinite(destroyBlockHardnessThreshold, 0.0, 1000.0, 1.0);
    sanitizeStringList(bulletDamageIgnoreList);
    globalBulletSpeedModifier     = clampFinite(globalBulletSpeedModifier, 0.01, 20.0, 2.0);

    targetSoundDistance          = clampInt(targetSoundDistance, 0, 1024);
    serverHitboxOffset           = clampFinite(serverHitboxOffset, -64.0, 64.0, 3.0);
    serverHitboxLatencyMaxSaveMs = clampFinite(serverHitboxLatencyMaxSaveMs, 250.0, 10000.0, 1000.0);

    sanitizeStringList(interactKeyWhitelistBlocks);
    sanitizeStringList(interactKeyBlacklistBlocks);
    sanitizeStringList(interactKeyWhitelistEntities);
    sanitizeStringList(interactKeyBlacklistEntities);
    sanitizeStringList(gunPegboardWhitelistItems);
    sanitizeStringList(gunPegboardBlacklistItems);
    damageBaseMultiplier             = clampFinite(damageBaseMultiplier, 0.0, 100.0, 1.0);
    armorIgnoreBaseMultiplier        = clampFinite(armorIgnoreBaseMultiplier, 0.0, 100.0, 1.0);
    headShotBaseMultiplier           = clampFinite(headShotBaseMultiplier, 0.0, 100.0, 1.0);
    weightSpeedMultiplier            = clampFinite(weightSpeedMultiplier, -1.0, 10.0, 0.015);
    ammoBoxStackSize                 = clampInt(ammoBoxStackSize, 1, 64);
    crawlMaxUpAngle                  = clampFinite(crawlMaxUpAngle, 0.0, 90.0, 45.0);
    crawlMaxDownAngle                = clampFinite(crawlMaxDownAngle, 0.0, 90.0, 30.0);
    bulletHitBlockEffectSendDistance = clampInt(bulletHitBlockEffectSendDistance, 0, 1024);
}

nlohmann::json toJson(ClientConfig const& c) {
    ClientConfig cfg = c;
    cfg.clamp();
    return nlohmann::json{
        {"version", 1},
        {"hold_to_aim", cfg.holdToAim},
        {"hold_to_crawl", cfg.holdToCrawl},
        {"auto_reload", cfg.autoReload},
        {"open_config_key", cfg.openConfigKey},
        {"reload_key", cfg.reloadKey},
        {"inspect_key", cfg.inspectKey},
        {"fire_select_key", cfg.fireSelectKey},
        {"melee_key", cfg.meleeKey},
        {"zoom_key", cfg.zoomKey},
        {"unload_key", cfg.unloadKey},
        {"interact_key", cfg.interactKey},
        {"crawl_key", cfg.crawlKey},
        {"refit_key", cfg.refitKey},
        {"enable_laser_fadeout", cfg.enableLaserFadeOut},
        {"render_muzzle_smoke", cfg.renderMuzzleSmoke},
        {"disable_third_person_offhand_and_hotbar_gun_render", cfg.disableThirdPersonOffhandAndHotbarGunRender},
        {"gun_lod_render_distance", cfg.gunLodRenderDistance},
        {"bullet_hole_particle_life", cfg.bulletHoleParticleLife},
        {"bullet_hole_particle_fade_threshold", cfg.bulletHoleParticleFadeThreshold},
        {"hit_particle_enable", cfg.hitParticleEnable},
        {"hit_extra_particle_enable", cfg.hitExtraParticleEnable},
        {"hit_particle_max_distance", cfg.hitParticleMaxDistance},
        {"crosshair_type", cfg.crosshairType},
        {"hit_market_start_position", cfg.hitMarketStartPosition},
        {"head_shot_debug_hitbox", cfg.headShotDebugHitbox},
        {"gun_hud_enable", cfg.gunHudEnable},
        {"kill_amount_enable", cfg.killAmountEnable},
        {"kill_amount_duration_second", cfg.killAmountDurationSecond},
        {"target_render_distance", cfg.targetRenderDistance},
        {"first_person_bullet_tracer_enable", cfg.firstPersonBulletTracerEnable},
        {"disable_interact_hud_text", cfg.disableInteractHudText},
        {"auto_select_gun_smith_table_filter", cfg.autoSelectGunSmithTableFilter},
        {"render_creative_pack_sidebar", cfg.renderCreativePackSidebar},
        {"damage_counter_reset_time", cfg.damageCounterResetTime},
        {"disable_movement_attribute_fov", cfg.disableMovementAttributeFov},
        {"gun_hurt_bob_multiplier", cfg.gunHurtBobMultiplier},
        {"enable_tacz_id_in_tooltip", cfg.enableTaczIdInTooltip},
        {"enable_block_entity_translucent", cfg.enableBlockEntityTranslucent},
        {"enable_experimental_display_gun_vbo", cfg.enableExperimentalDisplayGunVbo},
        {"enable_static_item_gun_vbo", cfg.enableStaticItemGunVbo},
        {"enable_experimental_scope_lens", cfg.enableExperimentalScopeLens},
        {"enable_scope_thermal", cfg.enableScopeThermal},
        {"enable_ocular_inflate", cfg.enableOcularInflate},
        {"ocular_inflate", cfg.ocularInflate},
        {"enable_lazy_client_asset_load", cfg.enableLazyClientAssetLoad},
        {"hit_sound_concurrency_limit", cfg.hitSoundConcurrencyLimit},
        {"default_sound_concurrency_limit", cfg.defaultSoundConcurrencyLimit},
        {"high_frequency_sound_concurrency_limit", cfg.highFrequencySoundConcurrencyLimit},
        {"first_person_animation_sound_tracking", cfg.firstPersonAnimationSoundTracking},
        {"screen_distance_coefficient", cfg.screenDistanceCoefficient},
        {"zoom_sensitivity_base_multiplier", cfg.zoomSensitivityBaseMultiplier},
        {"interact_key_whitelist_blocks", cfg.interactKeyWhitelistBlocks},
        {"interact_key_blacklist_blocks", cfg.interactKeyBlacklistBlocks},
        {"interact_key_whitelist_entities", cfg.interactKeyWhitelistEntities},
        {"interact_key_blacklist_entities", cfg.interactKeyBlacklistEntities},
    };
}

ClientConfig clientConfigFromJson(nlohmann::json const& j) {
    ClientConfig cfg;
    if (!j.is_object()) return cfg;
    readBool(j, "hold_to_aim", cfg.holdToAim);
    readBool(j, "hold_to_crawl", cfg.holdToCrawl);
    readBool(j, "auto_reload", cfg.autoReload);

    readString(j, "open_config_key", cfg.openConfigKey);
    readString(j, "reload_key", cfg.reloadKey);
    readString(j, "inspect_key", cfg.inspectKey);
    readString(j, "fire_select_key", cfg.fireSelectKey);
    readString(j, "melee_key", cfg.meleeKey);
    readString(j, "zoom_key", cfg.zoomKey);
    readString(j, "unload_key", cfg.unloadKey);
    readString(j, "interact_key", cfg.interactKey);
    readString(j, "crawl_key", cfg.crawlKey);
    readString(j, "refit_key", cfg.refitKey);

    readBool(j, "enable_laser_fadeout", cfg.enableLaserFadeOut);
    readBool(j, "render_muzzle_smoke", cfg.renderMuzzleSmoke);
    readBool(j, "disable_third_person_offhand_and_hotbar_gun_render", cfg.disableThirdPersonOffhandAndHotbarGunRender);
    readInt(j, "gun_lod_render_distance", cfg.gunLodRenderDistance);
    readInt(j, "bullet_hole_particle_life", cfg.bulletHoleParticleLife);
    readDouble(j, "bullet_hole_particle_fade_threshold", cfg.bulletHoleParticleFadeThreshold);
    readBool(j, "hit_particle_enable", cfg.hitParticleEnable);
    readBool(j, "hit_extra_particle_enable", cfg.hitExtraParticleEnable);
    readInt(j, "hit_particle_max_distance", cfg.hitParticleMaxDistance);
    readString(j, "crosshair_type", cfg.crosshairType);
    readDouble(j, "hit_market_start_position", cfg.hitMarketStartPosition);
    readBool(j, "head_shot_debug_hitbox", cfg.headShotDebugHitbox);
    readBool(j, "gun_hud_enable", cfg.gunHudEnable);
    readBool(j, "kill_amount_enable", cfg.killAmountEnable);
    readDouble(j, "kill_amount_duration_second", cfg.killAmountDurationSecond);
    readInt(j, "target_render_distance", cfg.targetRenderDistance);
    readBool(j, "first_person_bullet_tracer_enable", cfg.firstPersonBulletTracerEnable);
    readBool(j, "disable_interact_hud_text", cfg.disableInteractHudText);
    readBool(j, "auto_select_gun_smith_table_filter", cfg.autoSelectGunSmithTableFilter);
    readBool(j, "render_creative_pack_sidebar", cfg.renderCreativePackSidebar);
    readInt(j, "damage_counter_reset_time", cfg.damageCounterResetTime);
    readBool(j, "disable_movement_attribute_fov", cfg.disableMovementAttributeFov);
    readDouble(j, "gun_hurt_bob_multiplier", cfg.gunHurtBobMultiplier);
    readBool(j, "enable_tacz_id_in_tooltip", cfg.enableTaczIdInTooltip);
    readBool(j, "enable_block_entity_translucent", cfg.enableBlockEntityTranslucent);
    readBool(j, "enable_experimental_display_gun_vbo", cfg.enableExperimentalDisplayGunVbo);
    readBool(j, "enable_static_item_gun_vbo", cfg.enableStaticItemGunVbo);
    readBool(j, "enable_experimental_scope_lens", cfg.enableExperimentalScopeLens);
    readBool(j, "enable_scope_thermal", cfg.enableScopeThermal);
    readBool(j, "enable_ocular_inflate", cfg.enableOcularInflate);
    readDouble(j, "ocular_inflate", cfg.ocularInflate);

    readBool(j, "enable_lazy_client_asset_load", cfg.enableLazyClientAssetLoad);

    readInt(j, "hit_sound_concurrency_limit", cfg.hitSoundConcurrencyLimit);
    readInt(j, "default_sound_concurrency_limit", cfg.defaultSoundConcurrencyLimit);
    readInt(j, "high_frequency_sound_concurrency_limit", cfg.highFrequencySoundConcurrencyLimit);
    readBool(j, "first_person_animation_sound_tracking", cfg.firstPersonAnimationSoundTracking);

    readDouble(j, "screen_distance_coefficient", cfg.screenDistanceCoefficient);
    readDouble(j, "zoom_sensitivity_base_multiplier", cfg.zoomSensitivityBaseMultiplier);

    readStringArray(j, "interact_key_whitelist_blocks", cfg.interactKeyWhitelistBlocks);
    readStringArray(j, "interact_key_blacklist_blocks", cfg.interactKeyBlacklistBlocks);
    readStringArray(j, "interact_key_whitelist_entities", cfg.interactKeyWhitelistEntities);
    readStringArray(j, "interact_key_blacklist_entities", cfg.interactKeyBlacklistEntities);

    cfg.clamp();
    return cfg;
}

nlohmann::json toJson(ServerGameplayConfig const& c) {
    ServerGameplayConfig cfg = c;
    cfg.clamp();
    return nlohmann::json{
        {"version", 1},
        {"default_gun_fire_sound_distance", cfg.defaultGunFireSoundDistance},
        {"default_gun_silence_sound_distance", cfg.defaultGunSilenceSoundDistance},
        {"default_gun_other_sound_distance", cfg.defaultGunOtherSoundDistance},
        {"enable_gun_sound_anger", cfg.enableGunSoundAnger},
        {"default_gun_sound_neutral_mob_anger_distance", cfg.defaultGunSoundNeutralMobAngerDistance},
        {"default_gun_sound_hostile_mob_anger_distance", cfg.defaultGunSoundHostileMobAngerDistance},
        {"creative_player_consume_ammo", cfg.creativePlayerConsumeAmmo},
        {"auto_reload_when_respawn", cfg.autoReloadWhenRespawn},
        {"explosive_ammo_destroys_block", cfg.explosiveAmmoDestroysBlock},
        {"explosive_ammo_fire", cfg.explosiveAmmoFire},
        {"explosive_ammo_knock_back", cfg.explosiveAmmoKnockBack},
        {"explosive_ammo_visible_distance", cfg.explosiveAmmoVisibleDistance},
        {"pass_through_blocks", cfg.passThroughBlocks},
        {"destroy_glass", cfg.destroyGlass},
        {"destroy_blocks", cfg.destroyBlocks},
        {"destroy_block_hardness_threshold", cfg.destroyBlockHardnessThreshold},
        {"ignite_block", cfg.igniteBlock},
        {"ignite_entity", cfg.igniteEntity},
        {"ignore_team_friendly_fire", cfg.ignoreTeamFriendlyFire},
        {"enable_bullet_damage_ignore_list", cfg.enableBulletDamageIgnoreList},
        {"bullet_damage_ignore_list", cfg.bulletDamageIgnoreList},
        {"global_bullet_speed_modifier", cfg.globalBulletSpeedModifier},
        {"default_pack_debug", cfg.defaultPackDebug},
        {"target_sound_distance", cfg.targetSoundDistance},
        {"server_hitbox_offset", cfg.serverHitboxOffset},
        {"server_hitbox_latency_fix", cfg.serverHitboxLatencyFix},
        {"server_hitbox_latency_max_save_ms", cfg.serverHitboxLatencyMaxSaveMs},
        {"interact_key_whitelist_blocks", cfg.interactKeyWhitelistBlocks},
        {"interact_key_blacklist_blocks", cfg.interactKeyBlacklistBlocks},
        {"interact_key_whitelist_entities", cfg.interactKeyWhitelistEntities},
        {"interact_key_blacklist_entities", cfg.interactKeyBlacklistEntities},
        {"gun_pegboard_whitelist_items", cfg.gunPegboardWhitelistItems},
        {"gun_pegboard_blacklist_items", cfg.gunPegboardBlacklistItems},
        {"damage_base_multiplier", cfg.damageBaseMultiplier},
        {"armor_ignore_base_multiplier", cfg.armorIgnoreBaseMultiplier},
        {"head_shot_base_multiplier", cfg.headShotBaseMultiplier},
        {"weight_speed_multiplier", cfg.weightSpeedMultiplier},
        {"ammo_box_stack_size", cfg.ammoBoxStackSize},
        {"enable_crawl", cfg.enableCrawl},
        {"enable_crawl_without_gun", cfg.enableCrawlWithoutGun},
        {"crawl_max_up_angle", cfg.crawlMaxUpAngle},
        {"crawl_max_down_angle", cfg.crawlMaxDownAngle},
        {"use_hip_fire_inaccuracy_while_airborne", cfg.useHipFireInaccuracyWhileAirborne},
        {"enable_default_gun_smith_table_filter", cfg.enableDefaultGunSmithTableFilter},
        {"bullet_hit_block_effect_send_distance", cfg.bulletHitBlockEffectSendDistance},
        {"server_shoot_network_check", cfg.serverShootNetworkCheck},
        {"server_shoot_cooldown_check", cfg.serverShootCooldownCheck},
        {"debug_mode", cfg.debugMode},
    };
}

ServerGameplayConfig serverConfigFromJson(nlohmann::json const& j) {
    ServerGameplayConfig cfg;
    if (!j.is_object()) return cfg;
    readInt(j, "default_gun_fire_sound_distance", cfg.defaultGunFireSoundDistance);
    readInt(j, "default_gun_silence_sound_distance", cfg.defaultGunSilenceSoundDistance);
    readInt(j, "default_gun_other_sound_distance", cfg.defaultGunOtherSoundDistance);
    readBool(j, "enable_gun_sound_anger", cfg.enableGunSoundAnger);
    readInt(j, "default_gun_sound_neutral_mob_anger_distance", cfg.defaultGunSoundNeutralMobAngerDistance);
    readInt(j, "default_gun_sound_hostile_mob_anger_distance", cfg.defaultGunSoundHostileMobAngerDistance);
    readBool(j, "creative_player_consume_ammo", cfg.creativePlayerConsumeAmmo);
    readBool(j, "auto_reload_when_respawn", cfg.autoReloadWhenRespawn);

    readBool(j, "explosive_ammo_destroys_block", cfg.explosiveAmmoDestroysBlock);
    readBool(j, "explosive_ammo_fire", cfg.explosiveAmmoFire);
    readBool(j, "explosive_ammo_knock_back", cfg.explosiveAmmoKnockBack);
    readInt(j, "explosive_ammo_visible_distance", cfg.explosiveAmmoVisibleDistance);
    readStringArray(j, "pass_through_blocks", cfg.passThroughBlocks);
    readBool(j, "destroy_glass", cfg.destroyGlass);
    readStringArray(j, "destroy_blocks", cfg.destroyBlocks);
    readDouble(j, "destroy_block_hardness_threshold", cfg.destroyBlockHardnessThreshold);
    readBool(j, "ignite_block", cfg.igniteBlock);
    readBool(j, "ignite_entity", cfg.igniteEntity);
    readBool(j, "ignore_team_friendly_fire", cfg.ignoreTeamFriendlyFire);
    readBool(j, "enable_bullet_damage_ignore_list", cfg.enableBulletDamageIgnoreList);
    readStringArray(j, "bullet_damage_ignore_list", cfg.bulletDamageIgnoreList);
    readDouble(j, "global_bullet_speed_modifier", cfg.globalBulletSpeedModifier);

    readBool(j, "default_pack_debug", cfg.defaultPackDebug);
    readInt(j, "target_sound_distance", cfg.targetSoundDistance);
    readDouble(j, "server_hitbox_offset", cfg.serverHitboxOffset);
    readBool(j, "server_hitbox_latency_fix", cfg.serverHitboxLatencyFix);
    readDouble(j, "server_hitbox_latency_max_save_ms", cfg.serverHitboxLatencyMaxSaveMs);

    readStringArray(j, "interact_key_whitelist_blocks", cfg.interactKeyWhitelistBlocks);
    readStringArray(j, "interact_key_blacklist_blocks", cfg.interactKeyBlacklistBlocks);
    readStringArray(j, "interact_key_whitelist_entities", cfg.interactKeyWhitelistEntities);
    readStringArray(j, "interact_key_blacklist_entities", cfg.interactKeyBlacklistEntities);
    readStringArray(j, "gun_pegboard_whitelist_items", cfg.gunPegboardWhitelistItems);
    readStringArray(j, "gun_pegboard_blacklist_items", cfg.gunPegboardBlacklistItems);
    readDouble(j, "damage_base_multiplier", cfg.damageBaseMultiplier);
    readDouble(j, "armor_ignore_base_multiplier", cfg.armorIgnoreBaseMultiplier);
    readDouble(j, "head_shot_base_multiplier", cfg.headShotBaseMultiplier);
    readDouble(j, "weight_speed_multiplier", cfg.weightSpeedMultiplier);
    readInt(j, "ammo_box_stack_size", cfg.ammoBoxStackSize);
    readBool(j, "enable_crawl", cfg.enableCrawl);
    readBool(j, "enable_crawl_without_gun", cfg.enableCrawlWithoutGun);
    readDouble(j, "crawl_max_up_angle", cfg.crawlMaxUpAngle);
    readDouble(j, "crawl_max_down_angle", cfg.crawlMaxDownAngle);
    readBool(j, "use_hip_fire_inaccuracy_while_airborne", cfg.useHipFireInaccuracyWhileAirborne);
    readBool(j, "enable_default_gun_smith_table_filter", cfg.enableDefaultGunSmithTableFilter);
    readInt(j, "bullet_hit_block_effect_send_distance", cfg.bulletHitBlockEffectSendDistance);
    readBool(j, "server_shoot_network_check", cfg.serverShootNetworkCheck);
    readBool(j, "server_shoot_cooldown_check", cfg.serverShootCooldownCheck);
    readBool(j, "debug_mode", cfg.debugMode);

    cfg.clamp();
    return cfg;
}

std::string encodeJson(ClientConfig const& cfg) { return toJson(cfg).dump(); }
std::string encodeJson(ServerGameplayConfig const& cfg) { return toJson(cfg).dump(); }

std::optional<ClientConfig> decodeClientConfig(std::string_view text) {
    auto parsed = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;
    return clientConfigFromJson(parsed);
}

std::optional<ServerGameplayConfig> decodeServerConfig(std::string_view text) {
    auto parsed = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;
    return serverConfigFromJson(parsed);
}

void mergeLegacyAimJson(ClientConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readBool(j, "hold_to_aim", cfg.holdToAim);
    readDouble(j, "screen_distance_coefficient", cfg.screenDistanceCoefficient);
    readDouble(j, "zoom_sensitivity_base_multiplier", cfg.zoomSensitivityBaseMultiplier);
    readString(j, "unloadKey", cfg.unloadKey);
    readString(j, "meleeKey", cfg.meleeKey);
    readString(j, "interactKey", cfg.interactKey);
    readBool(j, "disableInteractHudText", cfg.disableInteractHudText);
    readStringArray(j, "interactKeyWhitelistBlocks", cfg.interactKeyWhitelistBlocks);
    readStringArray(j, "interactKeyBlacklistBlocks", cfg.interactKeyBlacklistBlocks);
    readStringArray(j, "interactKeyWhitelistEntities", cfg.interactKeyWhitelistEntities);
    readStringArray(j, "interactKeyBlacklistEntities", cfg.interactKeyBlacklistEntities);
    cfg.clamp();
}

void mergeLegacyRenderJson(ClientConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readInt(j, "bullet_hole_particle_life", cfg.bulletHoleParticleLife);
    readDouble(j, "bullet_hole_particle_fade_threshold", cfg.bulletHoleParticleFadeThreshold);
    readBool(j, "hit_particle_enable", cfg.hitParticleEnable);
    readBool(j, "hit_extra_particle_enable", cfg.hitExtraParticleEnable);
    readInt(j, "hit_particle_max_distance", cfg.hitParticleMaxDistance);
    readBool(j, "enable_ocular_inflate", cfg.enableOcularInflate);
    readDouble(j, "ocular_inflate", cfg.ocularInflate);
    cfg.clamp();
}

void mergeLegacyHudJson(ClientConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readString(j, "crosshair_type", cfg.crosshairType);
    readBool(j, "kill_amount_enable", cfg.killAmountEnable);
    readDouble(j, "kill_amount_duration_second", cfg.killAmountDurationSecond);
    cfg.clamp();
}

void mergeLegacyCrawlClientJson(ClientConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readBool(j, "holdToCrawl", cfg.holdToCrawl);
    readString(j, "crawlKey", cfg.crawlKey);
    cfg.clamp();
}

void mergeLegacyCrawlServerJson(ServerGameplayConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readBool(j, "enableCrawl", cfg.enableCrawl);
    readBool(j, "enableCrawlWithoutGun", cfg.enableCrawlWithoutGun);
    cfg.clamp();
}

void mergeLegacyWorkbenchJson(ServerGameplayConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readBool(j, "enable_table_filter", cfg.enableDefaultGunSmithTableFilter);
    cfg.clamp();
}

void mergeLegacyServerConfigJson(ServerGameplayConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readBool(j, "server_shoot_network_check", cfg.serverShootNetworkCheck);
    readBool(j, "server_shoot_cooldown_check", cfg.serverShootCooldownCheck);
    cfg.clamp();
}

void mergeLegacyPreloadJson(ServerGameplayConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readBool(j, "override", cfg.defaultPackDebug);
    cfg.clamp();
}

void mergeLegacyClientInteractLists(ServerGameplayConfig& cfg, nlohmann::json const& j) {
    if (!j.is_object()) return;
    readStringArray(j, "interactKeyWhitelistBlocks", cfg.interactKeyWhitelistBlocks);
    readStringArray(j, "interactKeyBlacklistBlocks", cfg.interactKeyBlacklistBlocks);
    readStringArray(j, "interactKeyWhitelistEntities", cfg.interactKeyWhitelistEntities);
    readStringArray(j, "interactKeyBlacklistEntities", cfg.interactKeyBlacklistEntities);
    readStringArray(j, "interact_key_whitelist_blocks", cfg.interactKeyWhitelistBlocks);
    readStringArray(j, "interact_key_blacklist_blocks", cfg.interactKeyBlacklistBlocks);
    readStringArray(j, "interact_key_whitelist_entities", cfg.interactKeyWhitelistEntities);
    readStringArray(j, "interact_key_blacklist_entities", cfg.interactKeyBlacklistEntities);
    cfg.clamp();
}

} // namespace tacz::model::config
