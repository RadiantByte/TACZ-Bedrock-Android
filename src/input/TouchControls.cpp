#include "TouchControls.hpp"

#include "TaczBuiltinAssets.h"
#include "gun/LaserColor.h"
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>
#include <nlohmann/json.hpp>
#include <stb_image.h>
#include <zlib.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

namespace tacz::android {
namespace {

int resolveLaserColorOverrideRgb(const std::string& preset, float hue) {
    if (preset == "red")    return 0xFF1A1A;
    if (preset == "green")  return 0x22FF44;
    if (preset == "blue")   return 0x2277FF;
    if (preset == "cyan")   return 0x00F0FF;
    if (preset == "gold")   return 0xFFBB00;
    if (preset == "violet") return 0xB833FF;
    if (preset == "pink")   return 0xFF33AA;
    if (preset == "white")  return 0xFFFFFF;
    if (preset == "custom") {
        const float h = static_cast<float>(tacz::gun::laser::sliderValue(std::clamp(hue, 0.0f, 1.0f)));
        return tacz::gun::laser::hsbToRgb(h, 1.0f, 1.0f) & 0xFFFFFF;
    }
    return -1;
}

std::string sanitizeLaserPreset(std::string_view v) {
    if (v == "red" || v == "green" || v == "blue" || v == "cyan" ||
        v == "gold" || v == "violet" || v == "pink" || v == "white" || v == "custom") {
        return std::string(v);
    }
    return "default";
}

constexpr const char* kButtonIds[] = {
    "tacz.fire",
    "tacz.aim",
    "tacz.reload",
    "tacz.mode",
    "tacz.inspect",
    "tacz.refit",
    "tacz.melee",
    "tacz.crawl",
};

constexpr uint32_t kTransparentBtnColor = 0x01000000u;

uint32_t scaleArgbAlpha(uint32_t argb, float opacity) {
    const float op = std::clamp(opacity, 0.15f, 1.0f);
    const uint32_t a = (argb >> 24) & 0xFFu;
    const uint32_t na = static_cast<uint32_t>(std::clamp(std::round(static_cast<float>(a) * op), 1.0f, 255.0f));
    return (na << 24) | (argb & 0x00FFFFFFu);
}

void appendBe32(std::vector<unsigned char>& out, uint32_t v) {
    out.push_back(static_cast<unsigned char>((v >> 24) & 0xFFu));
    out.push_back(static_cast<unsigned char>((v >> 16) & 0xFFu));
    out.push_back(static_cast<unsigned char>((v >> 8) & 0xFFu));
    out.push_back(static_cast<unsigned char>(v & 0xFFu));
}

void appendPngChunk(std::vector<unsigned char>& out, const char type[4], const unsigned char* data, size_t len) {
    appendBe32(out, static_cast<uint32_t>(len));
    const size_t typePos = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0 && data) out.insert(out.end(), data, data + len);
    uLong crc = ::crc32(0L, Z_NULL, 0);
    crc = ::crc32(crc, out.data() + typePos, static_cast<uInt>(4 + len));
    appendBe32(out, static_cast<uint32_t>(crc));
}

void buildOpacityButtonPng(const unsigned char* srcData, size_t srcSize, float opacity,
                           std::vector<unsigned char>& dst) {
    dst.clear();
    if (!srcData || srcSize == 0) return;
    const float op = std::clamp(opacity, 0.15f, 1.0f);
    if (op >= 0.995f) {
        dst.assign(srcData, srcData + srcSize);
        return;
    }

    int w = 0, h = 0, ch = 0;
    stbi_uc* rgba = stbi_load_from_memory(srcData, static_cast<int>(srcSize), &w, &h, &ch, 4);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) stbi_image_free(rgba);
        dst.assign(srcData, srcData + srcSize);
        return;
    }

    int ow = w, oh = h;
    std::vector<unsigned char> raw;
    if (w == 512 && h == 512) {
        ow = 256;
        oh = 256;
        raw.resize(static_cast<size_t>(oh) * (1u + static_cast<size_t>(ow) * 4u));
        for (int y = 0; y < oh; ++y) {
            unsigned char* row = raw.data() + static_cast<size_t>(y) * (1u + static_cast<size_t>(ow) * 4u);
            row[0] = 0;
            const stbi_uc* s0 = rgba + static_cast<size_t>(y * 2) * static_cast<size_t>(w) * 4u;
            const stbi_uc* s1 = s0 + static_cast<size_t>(w) * 4u;
            for (int x = 0; x < ow; ++x) {
                const int sx = x * 8;
                const int aSum = s0[sx + 3] + s0[sx + 7] + s1[sx + 3] + s1[sx + 7];
                if (aSum == 0) {
                    row[1 + x * 4 + 0] = 0;
                    row[1 + x * 4 + 1] = 0;
                    row[1 + x * 4 + 2] = 0;
                    row[1 + x * 4 + 3] = 0;
                } else {
                    row[1 + x * 4 + 0] = static_cast<unsigned char>((s0[sx + 0] * s0[sx + 3] + s0[sx + 4] * s0[sx + 7] + s1[sx + 0] * s1[sx + 3] + s1[sx + 4] * s1[sx + 7]) / aSum);
                    row[1 + x * 4 + 1] = static_cast<unsigned char>((s0[sx + 1] * s0[sx + 3] + s0[sx + 5] * s0[sx + 7] + s1[sx + 1] * s1[sx + 3] + s1[sx + 5] * s1[sx + 7]) / aSum);
                    row[1 + x * 4 + 2] = static_cast<unsigned char>((s0[sx + 2] * s0[sx + 3] + s0[sx + 6] * s0[sx + 7] + s1[sx + 2] * s1[sx + 3] + s1[sx + 6] * s1[sx + 7]) / aSum);
                    row[1 + x * 4 + 3] = static_cast<unsigned char>(std::clamp(std::round((static_cast<float>(aSum) * 0.25f) * op), 0.0f, 255.0f));
                }
            }
        }
    } else {
        raw.resize(static_cast<size_t>(oh) * (1u + static_cast<size_t>(ow) * 4u));
        for (int y = 0; y < oh; ++y) {
            unsigned char* row = raw.data() + static_cast<size_t>(y) * (1u + static_cast<size_t>(ow) * 4u);
            row[0] = 0;
            const stbi_uc* src = rgba + static_cast<size_t>(y) * static_cast<size_t>(ow) * 4u;
            for (int x = 0; x < ow; ++x) {
                row[1 + x * 4 + 0] = src[x * 4 + 0];
                row[1 + x * 4 + 1] = src[x * 4 + 1];
                row[1 + x * 4 + 2] = src[x * 4 + 2];
                row[1 + x * 4 + 3] = static_cast<unsigned char>(std::clamp(std::round(static_cast<float>(src[x * 4 + 3]) * op), 0.0f, 255.0f));
            }
        }
    }
    stbi_image_free(rgba);

    uLongf compBound = ::compressBound(static_cast<uLong>(raw.size()));
    std::vector<unsigned char> comp(compBound);
    if (::compress2(comp.data(), &compBound, raw.data(), static_cast<uLong>(raw.size()), Z_BEST_SPEED) != Z_OK) {
        dst.assign(srcData, srcData + srcSize);
        return;
    }

    static constexpr unsigned char kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    dst.reserve(64 + compBound);
    dst.insert(dst.end(), kPngSig, kPngSig + 8);

    std::vector<unsigned char> ihdr;
    ihdr.reserve(13);
    appendBe32(ihdr, static_cast<uint32_t>(ow));
    appendBe32(ihdr, static_cast<uint32_t>(oh));
    ihdr.push_back(8);
    ihdr.push_back(6);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    appendPngChunk(dst, "IHDR", ihdr.data(), ihdr.size());
    appendPngChunk(dst, "IDAT", comp.data(), static_cast<size_t>(compBound));
    appendPngChunk(dst, "IEND", nullptr, 0);
}

const tacz::pack::builtin::Image* findButtonPng(const char* stem) {
    if (!stem) return nullptr;
    for (const auto& img : tacz::pack::builtin::buttonIcons) {
        if (std::strcmp(img.path, stem) == 0) {
            return &img;
        }
    }
    return nullptr;
}

bool registerMinecraftButton(
    const char* buttonId,
    const char* moduleId,
    const std::string& modId,
    const char* displayName,
    const char* label,
    pl::modmenu::ButtonBehavior behavior,
    float scale,
    float opacity,
    const char* normalPngStem,
    const char* pressedPngStem,
    std::function<void(std::string_view, pl::modmenu::ButtonEvent, float)> onEvent
) {
    pl::modmenu::ButtonInfo info{};
    info.buttonId = buttonId;
    info.moduleId = moduleId;
    info.displayName = displayName;
    info.modId = modId;
    info.label = label;
    info.behavior = behavior;
    info.defaultVisible = true;
    info.stylePreset = pl::modmenu::ButtonStylePreset::Keycap;
    info.normalBgColor = kTransparentBtnColor;
    info.activeBgColor = kTransparentBtnColor;
    info.borderColor = kTransparentBtnColor;
    info.textColor = scaleArgbAlpha(0xFFFFFFFFu, opacity);
    info.activeTextColor = scaleArgbAlpha(0xFFFFFFFFu, opacity);
    info.widthScale = scale;
    info.heightScale = scale;
    info.iconFormat = pl::modmenu::ButtonIconFormat::Png;
    info.hideLabelWhenIconPresent = true;
    if (const auto* norm = findButtonPng(normalPngStem); norm && norm->data && norm->size > 0) {
        buildOpacityButtonPng(norm->data, norm->size, opacity, info.iconData);
    }
    if (const auto* pres = findButtonPng(pressedPngStem); pres && pres->data && pres->size > 0) {
        buildOpacityButtonPng(pres->data, pres->size, opacity, info.activeIconData);
    }
    info.onEvent = std::move(onEvent);
    return pl::modmenu::registerButton(info);
}

bool parseBool(std::string_view v) {
    return v == "true" || v == "1" || v == "on" || v == "yes";
}

float parseFloat(std::string_view v, float fallback, float lo, float hi) {
    std::string tmp(v);
    char* end = nullptr;
    const float val = std::strtof(tmp.c_str(), &end);
    if (end == tmp.c_str() || !std::isfinite(val)) return fallback;
    return std::clamp(val, lo, hi);
}

int parseInt(std::string_view v, int fallback, int lo, int hi) {
    std::string tmp(v);
    char* end = nullptr;
    const long val = std::strtol(tmp.c_str(), &end, 10);
    if (end == tmp.c_str()) return fallback;
    return static_cast<int>(std::clamp<long>(val, lo, hi));
}

std::string fmtFloat(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.2f", v);
    return b;
}

std::string boolStr(bool v) { return v ? "true" : "false"; }

int thermalChoiceToInt(std::string_view v) {
    if (v == "white_hot") return 1;
    if (v == "black_hot") return 2;
    if (v == "ironbow") return 3;
    if (v == "nvg_green") return 4;
    if (v == "nvg_white") return 5;
    return 0;
}

std::string thermalIntToChoice(int m) {
    switch (m) {
        case 1: return "white_hot";
        case 2: return "black_hot";
        case 3: return "ironbow";
        case 4: return "nvg_green";
        case 5: return "nvg_white";
        default: return "auto";
    }
}

pl::modmenu::ConfigNodeV2 makeToggle(
    std::string key, std::string cat, std::string title, std::string desc, bool cur, bool def = true
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    n.defaultValue = boolStr(def);
    n.currentValue = boolStr(cur);
    n.hasCurrentValue = true;
    return n;
}

pl::modmenu::ConfigNodeV2 makeSliderFloat(
    std::string key, std::string cat, std::string title, std::string desc,
    float cur, float def, float lo, float hi, float step, std::string unit = {}
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::SliderFloat;
    n.defaultValue = fmtFloat(def);
    n.currentValue = fmtFloat(cur);
    n.hasCurrentValue = true;
    n.minValue = fmtFloat(lo);
    n.maxValue = fmtFloat(hi);
    n.step = fmtFloat(step);
    n.unit = std::move(unit);
    return n;
}

pl::modmenu::ConfigNodeV2 makeSliderInt(
    std::string key, std::string cat, std::string title, std::string desc,
    int cur, int def, int lo, int hi, int step, std::string unit = {}
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    n.defaultValue = std::to_string(def);
    n.currentValue = std::to_string(cur);
    n.hasCurrentValue = true;
    n.minValue = std::to_string(lo);
    n.maxValue = std::to_string(hi);
    n.step = std::to_string(step);
    n.unit = std::move(unit);
    return n;
}

pl::modmenu::ConfigNodeV2 makeChoice(
    std::string key, std::string cat, std::string title, std::string desc,
    std::string cur, std::string def,
    std::vector<std::pair<std::string, std::string>> opts
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::Choice;
    n.choiceStyle = pl::modmenu::ConfigChoiceStyleV2::Dropdown;
    n.defaultValue = std::move(def);
    n.currentValue = std::move(cur);
    n.hasCurrentValue = true;
    for (auto& [val, lbl] : opts) {
        pl::modmenu::ConfigOptionV2 o{};
        o.value = std::move(val);
        o.label = std::move(lbl);
        n.options.push_back(std::move(o));
    }
    return n;
}

pl::modmenu::ConfigNodeV2 makeButton(
    std::string key, std::string cat, std::string title, std::string desc
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::Button;
    n.actionValue = "true";
    return n;
}



}

void TouchControls::setConfigPath(const std::filesystem::path& path) {
    mConfigPath = path;
}

void TouchControls::loadConfigFromDisk() {
    if (mConfigPath.empty()) return;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(mConfigPath, ec)) return;
    try {
        std::ifstream f(mConfigPath);
        if (!f) return;
        nlohmann::json j;
        f >> j;
        if (!j.is_object()) return;
        auto gb = [&](const char* k, bool& dst) {
            if (auto it = j.find(k); it != j.end() && it->is_boolean()) dst = it->get<bool>();
        };
        auto gf = [&](const char* k, float& dst, float lo, float hi) {
            if (auto it = j.find(k); it != j.end() && it->is_number()) dst = std::clamp(it->get<float>(), lo, hi);
        };
        auto gi = [&](const char* k, int& dst, int lo, int hi) {
            if (auto it = j.find(k); it != j.end() && it->is_number_integer()) dst = std::clamp(it->get<int>(), lo, hi);
        };
        gb("show_buttons", mButtonsEnabled);
        gb("show_hud", mHudEnabled);
        gb("hold_only", mHoldOnlyHud);
        gb("custom_icons", mCustomIcons);
        gb("render_3d", mRender3D);
        gb("render_arms", mRenderArms);
        gb("sync_arm_skin", mSyncArmSkin);
        gb("dynamic_lighting", mDynamicLighting);
        gb("enable_scope_thermal", mScopeThermal);
        gi("thermal_mode", mThermalModeOverride, 0, 5);
        gb("enable_exp_scope_lens", mExpScopeLens);
        gb("shell_ejection", mShellEjection);
        gb("turn_inertia", mTurnInertia);
        gb("laser_beam", mLaserBeam);
        gb("audio_enabled", mAudioEnabled);
        gb("ads_fov_zoom", mAdsFovZoom);
        gb("camera_recoil", mCameraRecoil);
        gb("ads_low_sens", mAdsLowSens);
        gb("server_ballistics", mServerBallistics);
        gb("fire_drag_look", mCfg.fireDragLook);
        gf("fire_drag_sensitivity", mCfg.fireDragSensitivity, 0.25f, 2.0f);
        gb("aim_toggle", mAimToggle);
        mCfg.holdToAim = !mAimToggle;
        gb("hold_to_crawl", mCfg.holdToCrawl);
        gb("auto_reload", mCfg.autoReload);
        gf("zoom_sens_mult", mCfg.zoomSensitivityMult, 0.10f, 1.50f);
        gf("screen_dist_coeff", mCfg.screenDistanceCoeff, 0.30f, 1.50f);
        gb("kill_amount_enable", mCfg.killAmountEnable);
        gf("kill_amount_duration", mCfg.killAmountDurationSec, 0.5f, 15.0f);
        gb("hit_marker_enable", mCfg.hitMarkerEnable);
        gb("auto_hide_buttons", mCfg.autoHideButtons);
        if (auto it = j.find("crosshair_type"); it != j.end() && it->is_string()) mCfg.crosshairType = it->get<std::string>();
        gb("fp_bullet_tracer", mCfg.fpBulletTracer);
        gi("damage_counter_reset", mCfg.damageCounterResetSec, 1, 30);
        gb("survival_att_lock", mCfg.survivalAttLock);
        gb("creative_consume_ammo", mCfg.creativeConsumeAmmo);
        gb("auto_reload_respawn", mCfg.autoReloadRespawn);
        gb("enable_crawl", mCfg.enableCrawl);
        gb("airborne_inaccuracy", mCfg.airborneInaccuracy);
        gb("destroy_glass", mCfg.destroyGlass);
        gb("explosive_breaks_blocks", mCfg.explosiveBreaksBlocks);
        gb("ignite_block", mCfg.igniteBlock);
        gb("ignite_entity", mCfg.igniteEntity);
        gf("damage_mult", mCfg.damageBaseMult, 0.20f, 5.00f);
        gf("headshot_mult", mCfg.headshotBaseMult, 0.50f, 4.00f);
        gf("armor_ignore_mult", mCfg.armorIgnoreBaseMult, 0.00f, 2.00f);
        gf("bullet_speed_mult", mCfg.bulletSpeedMult, 0.25f, 3.00f);
        gi("sound_alert_dist", mCfg.soundAlertDistance, 0, 128);
        gi("target_sound_dist", mCfg.targetSoundDistance, 16, 256);
        gf("master_volume", mCfg.masterVolume, 0.00f, 1.50f);
        gb("creative_tabs_enabled", mCreativeTabsEnabled);
        gf("ammo_hud_x", mCfg.ammoHudX, -1.0f, 1.0f);
        gf("ammo_hud_y", mCfg.ammoHudY, -1.0f, 1.0f);
        gf("ammo_hud_scale", mCfg.ammoHudScale, 0.50f, 1.80f);
        gf("ammo_hud_opacity", mCfg.ammoHudOpacity, 0.15f, 1.00f);
        gf("refit_hud_x", mCfg.refitHudX, -1.0f, 1.0f);
        gf("refit_hud_y", mCfg.refitHudY, -1.0f, 1.0f);
        gf("refit_hud_scale", mCfg.refitHudScale, 0.60f, 1.50f);
        gf("refit_hud_opacity", mCfg.refitHudOpacity, 0.20f, 1.00f);
        gf("button_opacity", mCfg.buttonOpacity, 0.15f, 1.00f);
        gf("button_scale", mCfg.buttonScale, 0.60f, 1.60f);

        mCfg.btnScale.fill(mCfg.buttonScale);
        mCfg.btnOpacity.fill(mCfg.buttonOpacity);
        if (auto it = j.find("btn_scales"); it != j.end() && it->is_array() && it->size() == 8) {
            mCfg.btnScale = it->get<std::array<float, 8>>();
        }
        if (auto it = j.find("btn_opacities"); it != j.end() && it->is_array() && it->size() == 8) {
            mCfg.btnOpacity = it->get<std::array<float, 8>>();
        }
        if (auto it = j.find("btn_drags"); it != j.end() && it->is_array() && it->size() == 8) {
            mCfg.btnDrag = it->get<std::array<bool, 8>>();
        }
        if (auto it = j.find("btn_drag_sens"); it != j.end() && it->is_array() && it->size() == 8) {
            mCfg.btnDragSens = it->get<std::array<float, 8>>();
        }
        for (size_t i = 0; i < 8; ++i) {
            mCfg.btnScale[i] = std::clamp(mCfg.btnScale[i], 0.60f, 1.60f);
            mCfg.btnOpacity[i] = std::clamp(mCfg.btnOpacity[i], 0.15f, 1.00f);
            mCfg.btnDragSens[i] = std::clamp(mCfg.btnDragSens[i], 0.25f, 2.00f);
        }
        gb("refit_bg_blur", mCfg.refitBgBlur);
        if (auto it = j.find("laser_color"); it != j.end() && it->is_string()) {
            mCfg.laserColorPreset = sanitizeLaserPreset(it->get<std::string>());
        }
        gf("laser_hue", mCfg.laserHue, 0.0f, 1.0f);
        static constexpr const char* kBtnKeys[8] = {
            "btn_fire", "btn_aim", "btn_reload", "btn_mode",
            "btn_inspect", "btn_refit", "btn_melee", "btn_prone"
        };
        for (int i = 0; i < 8; ++i) {
            const std::string kx = std::string(kBtnKeys[i]) + "_x";
            const std::string ky = std::string(kBtnKeys[i]) + "_y";
            gf(kx.c_str(), mCfg.btnX[static_cast<size_t>(i)], -1.0f, 1.0f);
            gf(ky.c_str(), mCfg.btnY[static_cast<size_t>(i)], -1.0f, 1.0f);
        }

        int cfgVer = 0;
        gi("config_ver", cfgVer, 0, 999);
        if (cfgVer < 17) mCfg.explosiveBreaksBlocks = true;
        if (cfgVer < 15) {
            mCfg.autoHideButtons = true;
        }
        mCfg.showButtons = mButtonsEnabled;
        mCfg.hudEditMode = false;
    } catch (...) {}
}

void TouchControls::saveConfigToDisk() const {
    if (mConfigPath.empty()) return;
    try {
        std::error_code ec;
        std::filesystem::create_directories(mConfigPath.parent_path(), ec);
        nlohmann::json j = {
            {"config_ver", 17},
            {"fire_drag_look", mCfg.fireDragLook},
            {"fire_drag_sensitivity", mCfg.fireDragSensitivity},
            {"show_buttons", mButtonsEnabled},
            {"show_hud", mHudEnabled},
            {"hold_only", mHoldOnlyHud},
            {"custom_icons", mCustomIcons},
            {"render_3d", mRender3D},
            {"render_arms", mRenderArms},
            {"sync_arm_skin", mSyncArmSkin},
            {"dynamic_lighting", mDynamicLighting},
            {"enable_scope_thermal", mScopeThermal},
            {"thermal_mode", mThermalModeOverride},
            {"enable_exp_scope_lens", mExpScopeLens},
            {"shell_ejection", mShellEjection},
            {"turn_inertia", mTurnInertia},
            {"laser_beam", mLaserBeam},
            {"audio_enabled", mAudioEnabled},
            {"ads_fov_zoom", mAdsFovZoom},
            {"camera_recoil", mCameraRecoil},
            {"ads_low_sens", mAdsLowSens},
            {"server_ballistics", mServerBallistics},
            {"aim_toggle", mAimToggle},
            {"hold_to_crawl", mCfg.holdToCrawl},
            {"auto_reload", mCfg.autoReload},
            {"zoom_sens_mult", mCfg.zoomSensitivityMult},
            {"screen_dist_coeff", mCfg.screenDistanceCoeff},
            {"kill_amount_enable", mCfg.killAmountEnable},
            {"kill_amount_duration", mCfg.killAmountDurationSec},
            {"hit_marker_enable", mCfg.hitMarkerEnable},
            {"auto_hide_buttons", mCfg.autoHideButtons},
            {"crosshair_type", mCfg.crosshairType},
            {"fp_bullet_tracer", mCfg.fpBulletTracer},
            {"damage_counter_reset", mCfg.damageCounterResetSec},
            {"survival_att_lock", mCfg.survivalAttLock},
            {"creative_consume_ammo", mCfg.creativeConsumeAmmo},
            {"auto_reload_respawn", mCfg.autoReloadRespawn},
            {"enable_crawl", mCfg.enableCrawl},
            {"airborne_inaccuracy", mCfg.airborneInaccuracy},
            {"destroy_glass", mCfg.destroyGlass},
            {"explosive_breaks_blocks", mCfg.explosiveBreaksBlocks},
            {"ignite_block", mCfg.igniteBlock},
            {"ignite_entity", mCfg.igniteEntity},
            {"damage_mult", mCfg.damageBaseMult},
            {"headshot_mult", mCfg.headshotBaseMult},
            {"armor_ignore_mult", mCfg.armorIgnoreBaseMult},
            {"bullet_speed_mult", mCfg.bulletSpeedMult},
            {"sound_alert_dist", mCfg.soundAlertDistance},
            {"target_sound_dist", mCfg.targetSoundDistance},
            {"master_volume", mCfg.masterVolume},
            {"creative_tabs_enabled", mCreativeTabsEnabled},
            {"ammo_hud_x", mCfg.ammoHudX},
            {"ammo_hud_y", mCfg.ammoHudY},
            {"ammo_hud_scale", mCfg.ammoHudScale},
            {"ammo_hud_opacity", mCfg.ammoHudOpacity},
            {"refit_hud_x", mCfg.refitHudX},
            {"refit_hud_y", mCfg.refitHudY},
            {"refit_hud_scale", mCfg.refitHudScale},
            {"refit_hud_opacity", mCfg.refitHudOpacity},
            {"button_opacity", mCfg.buttonOpacity},
            {"button_scale", mCfg.buttonScale},
            {"btn_scales", mCfg.btnScale},
            {"btn_opacities", mCfg.btnOpacity},
            {"btn_drags", mCfg.btnDrag},
            {"btn_drag_sens", mCfg.btnDragSens},
            {"refit_bg_blur", mCfg.refitBgBlur},
            {"laser_color", mCfg.laserColorPreset},
            {"laser_hue", mCfg.laserHue},
            {"btn_fire_x", mCfg.btnX[0]},    {"btn_fire_y", mCfg.btnY[0]},
            {"btn_aim_x", mCfg.btnX[1]},     {"btn_aim_y", mCfg.btnY[1]},
            {"btn_reload_x", mCfg.btnX[2]},  {"btn_reload_y", mCfg.btnY[2]},
            {"btn_mode_x", mCfg.btnX[3]},    {"btn_mode_y", mCfg.btnY[3]},
            {"btn_inspect_x", mCfg.btnX[4]}, {"btn_inspect_y", mCfg.btnY[4]},
            {"btn_refit_x", mCfg.btnX[5]},   {"btn_refit_y", mCfg.btnY[5]},
            {"btn_melee_x", mCfg.btnX[6]},   {"btn_melee_y", mCfg.btnY[6]},
            {"btn_prone_x", mCfg.btnX[7]},   {"btn_prone_y", mCfg.btnY[7]},
        };
        std::ofstream f(mConfigPath, std::ios::trunc);
        if (f) f << j.dump(2);
    } catch (...) {}
}

std::vector<pl::modmenu::ConfigNodeV2> TouchControls::configNodes() const {
    return {
        makeToggle("show_buttons", "controls", "Touch buttons", "Show the gun controls on screen.", mButtonsEnabled),
        makeToggle("auto_hide_buttons", "controls", "Hide buttons without a gun", "Show the controls only when you hold a gun.", mCfg.autoHideButtons),
        makeSliderFloat("button_scale", "controls", "Button size", "", mCfg.buttonScale, 1.0f, 0.60f, 1.60f, 0.05f, "x"),
        makeSliderInt("button_opacity", "controls", "Button opacity", "",
            static_cast<int>(std::round(mCfg.buttonOpacity * 100.0f)), 100, 15, 100, 5, "%"),
        makeToggle("fire_drag_look", "controls", "Drag to aim while firing", "Move the camera with the finger on the fire button.", mCfg.fireDragLook),
        makeSliderFloat("fire_drag_sensitivity", "controls", "Fire button look speed", "",
            mCfg.fireDragSensitivity, 1.0f, 0.25f, 2.0f, 0.05f, "x"),
        makeToggle("aim_toggle", "controls", "Tap to aim", "Tap once to aim and again to lower the gun. Turn off to hold the button.", mAimToggle),
        makeToggle("auto_reload", "controls", "Reload when empty", "", mCfg.autoReload, false),
        makeButton("weapon_sling", "controls", "Equip or stow sling", "Move the selected gun to your offhand or return the slung gun to your inventory."),
        makeToggle("enable_crawl", "controls", "Crawl button", "Go prone while holding a gun.", mCfg.enableCrawl),
        makeToggle("ads_low_sens", "controls", "Slow aim movement", "Lower look speed while using sights.", mAdsLowSens),
        makeSliderFloat("zoom_sens_mult", "controls", "Aim look speed", "",
            mCfg.zoomSensitivityMult, 0.50f, 0.10f, 1.50f, 0.05f, "x"),

        makeToggle("show_hud", "hud", "Ammo display", "Show ammo and fire mode.", mHudEnabled),
        makeToggle("hold_only", "hud", "Hide ammo display without a gun", "", mHoldOnlyHud),
        makeButton("hud_edit_mode", "hud", mCfg.hudEditMode ? "Finish editing layout" : "Edit on-screen layout", "Drag or resize buttons and panels."),
        makeButton("reset_hud_layout", "hud", "Reset on-screen layout", "Restore the default button and panel positions, sizes and opacity."),
        makeToggle("refit_bg_blur", "hud", "Blur behind menus", "Blur the world behind the workbench and attachment menus.", mCfg.refitBgBlur),
        makeToggle("custom_icons", "hud", "Gun inventory icons", "Use gun pack artwork for inventory icons.", mCustomIcons),
        makeChoice("crosshair_type", "hud", "Crosshair", "",
            mCfg.crosshairType, "cross_1",
            {{"cross_1", "Cross 1"}, {"cross_2", "Cross 2"}, {"cross_3", "Cross 3"}, {"cross_4", "Cross 4"},
             {"cross_5", "Cross 5"}, {"cross_6", "Cross 6"}, {"dot_1", "Dot"}, {"circle_1", "Circle 1"},
             {"circle_2", "Circle 2"}, {"circle_3", "Circle 3"}, {"square_1", "Square 1"},
             {"square_2", "Square 2"}, {"square_3", "Square 3"}, {"square_4", "Square 4"},
             {"square_5", "Square 5"}, {"square_6", "Square 6"}, {"line_1", "Line 1"},
             {"line_2", "Line 2"}, {"line_3", "Line 3"}, {"trident_1", "Trident 1"}, {"trident_2", "Trident 2"},
             {"empty", "Hidden"}}),
        makeToggle("hit_marker_enable", "hud", "Hit marker", "Flash the crosshair when a shot hits.", mCfg.hitMarkerEnable),
        makeToggle("kill_amount_enable", "hud", "Kill counter", "Show a short kill streak above the hotbar.", mCfg.killAmountEnable),

        makeToggle("render_3d", "graphics", "3D guns", "Show the animated gun model in first person.", mRender3D),
        makeToggle("render_arms", "graphics", "Player arms", "Show the arms holding the gun.", mRenderArms),
        makeToggle("sync_arm_skin", "graphics", "Use my skin for arms", "", mSyncArmSkin),
        makeToggle("dynamic_lighting", "graphics", "Gun lighting", "Match the gun brightness to the world.", mDynamicLighting),
        makeToggle("enable_scope_thermal", "graphics", "Thermal and night vision", "Allow scopes with these modes to use them.", mScopeThermal),
        makeChoice("thermal_mode", "graphics", "Scope vision mode", "", thermalIntToChoice(mThermalModeOverride), "auto",
            {{"auto", "Use scope setting"}, {"white_hot", "White heat"}, {"black_hot", "Black heat"},
             {"ironbow", "Color heat"}, {"nvg_green", "Green night vision"}, {"nvg_white", "White night vision"}}),
        makeToggle("enable_exp_scope_lens", "graphics", "Lens effects", "Show shading and color around scope edges.", mExpScopeLens),
        makeToggle("ads_fov_zoom", "graphics", "Zoom when aiming", "", mAdsFovZoom),
        makeToggle("camera_recoil", "graphics", "Camera kick", "Move the camera when firing.", mCameraRecoil),
        makeToggle("turn_inertia", "graphics", "Gun sway", "Let the gun sway as you turn.", mTurnInertia),
        makeToggle("shell_ejection", "graphics", "Spent shells", "Show empty cases falling from the gun.", mShellEjection),
        makeToggle("fp_bullet_tracer", "graphics", "Bullet trails", "", mCfg.fpBulletTracer),
        makeToggle("laser_beam", "graphics", "Laser beams", "Show beams from laser attachments.", mLaserBeam),

        makeToggle("audio_enabled", "sound", "Gun sounds", "", mAudioEnabled),
        makeSliderFloat("master_volume", "sound", "Gun volume", "", mCfg.masterVolume, 1.0f, 0.0f, 1.50f, 0.05f, "x"),

        makeToggle("creative_consume_ammo", "gameplay", "Use ammo in Creative", "", mCfg.creativeConsumeAmmo, false),
        makeToggle("destroy_glass", "gameplay", "Shots break glass", "", mCfg.destroyGlass),
        makeToggle("explosive_breaks_blocks", "gameplay", "Explosions break blocks", "", mCfg.explosiveBreaksBlocks),
        makeSliderInt("damage_counter_reset", "gameplay", "Target score reset", "Time before an idle target clears its score.",
            mCfg.damageCounterResetSec, 5, 1, 30, 1, "s"),

        makeButton("reload_packs", "tools", "Reload gun packs", "Read the installed gun packs again.")
    };
}

void TouchControls::pushConfigSchema() {
    pl::modmenu::ConfigSchemaBuilder builder;
    builder.defaultCategory("controls")
        .category("controls", "Controls")
        .category("hud", "On-screen display")
        .category("graphics", "Graphics")
        .category("sound", "Sound")
        .category("gameplay", "Gameplay")
        .category("tools", "Tools");
    for (auto& node : configNodes()) builder.node(std::move(node));
    (void)pl::modmenu::setConfigSchemaJson(kModuleId, builder.toJson());
}

void TouchControls::registerAll(
    const std::string& modId,
    GunRuntime& runtime,
    Callbacks callbacks
) {
    if (mModuleRegistered) return;
    mModId = modId;
    loadConfigFromDisk();

    auto notify = [cb = callbacks.onDirty]() {
        if (cb) cb();
    };
    auto applyAll = [this, &runtime, callbacks]() {
        mCfg.holdToAim = !mAimToggle;
        mCfg.showButtons = mEnabled && mButtonsEnabled;
        runtime.setAimToggleMode(mAimToggle);
        runtime.setHudVisible(mEnabled && mHudEnabled);
        runtime.setHoldOnlyHud(mHoldOnlyHud);
        runtime.setAdsFovZoomEnabled(mEnabled && mAdsFovZoom);
        runtime.setCameraRecoilEnabled(mEnabled && mCameraRecoil);
        runtime.setAdsLowSensEnabled(mEnabled && mAdsLowSens);
        runtime.setServerBallisticsEnabled(mEnabled && mServerBallistics);
        runtime.setConfig(mCfg);
        if (callbacks.onCustomIconsChanged) callbacks.onCustomIconsChanged(mEnabled && mCustomIcons);
        if (callbacks.onRender3DChanged) callbacks.onRender3DChanged(mEnabled && mRender3D);
        if (callbacks.onArmsChanged) callbacks.onArmsChanged(mEnabled && mRenderArms);
        if (callbacks.onSyncArmSkinChanged) callbacks.onSyncArmSkinChanged(mEnabled && mSyncArmSkin);
        if (callbacks.onDynamicLightingChanged) callbacks.onDynamicLightingChanged(mEnabled && mDynamicLighting);
        if (callbacks.onScopeThermalChanged) callbacks.onScopeThermalChanged(mEnabled && mScopeThermal);
        if (callbacks.onThermalModeChanged) callbacks.onThermalModeChanged(mThermalModeOverride);
        if (callbacks.onExpScopeLensChanged) callbacks.onExpScopeLensChanged(mEnabled && mExpScopeLens);
        if (callbacks.onShellsChanged) callbacks.onShellsChanged(mEnabled && mShellEjection);
        if (callbacks.onTurnInertiaChanged) callbacks.onTurnInertiaChanged(mEnabled && mTurnInertia);
        if (callbacks.onLaserChanged) callbacks.onLaserChanged(mEnabled && mLaserBeam);
        if (callbacks.onLaserColorChanged) {
            callbacks.onLaserColorChanged(resolveLaserColorOverrideRgb(mCfg.laserColorPreset, mCfg.laserHue));
        }
        if (callbacks.onAudioChanged) callbacks.onAudioChanged(mEnabled && mAudioEnabled);
        if (callbacks.onAudioVolumeChanged) callbacks.onAudioVolumeChanged(mCfg.masterVolume);
        if (callbacks.onCreativeTabsChanged) callbacks.onCreativeTabsChanged(mEnabled && mCreativeTabsEnabled);
    };

    mRuntime = &runtime;
    mNotify = notify;

    pl::modmenu::ModuleBuilder module(kModuleId, "TACZ Controls");
    module.modId(mModId).description("Configure gun controls and settings.").defaultEnabled(true);
    for (const auto& node : configNodes()) {
        using Control = pl::modmenu::ConfigControlTypeV2;
        using Type = pl::modmenu::ConfigType;
        Type type = Type::Text;
        switch (node.type) {
            case Control::Toggle: type = Type::Toggle; break;
            case Control::SliderInt: type = Type::SliderInt; break;
            case Control::SliderFloat: type = Type::SliderFloat; break;
            case Control::Button: type = Type::Button; break;
            default: break;
        }
        module.config(node.key, node.title, type, node.currentValue, node.minValue, node.maxValue);
    }
    (void)module
        .onToggle([this, &runtime, notify, applyAll](std::string_view, bool enabled) {
            mEnabled = enabled;
            applyAll();
            if (mEnabled && mButtonsEnabled) {
                registerButtons(runtime, notify);
            } else {
                unregisterButtons();
            }
            {
                std::lock_guard lock(mCtxMutex);
                if (mEnabled && mButtonsEnabled && mWantRefitButtons) registerRefitButtons();
                else unregisterRefitButtons();
                if (mEnabled && mButtonsEnabled && mWantZoomButton) registerZoomButton();
                else unregisterZoomButton();
            }
            notify();
        })
        .onConfigChanged([this, &runtime, notify, callbacks, applyAll](
            std::string_view, std::string_view key, std::string_view value
        ) {
            try {
            bool persist = true;
            bool isHudPosDrag = false;
            bool syncCfg = false;
            bool callDragFreeze = false;
            bool callDragReset = false;
            bool updateLaserColor = false;
            int laserRgb = -1;
            AndroidTaczConfig cfgCopy{};
            {
            std::lock_guard cfgLock(mCfgMutex);
            if (key == "render_3d") {
                mRender3D = parseBool(value);
                if (callbacks.onRender3DChanged) callbacks.onRender3DChanged(mEnabled && mRender3D);
            } else if (key == "render_arms") {
                mRenderArms = parseBool(value);
                if (callbacks.onArmsChanged) callbacks.onArmsChanged(mEnabled && mRenderArms);
            } else if (key == "sync_arm_skin") {
                mSyncArmSkin = parseBool(value);
                if (callbacks.onSyncArmSkinChanged) callbacks.onSyncArmSkinChanged(mEnabled && mSyncArmSkin);
            } else if (key == "dynamic_lighting") {
                mDynamicLighting = parseBool(value);
                if (callbacks.onDynamicLightingChanged) callbacks.onDynamicLightingChanged(mEnabled && mDynamicLighting);
            } else if (key == "enable_scope_thermal") {
                mScopeThermal = parseBool(value);
                if (callbacks.onScopeThermalChanged) callbacks.onScopeThermalChanged(mEnabled && mScopeThermal);
            } else if (key == "thermal_mode") {
                mThermalModeOverride = thermalChoiceToInt(value);
                if (callbacks.onThermalModeChanged) callbacks.onThermalModeChanged(mThermalModeOverride);
            } else if (key == "enable_exp_scope_lens") {
                mExpScopeLens = parseBool(value);
                if (callbacks.onExpScopeLensChanged) callbacks.onExpScopeLensChanged(mEnabled && mExpScopeLens);
            } else if (key == "shell_ejection") {
                mShellEjection = parseBool(value);
                if (callbacks.onShellsChanged) callbacks.onShellsChanged(mEnabled && mShellEjection);
            } else if (key == "turn_inertia") {
                mTurnInertia = parseBool(value);
                if (callbacks.onTurnInertiaChanged) callbacks.onTurnInertiaChanged(mEnabled && mTurnInertia);
            } else if (key == "laser_beam") {
                mLaserBeam = parseBool(value);
                if (callbacks.onLaserChanged) callbacks.onLaserChanged(mEnabled && mLaserBeam);
            } else if (key == "laser_color") {
                mCfg.laserColorPreset = sanitizeLaserPreset(value);
                laserRgb = resolveLaserColorOverrideRgb(mCfg.laserColorPreset, mCfg.laserHue);
                updateLaserColor = true;
                syncCfg = true;
            } else if (key == "laser_hue") {
                mCfg.laserHue = parseFloat(value, mCfg.laserHue, 0.0f, 1.0f);
                laserRgb = resolveLaserColorOverrideRgb(mCfg.laserColorPreset, mCfg.laserHue);
                updateLaserColor = true;
                syncCfg = true;
            } else if (key == "audio_enabled") {
                mAudioEnabled = parseBool(value);
                if (callbacks.onAudioChanged) callbacks.onAudioChanged(mEnabled && mAudioEnabled);
            } else if (key == "master_volume") {
                mCfg.masterVolume = parseFloat(value, mCfg.masterVolume, 0.0f, 1.5f);
                if (callbacks.onAudioVolumeChanged) callbacks.onAudioVolumeChanged(mCfg.masterVolume);
                syncCfg = true;
            } else if (key == "ads_fov_zoom") {
                mAdsFovZoom = parseBool(value);
                runtime.setAdsFovZoomEnabled(mEnabled && mAdsFovZoom);
            } else if (key == "camera_recoil") {
                mCameraRecoil = parseBool(value);
                runtime.setCameraRecoilEnabled(mEnabled && mCameraRecoil);
            } else if (key == "ads_low_sens") {
                mAdsLowSens = parseBool(value);
                runtime.setAdsLowSensEnabled(mEnabled && mAdsLowSens);
            } else if (key == "zoom_sens_mult") {
                mCfg.zoomSensitivityMult = parseFloat(value, mCfg.zoomSensitivityMult, 0.10f, 1.50f);
                syncCfg = true;
            } else if (key == "server_ballistics") {
                mServerBallistics = parseBool(value);
                runtime.setServerBallisticsEnabled(mEnabled && mServerBallistics);
            } else if (key == "show_hud") {
                mHudEnabled = parseBool(value);
                runtime.setHudVisible(mEnabled && mHudEnabled);
            } else if (key == "hold_only") {
                mHoldOnlyHud = parseBool(value);
                runtime.setHoldOnlyHud(mHoldOnlyHud);
            } else if (key == "custom_icons") {
                mCustomIcons = parseBool(value);
                if (callbacks.onCustomIconsChanged) callbacks.onCustomIconsChanged(mEnabled && mCustomIcons);
            } else if (key == "show_buttons") {
                mButtonsEnabled = parseBool(value);
                mCfg.showButtons = mEnabled && mButtonsEnabled;
                syncCfg = true;
                {
                    std::lock_guard lock(mCtxMutex);
                    if (mEnabled && mButtonsEnabled && mWantRefitButtons) registerRefitButtons();
                    else unregisterRefitButtons();
                    if (mEnabled && mButtonsEnabled && mWantZoomButton) registerZoomButton();
                    else unregisterZoomButton();
                }
            } else if (key == "aim_toggle") {
                mAimToggle = parseBool(value);
                mCfg.holdToAim = !mAimToggle;
                runtime.setAimToggleMode(mAimToggle);
                syncCfg = true;
            } else if (key == "fire_drag_look") {
                mCfg.fireDragLook = parseBool(value); syncCfg = true;
            } else if (key == "fire_drag_sensitivity") {
                mCfg.fireDragSensitivity = parseFloat(value, mCfg.fireDragSensitivity, 0.25f, 2.0f); syncCfg = true;
            } else if (key == "auto_hide_buttons") {
                mCfg.autoHideButtons = parseBool(value); syncCfg = true;
            } else if (key == "auto_reload") {
                mCfg.autoReload = parseBool(value); syncCfg = true;
            } else if (key == "enable_crawl") {
                mCfg.enableCrawl = parseBool(value); syncCfg = true;
            } else if (key == "crosshair_type") {
                mCfg.crosshairType = std::string(value); syncCfg = true;
            } else if (key == "fp_bullet_tracer") {
                mCfg.fpBulletTracer = parseBool(value); syncCfg = true;
            } else if (key == "hit_marker_enable") {
                mCfg.hitMarkerEnable = parseBool(value); syncCfg = true;
            } else if (key == "kill_amount_enable") {
                mCfg.killAmountEnable = parseBool(value); syncCfg = true;
            } else if (key == "kill_amount_duration") {
                mCfg.killAmountDurationSec = parseFloat(value, mCfg.killAmountDurationSec, 0.5f, 15.0f); syncCfg = true;
            } else if (key == "damage_counter_reset") {
                mCfg.damageCounterResetSec = parseInt(value, mCfg.damageCounterResetSec, 1, 30); syncCfg = true;
            } else if (key == "sound_alert_dist") {
                mCfg.soundAlertDistance = parseInt(value, mCfg.soundAlertDistance, 0, 128); syncCfg = true;
            } else if (key == "target_sound_dist") {
                mCfg.targetSoundDistance = parseInt(value, mCfg.targetSoundDistance, 16, 256); syncCfg = true;
            } else if (key == "survival_att_lock") {
                mCfg.survivalAttLock = parseBool(value); syncCfg = true;
            } else if (key == "creative_consume_ammo") {
                mCfg.creativeConsumeAmmo = parseBool(value); syncCfg = true;
            } else if (key == "airborne_inaccuracy") {
                mCfg.airborneInaccuracy = parseBool(value); syncCfg = true;
            } else if (key == "destroy_glass") {
                mCfg.destroyGlass = parseBool(value); syncCfg = true;
            } else if (key == "explosive_breaks_blocks") {
                mCfg.explosiveBreaksBlocks = parseBool(value); syncCfg = true;
            } else if (key == "ignite_block") {
                mCfg.igniteBlock = parseBool(value); syncCfg = true;
            } else if (key == "ignite_entity") {
                mCfg.igniteEntity = parseBool(value); syncCfg = true;
            } else if (key == "damage_mult") {
                mCfg.damageBaseMult = parseFloat(value, mCfg.damageBaseMult, 0.20f, 5.00f); syncCfg = true;
            } else if (key == "headshot_mult") {
                mCfg.headshotBaseMult = parseFloat(value, mCfg.headshotBaseMult, 0.50f, 4.00f); syncCfg = true;
            } else if (key == "armor_ignore_mult") {
                mCfg.armorIgnoreBaseMult = parseFloat(value, mCfg.armorIgnoreBaseMult, 0.00f, 2.00f); syncCfg = true;
            } else if (key == "bullet_speed_mult") {
                mCfg.bulletSpeedMult = parseFloat(value, mCfg.bulletSpeedMult, 0.25f, 3.00f); syncCfg = true;
            } else if (key == "refit_slot") {
                runtime.cycleRefitSlot(); persist = false;
            } else if (key == "refit_next") {
                runtime.stepRefitAttachment(1); persist = false;
            } else if (key == "refit_prev") {
                runtime.stepRefitAttachment(-1); persist = false;
            } else if (key == "button_opacity") {
                const float raw = parseFloat(value, mCfg.buttonOpacity * 100.0f, 0.15f, 100.0f);
                mCfg.buttonOpacity = std::clamp(raw > 1.5f ? raw * 0.01f : raw, 0.15f, 1.00f);
                mCfg.btnOpacity.fill(mCfg.buttonOpacity);
                syncCfg = true;
                rebuildButtons();
            } else if (key == "button_scale") {
                mCfg.buttonScale = parseFloat(value, mCfg.buttonScale, 0.60f, 1.60f);
                mCfg.btnScale.fill(mCfg.buttonScale);
                syncCfg = true;
                rebuildButtons();
            } else if (key.rfind("btn_", 0) == 0 &&
                       (key.ends_with("_scale") || key.ends_with("_opacity") ||
                        key.ends_with("_drag_sens") || key.ends_with("_drag"))) {

                static const char* kNames[8] = {"fire", "aim", "reload", "mode", "inspect", "refit", "melee", "prone"};
                int bi = -1;
                size_t nameLen = 0;
                for (int i = 0; i < 8; ++i) {
                    const std::string p = std::string("btn_") + kNames[i] + "_";
                    if (key.rfind(p, 0) == 0) { bi = i; nameLen = p.size(); break; }
                }
                if (bi >= 0) {
                    const std::string rest{key.substr(nameLen)};
                    const size_t idx = static_cast<size_t>(bi);
                    if (rest == "scale") {
                        mCfg.btnScale[idx] = parseFloat(value, mCfg.btnScale[idx], 0.60f, 1.60f);
                    } else if (rest == "opacity") {
                        const float raw = parseFloat(value, mCfg.btnOpacity[idx] * 100.0f, 15.0f, 100.0f);
                        mCfg.btnOpacity[idx] = std::clamp(raw > 1.5f ? raw * 0.01f : raw, 0.15f, 1.00f);
                    } else if (rest == "drag") {
                        mCfg.btnDrag[idx] = parseBool(value);
                    } else if (rest == "drag_sens") {
                        mCfg.btnDragSens[idx] = parseFloat(value, mCfg.btnDragSens[idx], 0.25f, 2.00f);
                    } else {
                        bi = -1;
                    }
                    if (bi >= 0) syncCfg = true;
                }
            } else if (key == "hud_edit_mode") {
                mCfg.hudEditMode = !mCfg.hudEditMode;
                syncCfg = true;
                persist = false;
                pushConfigSchema();
            } else if (key == "refit_bg_blur") {
                mCfg.refitBgBlur = parseBool(value);
                syncCfg = true;
            } else if (key == "ammo_hud_scale") {
                mCfg.ammoHudScale = parseFloat(value, mCfg.ammoHudScale, 0.50f, 1.80f);
                syncCfg = true;
            } else if (key == "ammo_hud_opacity") {
                const float raw = parseFloat(value, mCfg.ammoHudOpacity * 100.0f, 0.15f, 100.0f);
                mCfg.ammoHudOpacity = std::clamp(raw > 1.5f ? raw * 0.01f : raw, 0.15f, 1.00f);
                syncCfg = true;
            } else if (key == "ammo_hud_x") {
                const auto surf = pl::modmenu::getHudSurfaceSize();
                float bw = 0.0f, bh = 0.0f;
                HudOverlay::computeSharedBoxSize("ammo_hud", surf.width, surf.height, mCfg, bw, bh);
                const float raw = parseFloat(value, mCfg.ammoHudX, 0.0f, 16384.0f);
                const float maxX = std::max(1.0f, surf.width - bw);
                mCfg.ammoHudX = (raw > 1.5f && surf.width > 64.0f) ? std::clamp(raw / maxX, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                syncCfg = true;
                isHudPosDrag = true;
                callDragFreeze = true;
            } else if (key == "ammo_hud_y") {
                const auto surf = pl::modmenu::getHudSurfaceSize();
                float bw = 0.0f, bh = 0.0f;
                HudOverlay::computeSharedBoxSize("ammo_hud", surf.width, surf.height, mCfg, bw, bh);
                const float raw = parseFloat(value, mCfg.ammoHudY, 0.0f, 16384.0f);
                const float maxY = std::max(1.0f, surf.height - bh);
                mCfg.ammoHudY = (raw > 1.5f && surf.height > 64.0f) ? std::clamp(raw / maxY, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                syncCfg = true;
                isHudPosDrag = true;
                callDragFreeze = true;
            } else if (key == "refit_hud_scale") {
                mCfg.refitHudScale = parseFloat(value, mCfg.refitHudScale, 0.60f, 1.50f);
                syncCfg = true;
            } else if (key == "refit_hud_opacity") {
                const float raw = parseFloat(value, mCfg.refitHudOpacity * 100.0f, 0.20f, 100.0f);
                mCfg.refitHudOpacity = std::clamp(raw > 1.5f ? raw * 0.01f : raw, 0.20f, 1.00f);
                syncCfg = true;
            } else if (key == "refit_hud_x") {
                const auto surf = pl::modmenu::getHudSurfaceSize();
                float bw = 0.0f, bh = 0.0f;
                HudOverlay::computeSharedBoxSize("refit_hud", surf.width, surf.height, mCfg, bw, bh);
                const float raw = parseFloat(value, mCfg.refitHudX, 0.0f, 16384.0f);
                const float maxX = std::max(1.0f, surf.width - bw);
                mCfg.refitHudX = (raw > 1.5f && surf.width > 64.0f) ? std::clamp(raw / maxX, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                syncCfg = true;
                isHudPosDrag = true;
                callDragFreeze = true;
            } else if (key == "refit_hud_y") {
                const auto surf = pl::modmenu::getHudSurfaceSize();
                float bw = 0.0f, bh = 0.0f;
                HudOverlay::computeSharedBoxSize("refit_hud", surf.width, surf.height, mCfg, bw, bh);
                const float raw = parseFloat(value, mCfg.refitHudY, 0.0f, 16384.0f);
                const float maxY = std::max(1.0f, surf.height - bh);
                mCfg.refitHudY = (raw > 1.5f && surf.height > 64.0f) ? std::clamp(raw / maxY, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                syncCfg = true;
                isHudPosDrag = true;
                callDragFreeze = true;
            } else if (key == "reset_hud_layout") {
                mCfg.ammoHudX = -1.0f;
                mCfg.ammoHudY = -1.0f;
                mCfg.ammoHudScale = 1.0f;
                mCfg.ammoHudOpacity = 1.0f;
                mCfg.refitHudX = -1.0f;
                mCfg.refitHudY = -1.0f;
                mCfg.refitHudScale = 1.0f;
                mCfg.refitHudOpacity = 1.0f;
                mCfg.buttonOpacity = 1.0f;
                mCfg.buttonScale = 1.0f;
                mCfg.btnScale.fill(1.0f);
                mCfg.btnOpacity.fill(1.0f);
                mCfg.btnDrag.fill(true);
                mCfg.btnDragSens.fill(1.0f);
                mCfg.btnX.fill(-1.0f);
                mCfg.btnY.fill(-1.0f);
                syncCfg = true;
                callDragReset = true;
            } else if (key == "reset_all_settings") {

                mEnabled = true;
                mButtonsEnabled = true;
                mButtonsSuppressed = false;
                mHudEnabled = true;
                mHoldOnlyHud = true;
                mCustomIcons = true;
                mRender3D = true;
                mRenderArms = true;
                mSyncArmSkin = true;
                mDynamicLighting = true;
                mScopeThermal = true;
                mThermalModeOverride = 0;
                mExpScopeLens = true;
                mShellEjection = true;
                mTurnInertia = true;
                mLaserBeam = true;
                mAudioEnabled = true;
                mAdsFovZoom = true;
                mCameraRecoil = true;
                mAdsLowSens = true;
                mServerBallistics = true;
                mAimToggle = true;
                mCreativeTabsEnabled = true;
                mCfg = AndroidTaczConfig{};
                mCfg.showButtons = true;
                applyAll();
                runtime.queueServerConfigSync();
                if (callbacks.onResetLoadouts) callbacks.onResetLoadouts();
                syncCfg = false;
                persist = true;
                callDragReset = true;
            } else if (key == "creative_tabs_enabled") {
                mCreativeTabsEnabled = parseBool(value);
                if (callbacks.onCreativeTabsChanged) callbacks.onCreativeTabsChanged(mEnabled && mCreativeTabsEnabled);
            } else if (key == "weapon_sling") {
                runtime.toggleWeaponSling();
                persist = false;
            } else if (key == "reload_packs") {
                if (callbacks.onReloadPacks) callbacks.onReloadPacks();
                persist = false;
            } else if (key == "reset_loadouts") {
                if (callbacks.onResetLoadouts) callbacks.onResetLoadouts();
                persist = false;
            } else {

                static constexpr const char* kBtnKeys[8] = {
                    "btn_fire", "btn_aim", "btn_reload", "btn_mode",
                    "btn_inspect", "btn_refit", "btn_melee", "btn_prone"
                };
                bool matchedBtn = false;
                for (int i = 0; i < 8; ++i) {
                    const std::string kx = std::string(kBtnKeys[i]) + "_x";
                    const std::string ky = std::string(kBtnKeys[i]) + "_y";
                    if (key == kx || key == ky) {
                        const auto surf = pl::modmenu::getHudSurfaceSize();
                        float bw = 0.0f, bh = 0.0f;
                        HudOverlay::computeSharedBoxSize(kBtnKeys[i], surf.width, surf.height, mCfg, bw, bh);
                        const bool isX = (key == kx);
                        float& slot = isX ? mCfg.btnX[static_cast<size_t>(i)] : mCfg.btnY[static_cast<size_t>(i)];
                        const float raw = parseFloat(value, slot, 0.0f, 16384.0f);
                        const float span = isX ? std::max(1.0f, surf.width - bw) : std::max(1.0f, surf.height - bh);
                        const float dim = isX ? surf.width : surf.height;
                        slot = (raw > 1.5f && dim > 64.0f) ? std::clamp(raw / span, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                        syncCfg = true;
                        isHudPosDrag = true;
                        callDragFreeze = true;
                        matchedBtn = true;
                        break;
                    }
                }
                if (!matchedBtn) persist = false;
            }
            if (syncCfg) cfgCopy = mCfg;
            }

            if (callDragFreeze && callbacks.onHudEditorDrag) callbacks.onHudEditorDrag();
            if (callDragReset && callbacks.onHudEditorReset) callbacks.onHudEditorReset();
            if (updateLaserColor && callbacks.onLaserColorChanged) callbacks.onLaserColorChanged(laserRgb);
            if (syncCfg) runtime.setConfig(cfgCopy);
            if (persist) {
                if (isHudPosDrag) {

                    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                    mSaveNotBeforeMs.store(nowMs + 400, std::memory_order_relaxed);
                    mSavePending.store(true, std::memory_order_release);
                } else {
                    mSavePending.store(false, std::memory_order_release);
                    {
                        std::lock_guard cfgLock(mCfgMutex);
                        saveConfigToDisk();
                    }

                    pushConfigSchema();
                }
            }
            if (!isHudPosDrag) {
                notify();
            }
            } catch (...) {}
        })
        .registerModule();

    pushConfigSchema();
    mModuleRegistered = true;
    applyAll();
    if (mEnabled && mButtonsEnabled) {
        registerButtons(runtime, notify);
    }
}

void TouchControls::rebuildButtons() {
    if (!mRuntime || !mModuleRegistered) return;
    unregisterButtons();
    if (mEnabled && mButtonsEnabled && !mButtonsSuppressed) {
        registerButtons(*mRuntime, mNotify);
    }
}

void TouchControls::setButtonsSuppressed(bool suppressed) {
    if (mButtonsSuppressed == suppressed) return;
    mButtonsSuppressed = suppressed;
    if (!mRuntime || !mModuleRegistered) return;
    if (mButtonsSuppressed) {
        unregisterButtons();
    } else if (mEnabled && mButtonsEnabled) {
        registerButtons(*mRuntime, mNotify);
    }
}

void TouchControls::flushPendingSave() {
    if (!mSavePending.load(std::memory_order_acquire)) return;
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (nowMs < mSaveNotBeforeMs.load(std::memory_order_relaxed)) return;
    if (!mSavePending.exchange(false, std::memory_order_acq_rel)) return;
    std::lock_guard cfgLock(mCfgMutex);
    saveConfigToDisk();
}

void TouchControls::applyHudLayoutPatch(const HudLayoutPatch& patch, bool commit) {
    AndroidTaczConfig cfgCopy{};
    bool exitNow = false;
    {
        std::lock_guard cfgLock(mCfgMutex);
        if (patch.resetAll) {
            mCfg.ammoHudX = -1.0f;
            mCfg.ammoHudY = -1.0f;
            mCfg.ammoHudScale = 1.0f;
            mCfg.ammoHudOpacity = 1.0f;
            mCfg.refitHudX = -1.0f;
            mCfg.refitHudY = -1.0f;
            mCfg.refitHudScale = 1.0f;
            mCfg.refitHudOpacity = 1.0f;
            mCfg.buttonOpacity = 1.0f;
            mCfg.buttonScale = 1.0f;
            mCfg.btnScale.fill(1.0f);
            mCfg.btnOpacity.fill(1.0f);
            mCfg.btnDrag.fill(true);
            mCfg.btnDragSens.fill(1.0f);
            mCfg.btnX.fill(-1.0f);
            mCfg.btnY.fill(-1.0f);
        } else {
            if (std::isfinite(patch.ammoX)) mCfg.ammoHudX = (patch.ammoX < 0.0f) ? -1.0f : std::clamp(patch.ammoX, 0.0f, 1.0f);
            if (std::isfinite(patch.ammoY)) mCfg.ammoHudY = (patch.ammoY < 0.0f) ? -1.0f : std::clamp(patch.ammoY, 0.0f, 1.0f);
            if (std::isfinite(patch.ammoScale)) mCfg.ammoHudScale = std::clamp(patch.ammoScale, 0.50f, 1.80f);
            if (std::isfinite(patch.ammoOpacity)) mCfg.ammoHudOpacity = std::clamp(patch.ammoOpacity, 0.15f, 1.00f);
            if (std::isfinite(patch.refitX)) mCfg.refitHudX = (patch.refitX < 0.0f) ? -1.0f : std::clamp(patch.refitX, 0.0f, 1.0f);
            if (std::isfinite(patch.refitY)) mCfg.refitHudY = (patch.refitY < 0.0f) ? -1.0f : std::clamp(patch.refitY, 0.0f, 1.0f);
            if (std::isfinite(patch.refitScale)) mCfg.refitHudScale = std::clamp(patch.refitScale, 0.60f, 1.50f);
            if (std::isfinite(patch.refitOpacity)) mCfg.refitHudOpacity = std::clamp(patch.refitOpacity, 0.20f, 1.00f);
            if (std::isfinite(patch.buttonScale)) {
                mCfg.buttonScale = std::clamp(patch.buttonScale, 0.60f, 1.60f);
                mCfg.btnScale.fill(mCfg.buttonScale);
            }
            if (std::isfinite(patch.buttonOpacity)) {
                mCfg.buttonOpacity = std::clamp(patch.buttonOpacity, 0.15f, 1.00f);
                mCfg.btnOpacity.fill(mCfg.buttonOpacity);
            }
            for (size_t i = 0; i < 8; ++i) {
                if (std::isfinite(patch.btnX[i])) mCfg.btnX[i] = (patch.btnX[i] < 0.0f) ? -1.0f : std::clamp(patch.btnX[i], 0.0f, 1.0f);
                if (std::isfinite(patch.btnY[i])) mCfg.btnY[i] = (patch.btnY[i] < 0.0f) ? -1.0f : std::clamp(patch.btnY[i], 0.0f, 1.0f);
            }
        }
        if (patch.exitEditMode) {
            mCfg.hudEditMode = false;
            exitNow = true;
        }
        cfgCopy = mCfg;
    }
    if (mRuntime) mRuntime->setConfig(cfgCopy);
    if (commit) {

        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        mSaveNotBeforeMs.store(nowMs + 250, std::memory_order_relaxed);
        mSavePending.store(true, std::memory_order_release);
        if (exitNow || patch.resetAll) {
            pushConfigSchema();
        }
    }
    if (mNotify) mNotify();
}

void TouchControls::registerButtons(GunRuntime&  , const VoidCallback&  ) {

    mButtonsRegistered = false;
}

void TouchControls::unregisterButtons() {
    if (!mButtonsRegistered) return;
    {
        std::lock_guard lock(mCtxMutex);
        unregisterRefitButtons();
        unregisterZoomButton();
    }
    for (const char* id : kButtonIds) {
        pl::modmenu::unregisterButton(id);
    }
    mButtonsRegistered = false;
}

void TouchControls::registerRefitButtons() {
    if (mRefitButtonsRegistered || !mRuntime || !mEnabled || !mButtonsEnabled) return;
    using pl::modmenu::ButtonBehavior;
    using pl::modmenu::ButtonBuilder;
    using pl::modmenu::ButtonEvent;

    static constexpr const char* kSvgSlot =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="3" width="7" height="7" rx="1.2"/><rect x="14" y="3" width="7" height="7" rx="1.2"/><rect x="3" y="14" width="7" height="7" rx="1.2"/><rect x="14" y="14" width="7" height="7" rx="1.2"/></svg>)";
    static constexpr const char* kSvgPrev =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round"><polyline points="15 18 9 12 15 6"/></svg>)";
    static constexpr const char* kSvgNext =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round"><polyline points="9 18 15 12 9 6"/></svg>)";
    static constexpr const char* kSvgClear =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2.4" stroke-linecap="round"><line x1="6" y1="6" x2="18" y2="18"/><line x1="18" y1="6" x2="6" y2="18"/></svg>)";

    GunRuntime* rt = mRuntime;
    VoidCallback notify = mNotify;

    (void)ButtonBuilder("tacz.refit.slot", "TaCZ Refit: Slot")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("SLOT")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xCC0E2230u, 0xE60288D1u, 0xCC4FC3F7u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.95f, 0.90f)
        .svgIcon(kSvgSlot, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->cycleRefitSlot();
                if (notify) notify();
            }
        })
        .registerButton();

    (void)ButtonBuilder("tacz.refit.prev", "TaCZ Refit: Prev")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("PREV")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xCC122026u, 0xE600897Bu, 0xCC4AE0A0u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.92f, 0.90f)
        .svgIcon(kSvgPrev, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->stepRefitAttachment(-1);
                if (notify) notify();
            }
        })
        .registerButton();

    (void)ButtonBuilder("tacz.refit.next", "TaCZ Refit: Next")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("NEXT")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xCC122026u, 0xE600897Bu, 0xCC4AE0A0u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.92f, 0.90f)
        .svgIcon(kSvgNext, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->stepRefitAttachment(1);
                if (notify) notify();
            }
        })
        .registerButton();

    (void)ButtonBuilder("tacz.refit.clear", "TaCZ Refit: Clear")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("CLR")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xCC26161Au, 0xE6C62828u, 0xCCEF5350u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.86f, 0.86f)
        .svgIcon(kSvgClear, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->clearRefitAttachment();
                if (notify) notify();
            }
        })
        .registerButton();

    mRefitButtonsRegistered = true;
}

void TouchControls::unregisterRefitButtons() {
    if (!mRefitButtonsRegistered) return;
    pl::modmenu::unregisterButton("tacz.refit.slot");
    pl::modmenu::unregisterButton("tacz.refit.prev");
    pl::modmenu::unregisterButton("tacz.refit.next");
    pl::modmenu::unregisterButton("tacz.refit.clear");
    mRefitButtonsRegistered = false;
}

void TouchControls::registerZoomButton() {
    if (mZoomButtonRegistered || !mRuntime || !mEnabled || !mButtonsEnabled) return;
    using pl::modmenu::ButtonBehavior;
    using pl::modmenu::ButtonBuilder;
    using pl::modmenu::ButtonEvent;

    static constexpr const char* kSvgZoom =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2.1" stroke-linecap="round"><circle cx="10.5" cy="10.5" r="6.5"/><line x1="15.5" y1="15.5" x2="21" y2="21"/><line x1="7.5" y1="10.5" x2="13.5" y2="10.5"/><line x1="10.5" y1="7.5" x2="10.5" y2="13.5"/></svg>)";

    GunRuntime* rt = mRuntime;
    VoidCallback notify = mNotify;

    (void)ButtonBuilder("tacz.zoom", "TaCZ: Scope Zoom")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("ZOOM")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xB8111D28u, 0xDC0288D1u, 0x994FC3F7u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.86f, 0.86f)
        .svgIcon(kSvgZoom, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->cycleScopeZoom();
                if (notify) notify();
            }
        })
        .registerButton();

    mZoomButtonRegistered = true;
}

void TouchControls::unregisterZoomButton() {
    if (!mZoomButtonRegistered) return;
    pl::modmenu::unregisterButton("tacz.zoom");
    mZoomButtonRegistered = false;
}

void TouchControls::setContextualButtons(bool refitOpen, bool multiZoomScope) {

    std::lock_guard lock(mCtxMutex);
    mWantRefitButtons = refitOpen;
    mWantZoomButton = multiZoomScope && !refitOpen;
}

void TouchControls::unregisterAll() {
    {
        std::lock_guard lock(mCtxMutex);
        unregisterRefitButtons();
        unregisterZoomButton();
    }
    unregisterButtons();
    if (mModuleRegistered) {
        pl::modmenu::unregisterModule(kModuleId);
        mModuleRegistered = false;
    }
    mRuntime = nullptr;
    mNotify = nullptr;
}

}
