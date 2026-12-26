#include "EngineAnchors.hpp"
#include "GunRuntime.hpp"
#include "ScriptBridge.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <stb_image.h>

#include "gun/AttachmentRules.h"
#include "model/Aiming.h"
#include "pack/AttachmentEffects.h"
#include "gun/LaserColor.h"
#include "model/AttachmentRenderState.h"
#include "model/GeoModel.h"
#include "model/LaserBeam.h"
#include "model/RefitPlacement.h"
#include "model/RefitScreenModel.h"
#include "model/RigidGunModel.h"
#include "model/ScopeLens.h"
#include "model/ScopeWindow.h"
#include "pack/AttachmentCompatibility.h"
#include "pack/BuiltInAttachments.h"
#include "pack/GunAnimations.h"
#include "pack/GunPackParser.h"
#include "pack/ShellAssets.h"
#include "pack/ZipPackSource.h"
#include "TaczBuiltinAssets.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace tacz::android {
namespace {

using Json = nlohmann::json;

double monotonicNow() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

bool gLastThermCfgView = false;

const char* fireModeName(pack::FireMode m) {
    switch (m) {
        case pack::FireMode::Auto:  return "AUTO";
        case pack::FireMode::Semi:  return "SEMI";
        case pack::FireMode::Burst: return "BURST";
    }
    return "SEMI";
}

std::optional<pack::FireMode> parseFireMode(std::string_view s) {
    if (s == "AUTO" || s == "auto") return pack::FireMode::Auto;
    if (s == "SEMI" || s == "semi") return pack::FireMode::Semi;
    if (s == "BURST" || s == "burst") return pack::FireMode::Burst;
    return std::nullopt;
}

int fireModeToLuaInt(pack::FireMode m) {
    switch (m) {
        case pack::FireMode::Auto:  return 1;
        case pack::FireMode::Semi:  return 2;
        case pack::FireMode::Burst: return 3;
    }
    return 0;
}

std::optional<pack::ResourceId> parseResId(std::string_view text) {
    if (text.empty()) return std::nullopt;
    const auto colon = text.find(':');
    if (colon == std::string_view::npos) {
        return pack::ResourceId{"tacz", std::string(text)};
    }
    if (colon == 0 || colon + 1 >= text.size()) return std::nullopt;
    return pack::ResourceId{std::string(text.substr(0, colon)), std::string(text.substr(colon + 1))};
}

std::string resolveHudLabel(const pack::GunPackRegistry& reg, const std::string& key, const std::string& fallback) {
    if (key.empty()) return GunRuntime::stripFormattingCodes(fallback);
    std::string loc = reg.localize(key, "en_us");
    if (!loc.empty() && loc != key) return GunRuntime::stripFormattingCodes(loc);
    loc = reg.localize(key, "zh_cn");
    if (!loc.empty() && loc != key) return GunRuntime::stripFormattingCodes(loc);
    return GunRuntime::stripFormattingCodes(fallback);
}

bool hasZipExtension(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".zip";
}

bool isStockMk23(const pack::GunEntry& gun) {
    return gun.id.ns == "tacz" && gun.id.path == "hk_mk23" &&
           gun.data.rpm == 50 && gun.data.burst.count == 1;
}

bool directoryHasGunPack(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec) || !std::filesystem::is_directory(p, ec)) return false;
    for (std::filesystem::directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& entry = it->path();
        std::error_code e2;
        if (std::filesystem::is_directory(entry, e2)) {
            if (std::filesystem::is_regular_file(entry / "gunpack.meta.json", e2)) return true;
        } else if (std::filesystem::is_regular_file(entry, e2) && hasZipExtension(entry)) {
            if (auto zip = pack::openZipPack(entry)) {
                if (zip->contains("gunpack.meta.json")) return true;
            }
        }
    }
    return false;
}

}

std::string GunRuntime::stripFormattingCodes(std::string_view input) {

    std::string out;
    out.reserve(input.size());
    const size_t n = input.size();
    for (size_t i = 0; i < n; ) {
        const unsigned char b = static_cast<unsigned char>(input[i]);

        if (b == 0xC2 && i + 1 < n && static_cast<unsigned char>(input[i + 1]) == 0xA7) {
            i += (i + 2 < n) ? 3 : 2;
            continue;
        }

        if (b == 0xA7) {
            i += (i + 1 < n) ? 2 : 1;
            continue;
        }
        if (b == 0x00) {
            ++i;
            continue;
        }
        if (b < 0x80) {
            if (b == '\r' || b == '\n' || b == '\t') out.push_back(' ');
            else if (b >= 0x20) out.push_back(static_cast<char>(b));
            ++i;
            continue;
        }

        if (b >= 0xC2 && b <= 0xDF && i + 1 < n) {
            const unsigned char b1 = static_cast<unsigned char>(input[i + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                out.push_back(static_cast<char>(b));
                out.push_back(static_cast<char>(b1));
                i += 2;
                continue;
            }
        }

        if (b >= 0xE0 && b <= 0xEF && i + 2 < n) {
            const unsigned char b1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(input[i + 2]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                const uint32_t cp = ((b & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
                if (cp >= 0x0800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                    out.push_back(static_cast<char>(b));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                    i += 3;
                    continue;
                }
            }
        }

        if (b >= 0xF0 && b <= 0xF4 && i + 3 < n) {
            const unsigned char b1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(input[i + 2]);
            const unsigned char b3 = static_cast<unsigned char>(input[i + 3]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                out.push_back('?');
                i += 4;
                continue;
            }
        }

        ++i;
    }
    return out;
}

void GunRuntime::setLogger(LogFn info, LogFn warn) {
    std::lock_guard lock(mMutex);
    mInfo = std::move(info);
    mWarn = std::move(warn);
}

void GunRuntime::setImageSink(ImageSink sink) {
    std::lock_guard lock(mMutex);
    mImageSink = std::move(sink);
}

void GunRuntime::setFontSink(FontSink sink) {
    std::lock_guard lock(mMutex);
    mFontSink = std::move(sink);
}

void GunRuntime::setSoundSink(SoundSink sink) {
    std::lock_guard lock(mMutex);
    mSoundSink = std::move(sink);
}

void GunRuntime::setSoundStopSink(SoundStopSink sink) {
    std::lock_guard lock(mMutex);
    mStopSoundSink = std::move(sink);
}

void GunRuntime::setRecoilSink(RecoilSink sink) {
    std::lock_guard lock(mMutex);
    mRecoilSink = std::move(sink);
}

void GunRuntime::setLoadoutStoragePath(const std::filesystem::path& path) {
    std::lock_guard lock(mMutex);
    mLoadoutPath = path;
    if (!mRegistry.guns().empty()) {
        loadLoadoutsFromDiskLocked();
        if (mCurrentGun) {
            auto it = mGunLoadouts.find(mCurrentGun->id.toString());
            if (it != mGunLoadouts.end()) {
                mActiveInstalled = it->second;
                refreshAttachmentStateLocked(true);
            }
        }
    }
}

void GunRuntime::setAdsFovZoomEnabled(bool enabled) {
    std::lock_guard lock(mMutex);
    mAdsFovZoomEnabled = enabled;
    if (!enabled) mWorldAimFov.reset();
}

void GunRuntime::setCameraRecoilEnabled(bool enabled) {
    std::lock_guard lock(mMutex);
    mCameraRecoilEnabled = enabled;
    if (!enabled) {
        mCameraRecoil.clear();
        resetCameraAnimLocked();
    }
}

void GunRuntime::setWorldCameraAnimAvailable(bool available) {
    std::lock_guard lock(mMutex);
    mWorldCameraAnimAvailable = available;
    if (!available) {
        resetCameraAnimLocked();
    }
}

void GunRuntime::setWorldCameraBonesHooked(bool hooked) {
    std::lock_guard lock(mMutex);
    mWorldCameraBonesHooked = hooked;
    if (hooked) {

        resetCameraAnimLocked();
    }
}

glm::quat GunRuntime::activeCameraBoneRotation() const {
    std::lock_guard lock(mMutex);
    if (!mCameraRecoilEnabled || mRefitOpen || !mFirstPerson) {
        return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    const bool gunActive = (mCurrentGun != nullptr) && (!mHoldOnlyHud || !mBridgeActive || mHoldingGun);
    if (!gunActive) {
        return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    const auto it = mLatestPose.find("camera");
    if (it == mLatestPose.end() || !it->second.rotation) {
        return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    const float zoom = std::max(1.0f, mEffStats.zoom);
    const glm::quat scaled = model::scaledCameraRotation(
        model::cameraBoneRotation(*it->second.rotation),
        std::clamp(mAimProgress, 0.0f, 1.0f),
        zoom
    );
    if (!std::isfinite(scaled.w) || !std::isfinite(scaled.x) ||
        !std::isfinite(scaled.y) || !std::isfinite(scaled.z)) {
        return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    return scaled;
}

void GunRuntime::setFirstPerson(bool firstPerson) {
    std::lock_guard lock(mMutex);
    if (mFirstPerson == firstPerson) return;
    mFirstPerson = firstPerson;
    mMuzzleSampleTime = -1.0;
    mThirdPersonViewValid = false;
    if (!mFirstPerson) {

        resetCameraAnimLocked();
    }
}

bool GunRuntime::prepareThirdPersonView(
    const std::string& gunId,
    const glm::mat4& hand,
    const glm::mat4& projection
) {
    std::lock_guard lock(mMutex);
    if (mFirstPerson || !mHoldingGun || !mCurrentGun || !mCurrentModel) return false;
    if (mCurrentGun->id.toString() != gunId) return false;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(hand[c][r]) || !std::isfinite(projection[c][r])) return false;
        }
    }
    mThirdPersonGunId = gunId;
    mThirdPersonHand = hand;
    mThirdPersonProjection = projection;
    mThirdPersonViewTime = monotonicNow();
    mThirdPersonViewValid = true;
    return true;
}

void GunRuntime::clearThirdPersonView() {
    std::lock_guard lock(mMutex);
    mThirdPersonViewValid = false;
}

bool GunRuntime::isInventoryFeedLocked() const {
    return mCurrentGun &&
           mCurrentGun->data.reload.type.value_or(pack::FeedType::Magazine) == pack::FeedType::Inventory;
}

bool GunRuntime::hasUnlimitedInventoryAmmoLocked() const {
    if (!mCurrentGun) return false;
    if (mCurrentGun->data.reload.infinite) return true;
    if (!mBridgeActive) return true;
    if (mIsCreative && mInvAmmo.creativeBox) return true;
    if (mGameTypeKnown && mIsCreative && !mConfig.creativeConsumeAmmo) return true;
    return false;
}

int GunRuntime::effectiveInventoryAmmoLocked() const {
    if (!mInvAmmo.valid) return 0;
    if (mIsCreative && mInvAmmo.creativeBox) return 9999;
    if (mGameTypeKnown && mIsCreative && !mConfig.creativeConsumeAmmo) {
        return mInvAmmo.totalCount > 0 ? mInvAmmo.totalCount : 9999;
    }
    return std::max(0, mInvAmmo.totalCount - mPendingConsumeTotal);
}

void GunRuntime::flushPendingAmmoConsumeLocked(double nowSeconds, bool force) {
    if (mPendingConsumeSlot < 0 || mPendingConsumeSlotCount <= 0) return;
    if (!force && (nowSeconds - mLastConsumeFlushTime) < 0.20) return;

    mPendingConsumeSlot = -1;
    mPendingConsumeSlotCount = 0;
    mLastConsumeFlushTime = nowSeconds;
}

void GunRuntime::resetCameraAnimLocked() {
    if (mRecoilSink && mWorldCameraAnimAvailable && mCameraRecoilEnabled &&
        (std::fabs(mCamAnimAppliedPitchDeg) > 1e-3f || std::fabs(mCamAnimAppliedYawDeg) > 1e-3f)) {
        const auto br = model::bedrockRecoilTurn({
            static_cast<double>(-mCamAnimAppliedPitchDeg),
            static_cast<double>(-mCamAnimAppliedYawDeg)
        });
        mRecoilSink(static_cast<float>(br.pitch), static_cast<float>(br.yaw));
    }
    mCamAnimAppliedPitchDeg = 0.0f;
    mCamAnimAppliedYawDeg = 0.0f;
}

void GunRuntime::updateCameraAnimLocked(double  , float dt) {

    if (mWorldCameraBonesHooked || !mWorldCameraAnimAvailable || !mCameraRecoilEnabled || !mRecoilSink) {
        mCamAnimAppliedPitchDeg = 0.0f;
        mCamAnimAppliedYawDeg = 0.0f;
        return;
    }
    const bool gunActive = (mCurrentGun != nullptr) && (!mHoldOnlyHud || !mBridgeActive || mHoldingGun);
    float targetPitchDeg = 0.0f;
    float targetYawDeg = 0.0f;
    bool hasBone = false;

    if (gunActive && !mRefitOpen && mFirstPerson) {
        if (auto it = mLatestPose.find("camera"); it != mLatestPose.end() && it->second.rotation) {
            const float zoom = mCurrentDisplay ? std::max(1.0f, mCurrentDisplay->ironZoom) : 1.2f;
            const glm::quat scaled = model::scaledCameraRotation(
                model::cameraBoneRotation(*it->second.rotation),
                std::clamp(mAimProgress, 0.0f, 1.0f),
                zoom
            );
            const glm::vec3 e = model::quaternionAngles(scaled);
            if (std::isfinite(e.x) && std::isfinite(e.y)) {
                targetPitchDeg = std::clamp(glm::degrees(e.x), -35.0f, 35.0f);
                targetYawDeg = std::clamp(glm::degrees(e.y), -35.0f, 35.0f);
                hasBone = (std::fabs(targetPitchDeg) > 1e-3f || std::fabs(targetYawDeg) > 1e-3f);
            }
        }
    }

    if (!hasBone && std::fabs(mCamAnimAppliedPitchDeg) <= 1e-3f && std::fabs(mCamAnimAppliedYawDeg) <= 1e-3f) {
        mCamAnimAppliedPitchDeg = 0.0f;
        mCamAnimAppliedYawDeg = 0.0f;
        return;
    }

    float stepP = targetPitchDeg - mCamAnimAppliedPitchDeg;
    float stepY = targetYawDeg - mCamAnimAppliedYawDeg;
    if (!hasBone && dt > 0.0f) {

        const float blend = std::clamp(dt * 18.0f, 0.15f, 1.0f);
        stepP *= blend;
        stepY *= blend;
        if (std::fabs(mCamAnimAppliedPitchDeg + stepP) < 0.01f) stepP = -mCamAnimAppliedPitchDeg;
        if (std::fabs(mCamAnimAppliedYawDeg + stepY) < 0.01f) stepY = -mCamAnimAppliedYawDeg;
    } else {
        stepP = std::clamp(stepP, -15.0f, 15.0f);
        stepY = std::clamp(stepY, -15.0f, 15.0f);
    }

    mCamAnimAppliedPitchDeg += stepP;
    mCamAnimAppliedYawDeg += stepY;
    if (std::fabs(stepP) > 1e-4f || std::fabs(stepY) > 1e-4f) {
        const auto br = model::bedrockRecoilTurn({static_cast<double>(stepP), static_cast<double>(stepY)});
        mRecoilSink(static_cast<float>(br.pitch), static_cast<float>(br.yaw));
    }
}

void GunRuntime::syncPlayerKinematics(const PlayerKinematics& kin, double nowSeconds) {
    std::lock_guard lock(mMutex);
    mKinValid = kin.valid;
    if (!kin.valid) {
        mWalkCapArmed = false;
        setWalkCapActive(false);
        mGameTypeKnown = false;
        mHasPrevPos = false;
        mHasTurnAngles = false;
        mLastTurnTime = -1.0;
        mTurnTickAccum = 0.0;
        mViewTurnBob = {};
        mLatestViewTurn = {};
        mLastKinTime = -1.0;
        mLastPosChangeTime = -1.0;
        mTickSpeed = 0.0f;
        mSmoothHorizSpeed = 0.0f;
        mSmoothFwdDot = 0.0f;
        mSmoothRightDot = 0.0f;
        mWalkMoving = false;
        mSprinting = false;
        mSprintCandidateSince = -1.0;
        mSprintDropSince = -1.0;
        mCrouching = false;
        mNativeCrawling = false;
        mInputUp = mInputDown = mInputLeft = mInputRight = false;
        mCrawling = false;
        return;
    }

    if (kin.gameType >= 0) {
        mGameTypeKnown = true;
        mIsCreative = (kin.gameType == 1);
    }

    const bool prevCrawling = mCrawling;
    mNativeCrawling = (kin.aabbHeight < 1.0f);
    mCrouching = (kin.aabbHeight >= 1.0f && kin.aabbHeight < 1.62f);
    const bool allowCrawl = !mCurrentGun || mCurrentGun->data.canCrawl;
    const bool gunActive = !mHoldOnlyHud || !mBridgeActive || mHoldingGun;
    mCrawling = (mCrawlRequested && allowCrawl && gunActive) || mNativeCrawling;

    if (std::isfinite(kin.pitchDeg) && std::isfinite(kin.yawDeg)) {
        mShotPitch = kin.pitchDeg;
        mShotYaw = std::remainder(kin.yawDeg, 360.0f);
        if (!mHasTurnAngles || mLastTurnTime < 0.0) {
            mViewTurnBob.initialize(kin.pitchDeg, kin.yawDeg);
            mHasTurnAngles = true;
            mLastTurnTime = nowSeconds;
            mTurnTickAccum = 0.0;
            mLatestViewTurn = {};
        } else {
            const double tdt = std::clamp(nowSeconds - mLastTurnTime, 0.0, 0.25);
            mLastTurnTime = nowSeconds;
            mTurnTickAccum += tdt;
            constexpr double kTickSec = 0.05;
            int steps = 0;
            while (mTurnTickAccum >= kTickSec && steps < 4) {
                mViewTurnBob.tick(kin.pitchDeg, kin.yawDeg, true);
                mTurnTickAccum -= kTickSec;
                steps++;
            }
            if (steps == 4 && mTurnTickAccum > kTickSec) mTurnTickAccum = 0.0;
            const float alpha = std::clamp(static_cast<float>(mTurnTickAccum / kTickSec), 0.0f, 1.0f);
            mLatestViewTurn = mViewTurnBob.frame(kin.pitchDeg, kin.yawDeg, alpha);
        }
    }

    if (!mHasPrevPos || mLastKinTime < 0.0) {
        mTickPosX = kin.posX;
        mTickPosY = kin.posY;
        mTickPosZ = kin.posZ;
        mLastKinTime = nowSeconds;
        mLastPosChangeTime = nowSeconds;
        mLastGroundedTime = nowSeconds;
        mHasPrevPos = true;
        mActualWalkDist = mWalkDist;
    } else {
        const double rawDt = nowSeconds - mLastKinTime;
        mLastKinTime = nowSeconds;

        if (rawDt >= 0.30) {

            mTickPosX = kin.posX;
            mTickPosY = kin.posY;
            mTickPosZ = kin.posZ;
            mLastPosChangeTime = nowSeconds;
            mTickSpeed = 0.0f;
            mSmoothHorizSpeed = 0.0f;
            mWalkMoving = false;
            mSprinting = false;
            mSprintCandidateSince = -1.0;
            mSprintDropSince = -1.0;
            mInputUp = mInputDown = mInputLeft = mInputRight = false;
            mSmoothFwdDot = mSmoothRightDot = 0.0f;
            mActualWalkDist = mWalkDist;
        } else if (rawDt > 0.0) {
            const float dt = static_cast<float>(std::min(rawDt, 0.05));
            const float dx = kin.posX - mTickPosX;
            const float dy = kin.posY - mTickPosY;
            const float dz = kin.posZ - mTickPosZ;
            const float stepDist = std::hypot(dx, dz);

            if (stepDist > 1e-4f) {
                const double tickElapsed = std::max(0.001, nowSeconds - mLastPosChangeTime);
                mTickPosX = kin.posX;
                mTickPosY = kin.posY;
                mTickPosZ = kin.posZ;
                mLastPosChangeTime = nowSeconds;

                if (stepDist >= 2.5f) {

                    mTickSpeed = 0.0f;
                    mSmoothHorizSpeed = 0.0f;
                    mWalkMoving = false;
                    mSprinting = false;
                    mSprintCandidateSince = -1.0;
                    mSprintDropSince = -1.0;
                    mActualWalkDist = mWalkDist;
                } else {

                    const int ticks = std::clamp(static_cast<int>(std::lround(tickElapsed / 0.05)), 1, 6);
                    float rawTickSpeed = stepDist / (static_cast<float>(ticks) * 0.05f);

                    if (kin.hasPosPrev) {
                        const float prevStep = std::hypot(kin.posX - kin.prevPosX, kin.posZ - kin.prevPosZ);
                        if (prevStep > 1e-4f && prevStep < 2.5f) {
                            const float prevSpeed = prevStep * 20.0f;
                            if (std::fabs(prevSpeed - rawTickSpeed) < 3.0f) {
                                rawTickSpeed = prevSpeed;
                            }
                        }
                    }
                    rawTickSpeed = std::clamp(rawTickSpeed, 0.0f, 16.0f);

                    const float tickAlpha = (mTickSpeed < 0.15f) ? 0.55f : 0.42f;
                    mTickSpeed += (rawTickSpeed - mTickSpeed) * tickAlpha;

                    mActualWalkDist += static_cast<double>(stepDist) * 0.6;

                    if (stepDist > 0.005f) {
                        const float yawRad = glm::radians(kin.yawDeg);
                        const float fwdX = -std::sin(yawRad);
                        const float fwdZ = std::cos(yawRad);
                        const float rightX = -std::cos(yawRad);
                        const float rightZ = -std::sin(yawRad);
                        const float inv = 1.0f / stepDist;
                        const float fDot = (dx * fwdX + dz * fwdZ) * inv;
                        const float rDot = (dx * rightX + dz * rightZ) * inv;
                        const float dirAlpha = mWalkMoving ? 0.32f : 0.65f;
                        mSmoothFwdDot += (fDot - mSmoothFwdDot) * dirAlpha;
                        mSmoothRightDot += (rDot - mSmoothRightDot) * dirAlpha;

                        mInputUp = mInputUp ? (mSmoothFwdDot > 0.22f) : (mSmoothFwdDot > 0.45f);
                        mInputDown = mInputDown ? (mSmoothFwdDot < -0.22f) : (mSmoothFwdDot < -0.45f);
                        mInputRight = mInputRight ? (mSmoothRightDot > 0.22f) : (mSmoothRightDot > 0.45f);
                        mInputLeft = mInputLeft ? (mSmoothRightDot < -0.22f) : (mSmoothRightDot < -0.45f);

                        if (!mInputUp && !mInputDown && !mInputLeft && !mInputRight) {
                            if (std::fabs(mSmoothFwdDot) >= std::fabs(mSmoothRightDot)) {
                                mInputUp = (mSmoothFwdDot >= 0.0f);
                                mInputDown = !mInputUp;
                            } else {
                                mInputRight = (mSmoothRightDot >= 0.0f);
                                mInputLeft = !mInputRight;
                            }
                        }
                    }

                    const bool flatTick = (std::fabs(dy) < 0.08f) && (std::fabs(kin.velY) < 0.16f);
                    const bool stairStepUp = (dy > 0.0f && dy <= 0.65f) && (kin.velY <= 0.16f);
                    const bool slopeStepDown = (dy < 0.0f && dy >= -0.60f) && (kin.velY >= -0.35f);
                    if (flatTick || stairStepUp || slopeStepDown) {
                        mLastGroundedTime = nowSeconds;
                        mOnGround = true;
                    } else if ((nowSeconds - mLastGroundedTime) > 0.22) {
                        mOnGround = false;
                    }
                }
            } else {

                if (std::fabs(dy) > 0.06f) {
                    mTickPosY = kin.posY;
                }
                if (std::fabs(dy) < 0.06f && std::fabs(kin.velY) < 0.14f) {
                    mLastGroundedTime = nowSeconds;
                    mOnGround = true;
                } else if ((nowSeconds - mLastGroundedTime) > 0.22) {
                    mOnGround = false;
                }

                if ((nowSeconds - mLastPosChangeTime) > 0.115) {
                    mTickSpeed *= std::exp(-dt / 0.045f);
                    if (mTickSpeed < 0.04f) mTickSpeed = 0.0f;
                }
            }

            const float speedAlpha = 1.0f - std::exp(-dt / 0.065f);
            mSmoothHorizSpeed += (mTickSpeed - mSmoothHorizSpeed) * speedAlpha;
            if (mSmoothHorizSpeed < 0.03f && mTickSpeed < 0.03f) {
                mSmoothHorizSpeed = 0.0f;
            }

            if (mSmoothHorizSpeed > 0.05f) {
                const double baseStep = static_cast<double>(mSmoothHorizSpeed) * static_cast<double>(dt) * 0.6;
                const double targetWalk = mActualWalkDist + static_cast<double>(mSmoothHorizSpeed) * 0.025 * 0.6;
                const double phaseErr = std::clamp(targetWalk - mWalkDist, -0.35, 0.35);
                const double step = std::clamp(
                    baseStep + phaseErr * 2.5 * static_cast<double>(dt),
                    0.0,
                    baseStep * 1.4 + 0.008
                );
                mWalkDist += step;
            } else {
                mActualWalkDist = mWalkDist;
            }

            if (!mWalkMoving && mSmoothHorizSpeed >= 0.35f) {
                mWalkMoving = true;
            } else if (mWalkMoving && mSmoothHorizSpeed < 0.18f) {
                mWalkMoving = false;
                mInputUp = mInputDown = mInputLeft = mInputRight = false;
                mSmoothFwdDot = 0.0f;
                mSmoothRightDot = 0.0f;
            }

            const bool canSprint = mWalkMoving && mInputUp && !mAiming && !mCrawling &&
                                   !mCrouching && !mReloading && !mFireHeld;
            if (!canSprint) {
                mSprinting = false;
                mSprintCandidateSince = -1.0;
                mSprintDropSince = -1.0;
            } else if (!mSprinting) {
                mSprintDropSince = -1.0;
                if (mTickSpeed >= 5.00f) {
                    if (mSprintCandidateSince < 0.0) mSprintCandidateSince = nowSeconds;
                    if ((nowSeconds - mSprintCandidateSince) >= 0.08) {
                        mSprinting = true;
                        mSprintCandidateSince = -1.0;
                    }
                } else {
                    mSprintCandidateSince = -1.0;
                }
            } else {
                mSprintCandidateSince = -1.0;
                if (mTickSpeed < 4.55f) {
                    if (mSprintDropSince < 0.0) mSprintDropSince = nowSeconds;
                    if ((nowSeconds - mSprintDropSince) >= 0.09) {
                        mSprinting = false;
                        mSprintDropSince = -1.0;
                    }
                } else {
                    mSprintDropSince = -1.0;
                }
            }
        }
    }

    if (prevCrawling != mCrawling) mRevision++;
}

void GunRuntime::syncInventoryAmmo(const InventoryAmmoState& inv) {
    std::lock_guard lock(mMutex);
    const int prevEff = effectiveInventoryAmmoLocked();
    const bool prevCreative = mInvAmmo.creativeBox;

    if (inv.valid && mLastObservedInvTotal >= 0 && inv.queriedAmmoId == mInvAmmo.queriedAmmoId) {
        const int serverDrop = mLastObservedInvTotal - inv.totalCount;
        if (serverDrop > 0 && mPendingConsumeTotal > 0) {
            mPendingConsumeTotal = std::max(0, mPendingConsumeTotal - serverDrop);
        } else if (inv.totalCount > mLastObservedInvTotal) {

            mPendingConsumeTotal = 0;
        }
    } else if (inv.queriedAmmoId != mInvAmmo.queriedAmmoId) {
        mPendingConsumeTotal = 0;
    }

    mInvAmmo = inv;
    mLastObservedInvTotal = inv.valid ? inv.totalCount : -1;
    if (inv.valid) {
        if (mOwnedAttachments != inv.ownedAttachments || !mHasInvScan) {
            mOwnedAttachments = inv.ownedAttachments;
            mHasInvScan = true;
            if (mRefitOpen) mRevision++;
        }
        if (mInvItemCounts != inv.itemCounts) {
            mInvItemCounts = inv.itemCounts;
            if (mWbOpen) mRevision++;
        }
    }

    if (isInventoryFeedLocked()) {
        const int newEff = effectiveInventoryAmmoLocked();
        mAmmo = newEff;
        if (newEff != prevEff || inv.creativeBox != prevCreative) {
            ensureHudImageLocked(mCurrentDisplay, newEff == 0 && !hasUnlimitedInventoryAmmoLocked());
            mRevision++;
        }
    } else if (prevEff != effectiveInventoryAmmoLocked() || inv.creativeBox != prevCreative) {
        mRevision++;
    }
}

std::string GunRuntime::desiredInventoryAmmoId() const {
    std::lock_guard lock(mMutex);

    if (!mCurrentGun || !mCurrentGun->data.ammoId) return {};
    if (mHoldOnlyHud && mBridgeActive && !mHoldingGun) return {};
    return mCurrentGun->data.ammoId->toString();
}

bool GunRuntime::hasUnlimitedReserveLocked() const {
    if (!mCurrentGun) return true;
    if (mCurrentGun->data.reload.infinite) return true;
    if (!mBridgeActive) return true;
    if (mIsCreative && mInvAmmo.creativeBox) return true;
    if (!mGameTypeKnown) return true;
    if (mIsCreative && !mConfig.creativeConsumeAmmo) return true;
    return false;
}

void GunRuntime::saveCurrentMagStateLocked() {
    if (!mCurrentGun || isInventoryFeedLocked() || (mBridgeActive && mHeldInstanceKey.empty())) return;
    mSavedGunMags[itemStateKeyLocked()] = SavedMagState{
        mAmmo,
        mBarrel,
        mFireModeIdx,
        mHeatState.amount
    };
}

bool GunRuntime::isCrawlOverrideActive() const {
    std::lock_guard lock(mMutex);
    if (!mCrawlRequested) return false;
    if (mHoldOnlyHud && mBridgeActive && !mHoldingGun) return false;
    if (mCurrentGun && !mCurrentGun->data.canCrawl) return false;
    return true;
}

bool GunRuntime::isGunActiveForPitchClamp() const {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun) return false;
    if (mHoldOnlyHud && mBridgeActive && !mHoldingGun) return false;
    return true;
}

bool GunRuntime::isCrawling() const {
    std::lock_guard lock(mMutex);
    return mCrawling;
}

void GunRuntime::setAdsLowSensEnabled(bool enabled) {
    std::lock_guard lock(mMutex);
    mAdsLowSensEnabled = enabled;
}

void GunRuntime::setServerBallisticsEnabled(bool enabled) {
    std::lock_guard lock(mMutex);
    mServerBallisticsEnabled = enabled;
}

void GunRuntime::setConfig(const AndroidTaczConfig& cfg) {
    std::lock_guard lock(mMutex);

    const bool serverChanged =
        mConfig.destroyGlass != cfg.destroyGlass ||
        mConfig.explosiveBreaksBlocks != cfg.explosiveBreaksBlocks ||
        mConfig.igniteBlock != cfg.igniteBlock ||
        mConfig.igniteEntity != cfg.igniteEntity ||
        mConfig.creativeConsumeAmmo != cfg.creativeConsumeAmmo ||
        mConfig.soundAlertDistance != cfg.soundAlertDistance ||
        mConfig.targetSoundDistance != cfg.targetSoundDistance ||
        mConfig.damageCounterResetSec != cfg.damageCounterResetSec ||
        mConfig.hitMarkerEnable != cfg.hitMarkerEnable ||
        mConfig.killAmountEnable != cfg.killAmountEnable;
    mConfig = cfg;
    mAimToggleMode = !cfg.holdToAim;
    if (!cfg.enableCrawl && mCrawlRequested) {
        mCrawlRequested = false;
        mCrawling = mNativeCrawling;
    }
    if (serverChanged) {
        mConfigSyncPending = true;
        mLastCfgSyncTime = -10.0;
    }
    mRevision++;
}

AndroidTaczConfig GunRuntime::config() const {
    std::lock_guard lock(mMutex);
    return mConfig;
}

void GunRuntime::queueServerConfigSync() {
    std::lock_guard lock(mMutex);
    mConfigSyncPending = true;
    mLastCfgSyncTime = -10.0;
}

void GunRuntime::triggerOpenWorkbench(const char* kind) {
    if (!kind || !*kind) return;
    openNativeWorkbench(kind);
}

void GunRuntime::resetAllLoadouts() {
    std::lock_guard lock(mMutex);
    mGunLoadouts.clear();
    mActiveInstalled = {};
    mScopeZoomIndex = 0;
    refreshAttachmentStateLocked(true);
    saveLoadoutsToDiskLocked();
    mRevision++;
}

std::optional<std::string> GunRuntime::readAssetFile(const std::string& assetPath) const {
    std::lock_guard lock(mMutex);
    return mRegistry.readFile(assetPath);
}

float GunRuntime::nextRandomUnitLocked() {
    uint64_t x = mRngState;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    mRngState = x ? x : 0x9E3779B97F4A7C15ULL;
    return static_cast<float>((x >> 40) & 0xFFFFFFu) / static_cast<float>(0x1000000u);
}

std::optional<std::string> GunRuntime::resolveSoundAssetLocked(const pack::ResourceId& soundId) const {
    const std::string direct = pack::assetPath(soundId, "tacz_sounds", ".ogg");
    if (mRegistry.hasFile(direct)) return direct;

    if (mCurrentGun && soundId.path.find('/') == std::string::npos) {
        pack::ResourceId scoped{soundId.ns, mCurrentGun->id.path + "/" + soundId.path};
        const std::string scopedPath = pack::assetPath(scoped, "tacz_sounds", ".ogg");
        if (mRegistry.hasFile(scopedPath)) return scopedPath;
    }

    const size_t slash = soundId.path.rfind('/');
    const std::string stem = (slash == std::string::npos) ? soundId.path : soundId.path.substr(slash + 1);
    if (auto it = mSoundStemMap.find(stem); it != mSoundStemMap.end() && !it->second.empty()) {
        return it->second;
    }
    return std::nullopt;
}

bool GunRuntime::animHasPlayableSoundsLocked(std::string_view animName) const {
    auto it = mAnimations.find(std::string(animName));
    if (it == mAnimations.end() || it->second.sounds.empty()) return false;
    for (const auto& k : it->second.sounds) {
        if (resolveSoundAssetLocked(k.sound).has_value()) return true;
    }
    return false;
}

void GunRuntime::playSoundResourceLocked(const pack::ResourceId& soundId, float volume, float pitch) {

    if (mBridgeActive && mHoldOnlyHud && !mHoldingGun && !mWbOpen) return;
    auto asset = resolveSoundAssetLocked(soundId);
    if (!asset) return;
    mLastSound = soundId.toString();
    if (!mSoundSink) return;
    mSoundSink(*asset, volume, pitch);
}

void GunRuntime::playDisplaySoundLocked(std::string_view key, float fallbackVol) {
    if (!mCurrentDisplay) return;
    const std::string k(key);
    if (mCurrentDisplay->mutedSounds.contains(k)) return;

    std::optional<pack::ResourceId> sid;
    if (auto it = mCurrentDisplay->sounds.find(k); it != mCurrentDisplay->sounds.end()) {
        sid = it->second;
    } else if (k == "dry_fire") {
        sid = pack::ResourceId{"tacz", "dry_fire"};
    } else if (k == "fire_select") {
        sid = pack::ResourceId{"tacz", "fire_select"};
    }
    if (!sid) return;

    float vol = fallbackVol;
    float pitch = 1.0f;
    if (auto dit = mCurrentDisplay->soundData.find(k); dit != mCurrentDisplay->soundData.end()) {
        vol = dit->second.resolveVolume(fallbackVol, nextRandomUnitLocked());
        pitch = dit->second.resolvePitch(1.0f, nextRandomUnitLocked());
    } else if (k == "shoot") {

        pitch = 0.97f + nextRandomUnitLocked() * 0.06f;
    }
    playSoundResourceLocked(*sid, vol, pitch);
}

void GunRuntime::dispatchAnimSoundsLocked(const std::string& animName, double from, double to) {
    if (from == to) return;
    auto it = mAnimations.find(animName);
    if (it == mAnimations.end() || it->second.sounds.empty()) return;
    const auto& keys = it->second.sounds;
    auto range = [&](double a, double b) {
        for (const auto& k : keys) {
            if (k.time >= a && k.time <= b) {
                playSoundResourceLocked(k.sound, 0.95f, 1.0f);
            }
        }
    };
    if (from > to && from <= keys.back().time) {
        range(0.0, to);
        to = keys.back().time;
    }
    range(from, to);
}

void GunRuntime::ensureModelAssetLocked(const pack::ResourceId& displayId, const pack::GunDisplay* display) {
    mCurrentModel.reset();
    if (!display || !display->model || !display->texture) return;

    const std::string key = displayId.toString();
    if (auto it = mModelCache.find(key); it != mModelCache.end()) {
        mModelLru.splice(mModelLru.begin(), mModelLru, it->second);
        mCurrentModel = *it->second;
        return;
    }

    constexpr size_t kMaxCachedModels = 3;
    const std::string geoPath = pack::assetPath(*display->model, "geo_models", ".json");
    auto geoText = mRegistry.readFile(geoPath);
    if (!geoText || geoText->empty()) {
        logWarn("[model] Missing geo file: " + geoPath);
        return;
    }

    const std::string texPath = pack::assetPath(*display->texture, "textures", ".png");
    auto texBytes = mRegistry.readFile(texPath);
    if (!texBytes || texBytes->empty()) {
        logWarn("[model] Missing gun texture: " + texPath);
        return;
    }

    int tw = 0, th = 0, tc = 0;
    unsigned char* pixels = stbi_load_from_memory(
        reinterpret_cast<const unsigned char*>(texBytes->data()),
        static_cast<int>(texBytes->size()),
        &tw, &th, &tc, 4
    );
    if (!pixels || tw <= 0 || th <= 0) {
        if (pixels) stbi_image_free(pixels);
        logWarn("[model] Failed to decode PNG: " + texPath);
        return;
    }

    auto asset = std::make_shared<GunModelAsset>();
    asset->assetKey = mNextAssetKey++;
    asset->displayId = key;
    asset->gunTexture.width = tw;
    asset->gunTexture.height = th;
    asset->gunTexture.rgba.assign(pixels, pixels + static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u);
    stbi_image_free(pixels);

    try {
        asset->geo = model::parseGeoModel(pack::parseJsonText(*geoText));

        asset->rigid = model::compileRigidGunModel(asset->geo, false);
    } catch (const std::exception& e) {
        logWarn("[model] Parse failed for " + geoPath + ": " + e.what());
        return;
    }

    const auto& geo = asset->geo;
    asset->idleView = model::positioningInverse(geo, geo.path(geo.find("idle_view")));
    const int ironIdx = geo.find("iron_view");
    asset->ironView = (ironIdx >= 0) ? model::positioningInverse(geo, geo.path(ironIdx)) : asset->idleView;

    const int refitRootIdx = geo.find(std::string(model::refitViewNode(model::refitview::None)));
    if (refitRootIdx >= 0) {
        asset->hasRefitWhole = true;
        asset->refitWhole = model::positioningInverse(geo, geo.path(refitRootIdx));
    } else {
        asset->hasRefitWhole = false;
        asset->refitWhole = asset->idleView;
    }
    static constexpr std::array<const char*, 6> kAttachPosBones = {
        "scope_pos", "muzzle_pos", "stock_pos", "grip_pos", "laser_pos", "extended_mag_pos"
    };
    for (size_t i = 0; i < 6; ++i) {
        const int rIdx = geo.find(std::string(model::refitViewNode(static_cast<int>(i))));
        asset->refitViews[i] = (rIdx >= 0)
            ? model::positioningInverse(geo, geo.path(rIdx))
            : asset->refitWhole;
        asset->attachLocatorBones[i] = geo.find(kAttachPosBones[i]);
    }

    asset->shellWindows = model::shell::windows(geo);
    asset->shellSettings = display->shell;
    if (mCurrentGun && !asset->shellWindows.empty() && asset->shellSettings && model::shell::valid(*asset->shellSettings)) {
        asset->shellAsset = loadShellModelLocked(mCurrentGun->id);
    }

    asset->gunLaserBone = model::laser::gunLaserBone(geo);
    if (asset->gunLaserBone >= 0) {
        asset->gunLaserConfig = gun::laser::configOf(display->raw);
    }

    asset->armPaths[0] = geo.path(geo.find("lefthand_pos"));
    asset->armPaths[1] = geo.path(geo.find("righthand_pos"));
    asset->muzzleBone = geo.find("muzzle_flash");
    asset->idleModelFov = std::clamp(display->modelFov, 25.0f, 110.0f);
    asset->zoomModelFov = std::clamp(display->zoomModelFov, 15.0f, 110.0f);
    asset->ironZoom = std::max(1.0f, display->ironZoom);
    asset->ads = display->ads;
    asset->enableTransparency = display->enableTransparency;
    asset->thirdPersonScale = display->transformScale.thirdperson;

    if (display->muzzleFlash) {
        if (std::isfinite(display->muzzleFlash->scale) && display->muzzleFlash->scale > 0.0f) {
            asset->muzzleScale = display->muzzleFlash->scale;
        }
        if (display->muzzleFlash->texture) {
            const std::string fp = pack::assetPath(*display->muzzleFlash->texture, "textures", ".png");
            if (auto fb = mRegistry.readFile(fp); fb && !fb->empty()) {
                int fw = 0, fh = 0, fc = 0;
                if (unsigned char* fpixels = stbi_load_from_memory(
                        reinterpret_cast<const unsigned char*>(fb->data()),
                        static_cast<int>(fb->size()), &fw, &fh, &fc, 4)) {
                    if (fw > 0 && fh > 0) {
                        asset->muzzleTexture.width = fw;
                        asset->muzzleTexture.height = fh;
                        asset->muzzleTexture.rgba.assign(
                            fpixels, fpixels + static_cast<size_t>(fw) * static_cast<size_t>(fh) * 4u
                        );
                    }
                    stbi_image_free(fpixels);
                }
            }
        }
    }

    while (mModelLru.size() >= kMaxCachedModels) {
        mModelCache.erase(mModelLru.back()->displayId);
        mModelLru.pop_back();
    }
    mModelLru.push_front(asset);
    mModelCache.emplace(key, mModelLru.begin());
    mCurrentModel = std::move(asset);

    logInfo(
        "[model] Loaded " + key + ": " + std::to_string(mCurrentModel->geo.bones.size()) +
        " bones, " + std::to_string(mCurrentModel->rigid.groups.size()) + " groups (" +
        std::to_string(tw) + "x" + std::to_string(th) + ")"
    );
}

void GunRuntime::logInfo(const std::string& msg) const {
    if (mInfo) mInfo(msg);
}

std::shared_ptr<const ShellModelAsset> GunRuntime::loadShellModelLocked(const pack::ResourceId& gunId) {
    try {
        auto loaded = pack::loadShellAssets(mRegistry, gunId);
        const std::string cacheKey = loaded.modelId.toString() + "|" + loaded.textureId.toString();
        if (auto it = mShellModelCache.find(cacheKey); it != mShellModelCache.end()) {
            return it->second;
        }
        int tw = 0, th = 0, tc = 0;
        unsigned char* pixels = stbi_load_from_memory(
            reinterpret_cast<const unsigned char*>(loaded.png.data()),
            static_cast<int>(loaded.png.size()),
            &tw, &th, &tc, 4
        );
        if (!pixels || tw <= 0 || th <= 0) {
            if (pixels) stbi_image_free(pixels);
            return nullptr;
        }
        auto sh = std::make_shared<ShellModelAsset>();
        sh->assetKey = mNextAssetKey++;
        sh->modelId = loaded.modelId.toString();
        sh->texture.width = tw;
        sh->texture.height = th;
        sh->texture.rgba.assign(pixels, pixels + static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u);
        stbi_image_free(pixels);
        sh->geo = std::move(loaded.model);
        sh->rigid = model::compileRigidGunModel(sh->geo, false);
        mShellModelCache.emplace(cacheKey, sh);
        return sh;
    } catch (...) {
        return nullptr;
    }
}

std::shared_ptr<const AttachmentModelAsset> GunRuntime::loadAttachmentModelLocked(const pack::ResourceId& attId) {
    const std::string key = attId.toString();
    if (auto it = mAttModelCache.find(key); it != mAttModelCache.end()) {
        return it->second;
    }

    if (mAttModelCache.size() >= 24) {
        for (auto it = mAttModelCache.begin(); it != mAttModelCache.end() && mAttModelCache.size() >= 24;) {
            if (!it->second || it->second.use_count() == 1) it = mAttModelCache.erase(it);
            else ++it;
        }
    }
    const auto* entry = mRegistry.attachment(attId);
    const auto* disp = (entry && entry->index.display) ? mRegistry.attachmentDisplay(*entry->index.display) : nullptr;
    if (!entry || !disp) {
        mAttModelCache.emplace(key, nullptr);
        return nullptr;
    }
    try {
        auto loaded = pack::loadOptionalAttachmentAssets(mRegistry, attId);
        if (!loaded) {

            mAttModelCache.emplace(key, nullptr);
            return nullptr;
        }
        int tw = 0, th = 0, tc = 0;
        unsigned char* pixels = stbi_load_from_memory(
            reinterpret_cast<const unsigned char*>(loaded->png.data()),
            static_cast<int>(loaded->png.size()),
            &tw, &th, &tc, 4
        );
        if (!pixels || tw <= 0 || th <= 0) {
            if (pixels) stbi_image_free(pixels);
            mAttModelCache.emplace(key, nullptr);
            return nullptr;
        }
        auto ma = std::make_shared<AttachmentModelAsset>();
        ma->assetKey = mNextAssetKey++;
        ma->attachmentId = key;
        ma->texture.width = tw;
        ma->texture.height = th;
        ma->texture.rgba.assign(pixels, pixels + static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u);
        stbi_image_free(pixels);
        ma->geo = std::move(loaded->model);
        ma->rigid = model::compileRigidGunModel(ma->geo, false);
        ma->mountOffset = disp->mountOffset;
        if (disp->adapter) ma->adapterNode = *disp->adapter;
        ma->isScope = disp->scope;
        ma->isSight = disp->sight;
        ma->showMuzzle = disp->showMuzzle;
        ma->showMount = disp->showMount;
        ma->extendedMagLevel = entry->data.extendedMagLevel;
        ma->idleScopeHeightAdjust = disp->idleScopeHeightAdjust;
        ma->muzzleFlashOffset = disp->muzzleFlashOffset;
        ma->zoom = disp->zoom;
        ma->viewsFov = disp->viewsFov;
        ma->views = disp->views;
        ma->laserBones = model::laser::attachmentLaserBones(ma->geo);
        if (!ma->laserBones.empty()) {
            ma->laserConfig = gun::laser::configOf(disp->raw);
        }

        if (ma->isScope || ma->isSight) {
            ma->oculars = model::scope::collectOculars(ma->geo);
            ma->scopeLens = model::scope::parseScopeLensConfig(disp->raw);
        }
        mAttModelCache.emplace(key, ma);
        return ma;
    } catch (const std::exception& e) {
        logWarn("[att] Skip model " + key + ": " + e.what());
        mAttModelCache.emplace(key, nullptr);
        return nullptr;
    }
}

void GunRuntime::rebuildCompatibleAttachmentsLocked() {
    for (auto& v : mCompatAtts) v.clear();
    if (!mCurrentGun) return;

    const std::string gunIdStr = mCurrentGun->id.toString();
    const auto& gunData = mCurrentGun->data;
    auto isBuiltInForSlot = [&](const pack::ResourceId& id, size_t slot) {
        if (slot >= gunData.builtInAttachments.size()) return false;
        const auto& spec = gunData.builtInAttachments[slot];
        if (!spec) return false;
        if (spec->displayAttachment && *spec->displayAttachment == id) return true;
        if (spec->defaultAttachment && *spec->defaultAttachment == id) return true;
        return std::find(spec->attachments.begin(), spec->attachments.end(), id) != spec->attachments.end();
    };

    for (const auto& [attId, entry] : mRegistry.attachments()) {
        const std::string attIdStr = attId.toString();
        for (size_t s = 0; s < gun::RenderAttachmentSlots; ++s) {
            const auto& names = gun::AttachmentTypes[s];
            if (entry.index.type != names.serialized && entry.index.type != names.constant) {
                continue;
            }
            const bool builtIn = isBuiltInForSlot(attId, s);
            if (entry.index.hidden && !builtIn) break;

            if (builtIn || gun::allowAttachment(gunIdStr, attIdStr, names.constant, mAttTags,
                                                &mCurrentGun->data.allowAttachmentTypes)) {
                mCompatAtts[s].push_back(attId);
            }
            break;
        }
    }
    for (size_t s = 0; s < 6; ++s) {
        std::sort(mCompatAtts[s].begin(), mCompatAtts[s].end(),
                  [](const pack::ResourceId& a, const pack::ResourceId& b) {
                      return a.toString() < b.toString();
                  });
    }
    char logBuf[160];
    std::snprintf(
        logBuf, sizeof(logBuf),
        "[att] %s compat: SCP=%zu MUZ=%zu STK=%zu GRP=%zu LSR=%zu MAG=%zu (ruleTags=%zu)",
        gunIdStr.c_str(),
        mCompatAtts[0].size(), mCompatAtts[1].size(), mCompatAtts[2].size(),
        mCompatAtts[3].size(), mCompatAtts[4].size(), mCompatAtts[5].size(),
        mAttTags.size()
    );
    logInfo(logBuf);
}

void GunRuntime::refreshAttachmentStateLocked(bool adjustMagCapacity) {
    mActiveRenderAtts = {};
    mActiveAttModels = {};
    mActiveGunState = {};
    mEffStats = {};
    mDiagramStats = {};
    if (!mCurrentGun) return;

    const auto& gd = mCurrentGun->data;
    const auto& b = gd.bullet;

    for (size_t s = 0; s < 6; ++s) {
        if (mActiveInstalled[s].empty()) continue;
        const auto installedId = pack::ResourceId::parse(mActiveInstalled[s]);
        const bool builtIn = installedId && pack::isAllowedVirtualOem(gd, *installedId, s);
        if (!builtIn && !gun::allowAttachment(mCurrentGun->id.toString(), mActiveInstalled[s],
                                              gun::AttachmentTypes[s].constant,
                                              mAttTags, &gd.allowAttachmentTypes)) {
            mActiveInstalled[s].clear();
        }
    }

    gun::InstalledAttachments effectiveInstalled = mActiveInstalled;
    for (size_t s = 0; s < gun::RenderAttachmentSlots; ++s) {
        if (!effectiveInstalled[s].empty() && effectiveInstalled[s] != gun::EmptyAttachment) continue;
        const auto& spec = gd.builtInAttachments[s];
        if (spec && spec->defaultAttachment && mRegistry.attachment(*spec->defaultAttachment)) {
            effectiveInstalled[s] = spec->defaultAttachment->toString();
        }
    }
    mActiveRenderAtts = pack::resolveRenderAttachments(mRegistry, gd, effectiveInstalled);
    model::applyAttachmentRenderState(mActiveGunState, mRegistry, mActiveRenderAtts);

    for (size_t s = 0; s < 6; ++s) {
        if (mActiveRenderAtts[s]) {
            mActiveAttModels[s] = loadAttachmentModelLocked(*mActiveRenderAtts[s]);
        }
    }

    std::vector<gun::StaticModifier> adsMods, rpmMods, dmgMods, spdMods, pierceMods;
    std::vector<gun::StaticModifier> hsMods, armorMods, kbMods, inaccMods, aimInaccMods;
    std::vector<gun::StaticModifier> recPitchMods, recYawMods;

    bool silenced = false;
    float flashScale = 1.0f;
    float flashOffset = 0.0f;
    int extMagLvl = 0;
    float meleeDmg = 5.5f;
    float meleeRange = 2.8f;
    float meleeKb = 0.65f;

    for (size_t s = 0; s < 6; ++s) {
        if (!mActiveRenderAtts[s]) continue;
        const auto* entry = mRegistry.attachment(*mActiveRenderAtts[s]);
        if (!entry) continue;
        const auto& raw = entry->data.raw;
        const auto* disp = entry->index.display ? mRegistry.attachmentDisplay(*entry->index.display) : nullptr;

        auto pushIfActive = [](std::vector<gun::StaticModifier>& dst, const gun::StaticModifier& m) {
            if (m.addend != 0.0 || m.percent != 0.0 || m.multiplier != 1.0 || m.scripted) {
                dst.push_back(m);
            }
        };
        pushIfActive(adsMods, gun::propertyModifier(raw, "ads", "ads_addend"));
        pushIfActive(rpmMods, gun::propertyModifier(raw, "rpm"));
        pushIfActive(dmgMods, gun::propertyModifier(raw, "damage"));
        pushIfActive(spdMods, gun::propertyModifier(raw, "ammo_speed"));
        pushIfActive(pierceMods, gun::propertyModifier(raw, "pierce"));
        pushIfActive(hsMods, gun::propertyModifier(raw, "head_shot"));
        pushIfActive(armorMods, gun::propertyModifier(raw, "armor_ignore"));
        pushIfActive(kbMods, gun::propertyModifier(raw, "knockback"));
        pushIfActive(inaccMods, gun::propertyModifier(raw, "inaccuracy", "inaccuracy_addend"));
        pushIfActive(aimInaccMods, gun::propertyModifier(raw, "aim_inaccuracy"));

        if (const auto* rec = gun::effectField(raw, "recoil"); rec && rec->is_object()) {
            pushIfActive(recPitchMods, gun::propertyModifier(*rec, "pitch"));
            pushIfActive(recYawMods, gun::propertyModifier(*rec, "yaw"));
        } else if (const auto* legacyRec = gun::effectField(raw, "recoil_modifier"); legacyRec && legacyRec->is_object()) {
            const double p = gun::effectNumber(gun::effectField(*legacyRec, "pitch"), 0.0);
            const double y = gun::effectNumber(gun::effectField(*legacyRec, "yaw"), 0.0);
            if (p != 0.0) recPitchMods.push_back({0.0, p, 1.0, false, {}});
            if (y != 0.0) recYawMods.push_back({0.0, y, 1.0, false, {}});
        }

        if (s == 1) {
            silenced = gun::useSilenceSound(&raw);
            flashScale = std::clamp(gun::muzzleFlashScale(&raw), 0.0f, 3.0f);
            if (disp && std::isfinite(disp->muzzleFlashOffset)) {
                flashOffset = disp->muzzleFlashOffset;
            }
        }
        if (s == 5) {
            extMagLvl = gun::extendedMagLevel(entry->data.extendedMagLevel);
        }
        if (entry->data.melee) {
            const auto& ml = *entry->data.melee;
            if (ml.damage > 0.1f) meleeDmg = std::max(meleeDmg, ml.damage + 2.5f);
            if (ml.distance > 0.1f) meleeRange = std::max(meleeRange, 2.0f + ml.distance);
            if (ml.knockback > 0.0f) meleeKb = std::max(meleeKb, ml.knockback);
        }
    }

    float baseHip = 2.0f;
    float baseAim = 0.25f;
    if (gd.inaccuracy) {
        if (auto it = gd.inaccuracy->find(pack::InaccuracyType::Stand); it != gd.inaccuracy->end()) baseHip = it->second;
        if (auto it = gd.inaccuracy->find(pack::InaccuracyType::Aim); it != gd.inaccuracy->end()) baseAim = it->second;
    }
    const float baseHs = (b.extraDamage && b.extraDamage->headShotMultiplier > 0.1f)
        ? b.extraDamage->headShotMultiplier : 1.5f;
    const float baseArmor = b.extraDamage ? b.extraDamage->armorIgnore : 0.0f;
    const int baseRpm = std::max(30, gd.rpm);
    const float baseAds = std::max(0.04f, gd.aimTime);

    mEffStats.damage = static_cast<float>(std::clamp(gun::evaluateModifiers(b.damage, dmgMods), 0.5, 500.0));
    mEffStats.speed = static_cast<float>(std::clamp(gun::evaluateModifiers(b.speed, spdMods), 10.0, 600.0));
    mEffStats.rpm = std::clamp(gun::roundToInt(gun::evaluateModifiers(baseRpm, rpmMods)), 30, 3600);
    mEffStats.pierce = std::clamp(gun::roundToInt(gun::evaluateModifiers(b.pierce, pierceMods)), 1, 12);
    mEffStats.headshotMult = static_cast<float>(std::clamp(gun::evaluateModifiers(baseHs, hsMods), 0.5, 6.0));
    mEffStats.armorIgnore = static_cast<float>(std::clamp(gun::evaluateModifiers(baseArmor, armorMods), 0.0, 1.0));
    mEffStats.knockback = static_cast<float>(std::clamp(gun::evaluateModifiers(b.knockback, kbMods), 0.0, 3.0));
    mEffStats.spreadHip = static_cast<float>(std::clamp(gun::evaluateModifiers(baseHip, inaccMods), 0.0, 18.0));
    mEffStats.spreadAim = static_cast<float>(std::clamp(gun::evaluateModifiers(baseAim, aimInaccMods), 0.0, 12.0));
    mEffStats.adsSeconds = static_cast<float>(std::clamp(gun::evaluateModifiers(baseAds, adsMods), 0.04, 1.8));
    mEffStats.recoilPitchMul = static_cast<float>(std::clamp(gun::evaluateModifiers(1.0, recPitchMods), 0.15, 2.5));
    mEffStats.recoilYawMul = static_cast<float>(std::clamp(gun::evaluateModifiers(1.0, recYawMods), 0.15, 2.5));
    mSentStance = -1;
    mEffStats.movement = pack::attachmentMoveSpeed(mRegistry, gd, mActiveInstalled);
    mEffStats.weightFactor = std::max(0.f, 1.f - 0.015f * pack::attachmentWeight(mRegistry, gd, mActiveInstalled));
    mEffStats.silenced = silenced;
    mEffStats.muzzleFlashScale = flashScale;
    mEffStats.muzzleFlashOffset = flashOffset;
    mEffStats.extendedMagLevel = extMagLvl;
    mEffStats.meleeDamage = std::clamp(meleeDmg, 1.0f, 30.0f);
    mEffStats.meleeRange = std::clamp(meleeRange, 1.5f, 5.5f);
    mEffStats.meleeKnockback = std::clamp(meleeKb, 0.0f, 2.5f);

    const float ironZoom = mCurrentDisplay ? std::max(1.0f, mCurrentDisplay->ironZoom) : 1.2f;
    const float baseZoomFov = mCurrentDisplay ? std::clamp(mCurrentDisplay->zoomModelFov, 15.0f, 110.0f) : 55.0f;
    const pack::AttachmentDisplay* scopeDisp = nullptr;
    if (mActiveRenderAtts[0]) {
        if (const auto* se = mRegistry.attachment(*mActiveRenderAtts[0]); se && se->index.display) {
            scopeDisp = mRegistry.attachmentDisplay(*se->index.display);
        }
    }
    if (scopeDisp) {
        const int zc = (scopeDisp->zoom && !scopeDisp->zoom->empty())
            ? static_cast<int>(scopeDisp->zoom->size()) : 1;
        mEffStats.zoomCount = std::max(1, zc);
        mScopeZoomIndex = ((mScopeZoomIndex % mEffStats.zoomCount) + mEffStats.zoomCount) % mEffStats.zoomCount;
        const auto sv = gun::scopeView(scopeDisp, ironZoom, baseZoomFov, mScopeZoomIndex);
        mEffStats.zoom = std::clamp(sv.zoom, 1.0f, 16.0f);
        mEffStats.zoomModelFov = std::clamp(sv.modelFov, 12.0f, 110.0f);
        mEffStats.scopeViewIndex = sv.viewIndex;
        mEffStats.isScope = scopeDisp->scope;
        mEffStats.isSight = scopeDisp->sight;
        mEffStats.idleScopeHeightAdjust = scopeDisp->idleScopeHeightAdjust;
    } else {
        mScopeZoomIndex = 0;
        mEffStats.zoomCount = 1;
        mEffStats.zoom = ironZoom;
        mEffStats.zoomModelFov = baseZoomFov;
        mEffStats.scopeViewIndex = 1;
        mEffStats.isScope = false;
        mEffStats.isSight = false;
        mEffStats.idleScopeHeightAdjust = 0.0f;
    }

    const int baseCap = std::max(1, gun::attachmentCapacity(gd, 0));
    const int cap = std::max(1, gun::attachmentCapacity(gd, extMagLvl));
    mEffStats.maxAmmo = cap;
    if (adjustMagCapacity && !isInventoryFeedLocked()) {
        mMaxAmmo = cap;
        mAmmo = std::min(mAmmo, mMaxAmmo);
    }
    mAnimCtx.shootInterval = mEffStats.rpm > 0 ? (60000 / mEffStats.rpm) : 200;

    mDiagramStats.valid = true;
    mDiagramStats.baseDamage = static_cast<float>(b.damage);
    mDiagramStats.effDamage = mEffStats.damage;
    mDiagramStats.baseRpm = baseRpm;
    mDiagramStats.effRpm = mEffStats.rpm;
    mDiagramStats.baseMag = baseCap;
    mDiagramStats.effMag = mEffStats.maxAmmo;
    mDiagramStats.baseAds = baseAds;
    mDiagramStats.effAds = mEffStats.adsSeconds;
    mDiagramStats.baseSpeed = static_cast<float>(b.speed);
    mDiagramStats.effSpeed = mEffStats.speed;
    mDiagramStats.baseSpreadHip = baseHip;
    mDiagramStats.effSpreadHip = mEffStats.spreadHip;
    mDiagramStats.baseSpreadAim = baseAim;
    mDiagramStats.effSpreadAim = mEffStats.spreadAim;
    mDiagramStats.recoilPitchMul = mEffStats.recoilPitchMul;
    mDiagramStats.recoilYawMul = mEffStats.recoilYawMul;
    mDiagramStats.baseHeadshot = baseHs;
    mDiagramStats.effHeadshot = mEffStats.headshotMult;
    mDiagramStats.baseArmorIgnore = baseArmor;
    mDiagramStats.effArmorIgnore = mEffStats.armorIgnore;
    mDiagramStats.basePierce = b.pierce;
    mDiagramStats.effPierce = mEffStats.pierce;
    mDiagramStats.weight = std::max(0.0f, gd.weight);
    mDiagramStats.sprintTime = std::max(0.0f, gd.sprintTime);
    mDiagramStats.zoom = mEffStats.zoom;
    mDiagramStats.silenced = mEffStats.silenced;
}

void GunRuntime::playAttachmentSoundLocked(const pack::ResourceId& attId, std::string_view key) {
    const auto* entry = mRegistry.attachment(attId);
    const auto* disp = (entry && entry->index.display) ? mRegistry.attachmentDisplay(*entry->index.display) : nullptr;
    if (disp) {
        if (auto it = disp->sounds.find(std::string(key)); it != disp->sounds.end()) {
            playSoundResourceLocked(it->second, 0.85f, 1.0f);
            return;
        }
    }
    const pack::ResourceId fallback = (key == "uninstall")
        ? pack::ResourceId{"tacz", "attachments/attachment_general_uninstall"}
        : pack::ResourceId{"tacz", "attachments/attachment_general_a"};
    playSoundResourceLocked(fallback, 0.75f, 1.0f);
}

void GunRuntime::loadLoadoutsFromDiskLocked() {
    if (mLoadoutPath.empty()) return;
    std::error_code ec;
    if (!std::filesystem::exists(mLoadoutPath, ec)) return;
    try {
        std::ifstream in(mLoadoutPath);
        if (!in.is_open()) return;
        nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
        if (!j.is_object()) return;
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (!it.value().is_array() || it.value().size() != 6) continue;
            gun::InstalledAttachments inst{};
            for (size_t s = 0; s < 6; ++s) {
                if (it.value()[s].is_string()) {
                    inst[s] = it.value()[s].get<std::string>();
                }
            }
            mGunLoadouts[it.key()] = std::move(inst);
        }
        logInfo("[refit] Loaded " + std::to_string(mGunLoadouts.size()) + " saved gun loadout(s)");
    } catch (...) {
    }
}

void GunRuntime::saveLoadoutsToDiskLocked() const {
    if (mLoadoutPath.empty()) return;
    try {
        std::error_code ec;
        if (mLoadoutPath.has_parent_path()) {
            std::filesystem::create_directories(mLoadoutPath.parent_path(), ec);
        }
        nlohmann::json j = nlohmann::json::object();
        for (const auto& [gid, inst] : mGunLoadouts) {
            bool any = false;
            for (const auto& s : inst) if (!s.empty()) { any = true; break; }
            if (!any) continue;
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& s : inst) arr.push_back(s);
            j[gid] = std::move(arr);
        }
        std::ofstream out(mLoadoutPath, std::ios::trunc);
        if (out.is_open()) {
            out << j.dump(2);
        }
    } catch (...) {
    }
}

void GunRuntime::logWarn(const std::string& msg) const {
    if (mWarn) mWarn(msg);
}

PackStats GunRuntime::loadGunPacks(const std::vector<std::filesystem::path>& candidates) {
    std::lock_guard lock(mMutex);
    mRegistry.clear();
    mSortedGuns.clear();
    mWbCatalog.clear();
    mWbCatalogBuilt = false;
    mCurrentGun = nullptr;
    mCurrentDisplay = nullptr;
    mStateMachine.reset();
    mLuaReady = false;
    mStats = PackStats{};
    mUploadedImageIds.clear();
    mImageDims.clear();
    mSlotTexCache.clear();
    mCurrentModel.reset();
    mModelLru.clear();
    mModelCache.clear();
    mLatestPose.clear();
    mActiveHudImageId.clear();
    mActiveHudImageW = 0;
    mActiveHudImageH = 0;
    mLastNbtGunId.clear();

    std::vector<std::filesystem::path> scanFolders;
    std::filesystem::path addonFolder;
    for (const auto& dir : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(dir / "tacz_default_gun.zip", ec)) {
            if (addonFolder.empty()) addonFolder = dir;
        } else if (directoryHasGunPack(dir)) {
            scanFolders.push_back(dir);
        }
    }
    if (!addonFolder.empty()) scanFolders.insert(scanFolders.begin(), addonFolder);

    auto infoCb = [this](const std::string& m) { logInfo("[pack] " + m); };
    auto warnCb = [this](const std::string& m) {
        if (mStats.warnings.size() < 32) mStats.warnings.push_back(m);
        logWarn("[pack] " + m);
    };

    if (!scanFolders.empty()) {
        mStats.loadedFrom = scanFolders.front().string();
        logInfo("Loading gun packs from " + std::to_string(scanFolders.size()) + " folder(s)");
        mRegistry.loadFolders(scanFolders, infoCb, warnCb);
    } else {
        mStats.loadedFrom = "(none found)";
        logWarn("No gunpacks folder found. Checked " + std::to_string(candidates.size()) + " path(s).");
        for (const auto& dir : candidates) {
            logInfo("  candidate: " + dir.string());
        }
    }

    mStats.packs = mRegistry.packs().size();
    mStats.guns = mRegistry.guns().size();
    mStats.ammos = mRegistry.ammos().size();
    mStats.attachments = mRegistry.attachments().size();
    mStats.recipes = mRegistry.recipes().size();
    mStats.blocks = mRegistry.blocks().size();
    mStats.luaDataScripts = mRegistry.dataScripts().size();
    mStats.luaAssetScripts = mRegistry.assetScripts().size();

    mAttModelCache.clear();
    mShellModelCache.clear();
    mAttTags = pack::attachmentRuleTags(mRegistry);
    loadLoadoutsFromDiskLocked();

    mSoundStemMap.clear();
    for (const auto& f : mRegistry.listFiles("assets/")) {
        if (f.size() <= 4 || f.compare(f.size() - 4, 4, ".ogg") != 0) continue;
        if (f.find("/tacz_sounds/") == std::string::npos) continue;
        const size_t slash = f.rfind('/');
        if (slash == std::string::npos) continue;
        std::string stem = f.substr(slash + 1, f.size() - slash - 5);
        auto [it, inserted] = mSoundStemMap.emplace(std::move(stem), f);
        if (!inserted && it->second != f) {
            it->second.clear();
        }
    }

    mGunLogic = std::make_unique<lua::GunLogic>(
        mRegistry,
        [this](const std::string& w) { logWarn("[logic] " + w); }
    );

    mSortedGuns.reserve(mRegistry.guns().size());
    for (const auto& [id, entry] : mRegistry.guns()) {
        (void)entry;
        mSortedGuns.push_back(id);
    }
    std::sort(mSortedGuns.begin(), mSortedGuns.end(), [this](const auto& a, const auto& b) {
        const auto* ga = mRegistry.gun(a);
        const auto* gb = mRegistry.gun(b);
        const int sa = ga ? ga->index.sort : 0;
        const int sb = gb ? gb->index.sort : 0;
        if (sa != sb) return sa < sb;
        return a.toString() < b.toString();
    });

    if (!mSortedGuns.empty()) {
        size_t startIdx = 0;
        for (const char* preferred : {"tacz:ak47", "tacz:m4a1", "tacz:glock_17"}) {
            for (size_t i = 0; i < mSortedGuns.size(); ++i) {
                if (mSortedGuns[i].toString() == preferred) {
                    startIdx = i;
                    goto found_default;
                }
            }
        }
    found_default:
        mSelectedIdx = startIdx;
        equipLocked(mSortedGuns[startIdx], monotonicNow());
    }

    mRevision++;
    return mStats;
}

std::vector<std::string> GunRuntime::gunIds() const {
    std::lock_guard lock(mMutex);
    std::vector<std::string> out;
    out.reserve(mSortedGuns.size());
    for (const auto& id : mSortedGuns) out.push_back(id.toString());
    return out;
}

std::vector<std::string> GunRuntime::attachmentIds() const {
    std::lock_guard lock(mMutex);
    std::vector<std::string> out;
    for (const auto& [id, _] : mRegistry.attachments()) {
        out.push_back(id.toString());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::pair<std::string, std::string>> GunRuntime::gunTypeCatalog() const {
    std::lock_guard lock(mMutex);
    std::vector<std::pair<std::string, std::string>> out;
    out.reserve(mSortedGuns.size());
    for (const auto& id : mSortedGuns) {
        std::string gtype = "misc";
        if (const auto* ge = mRegistry.gun(id)) {
            if (!ge->index.type.empty()) gtype = ge->index.type;
        }
        out.emplace_back(id.toString(), std::move(gtype));
    }
    return out;
}

std::vector<std::string> GunRuntime::visibleAttachmentIds() const {
    std::lock_guard lock(mMutex);
    std::vector<std::string> out;
    for (const auto& [id, ae] : mRegistry.attachments()) {
        if (ae.index.hidden) continue;
        out.push_back(id.ns + ":att_" + id.path);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool GunRuntime::selectGunByIndex(size_t index) {
    std::lock_guard lock(mMutex);
    if (index >= mSortedGuns.size()) return false;
    mSelectedIdx = index;
    mBoundToNbt = false;
    equipLocked(mSortedGuns[index], mLastTick >= 0.0 ? mLastTick : monotonicNow());
    mRevision++;
    return true;
}

bool GunRuntime::selectGunById(const std::string& idStr) {
    std::lock_guard lock(mMutex);
    for (size_t i = 0; i < mSortedGuns.size(); ++i) {
        if (mSortedGuns[i].toString() == idStr) {
            mSelectedIdx = i;
            equipLocked(mSortedGuns[i], mLastTick >= 0.0 ? mLastTick : monotonicNow());
            mRevision++;
            return true;
        }
    }
    return false;
}

bool GunRuntime::cycleGun(int delta) {
    std::lock_guard lock(mMutex);
    if (mSortedGuns.empty()) return false;
    const int n = static_cast<int>(mSortedGuns.size());
    int next = (static_cast<int>(mSelectedIdx) + delta) % n;
    if (next < 0) next += n;
    mSelectedIdx = static_cast<size_t>(next);
    mBoundToNbt = false;
    equipLocked(mSortedGuns[mSelectedIdx], mLastTick >= 0.0 ? mLastTick : monotonicNow());
    mRevision++;
    return true;
}

void GunRuntime::setBridgeActive(bool active) {
    std::lock_guard lock(mMutex);
    if (mBridgeActive != active) {
        mBridgeActive = active;
        if (active) {
            mConfigSyncPending = true;
            mLastCfgSyncTime = -10.0;
        }
        mRevision++;
    }
}

void GunRuntime::syncHeldCarrier(const CarrierNbt& held) {
    std::lock_guard lock(mMutex);
    const bool nowHoldingGun = (held.kind == CarrierKind::Gun);
    mHeldScriptSlot = nowHoldingGun ? held.inventorySlot : -1;
    mHeldScriptInstance = held.instanceId;
    const auto& typeId = held.rawName.find(':') == std::string::npos ? held.gunId : held.rawName;
    if (mHeldTypeId != typeId) mHeldTypeId = typeId;
    const std::string key = !nowHoldingGun ? std::string{} : !held.instanceId.empty()
        ? held.gunId + "/" + held.instanceId : held.gunId + "/slot" + std::to_string(held.inventorySlot);
    const bool instanceChanged = key != mHeldInstanceKey;
    bool changed = false;

    if (mHoldingGun != nowHoldingGun) {
        mHoldingGun = nowHoldingGun;
        if (!mHoldingGun) {
            saveCurrentMagStateLocked();
            flushPendingAmmoConsumeLocked((mLastTick >= 0.0) ? mLastTick : monotonicNow(), true);
            mFireHeld = false;
            mAiming = false;
            mInspecting = false;
            mMeleeing = false;

            if (mStateMachine && mLuaReady) {
                sendLuaTriggerLocked("put_away");
            }
            if (mStopSoundSink) {
                mStopSoundSink();
            }
            if (mRefitOpen) {
                mRefitOpen = false;
                mRefitDesiredSlot = model::refitview::None;
                mRefitPage = 0;
                mRefitView.setOpen(false);
            }
            mBoundToNbt = false;
            mLastNbtGunId.clear();
            mCameraRecoil.clear();
            resetCameraAnimLocked();
        } else if (mCurrentGun && mStateMachine && mLuaReady && held.gunId.empty()) {

            const double now = (mLastTick >= 0.0) ? mLastTick : monotonicNow();
            mStateMachine->setTime(now);
            sendLuaTriggerLocked("draw");
            if (!animHasPlayableSoundsLocked("draw")) {
                playDisplaySoundLocked("draw", 0.85f);
            }
        }
        changed = true;
    }

    if (!nowHoldingGun) {
        mHeldInstanceKey.clear();
        mThirdPersonViewValid = false;
    }
    if (nowHoldingGun && !held.gunId.empty()) {
        if (instanceChanged || held.gunId != mLastNbtGunId || !mBoundToNbt) {

            auto parsed = parseResId(held.gunId);
            if (parsed) {
                const std::string canonical = parsed->toString();
                for (size_t i = 0; i < mSortedGuns.size(); ++i) {
                    if (mSortedGuns[i].toString() == canonical) {
                        mSelectedIdx = i;
                        saveCurrentMagStateLocked();
                        const auto previousKey = mHeldInstanceKey;
                        const bool assignedId = instanceChanged && !held.instanceId.empty() &&
                            held.gunId == mLastNbtGunId &&
                            previousKey == held.gunId + "/slot" + std::to_string(held.inventorySlot);
                        if (assignedId) {
                            if (auto old = mSavedGunMags.find(previousKey); old != mSavedGunMags.end()) {
                                const auto saved = old->second;
                                mSavedGunMags.erase(old);
                                mSavedGunMags[key] = saved;
                            }
                            mHeldInstanceKey = key;
                        } else {
                            equipLocked(mSortedGuns[i], mLastTick >= 0.0 ? mLastTick : monotonicNow(), key);
                        }
                        mBoundToNbt = true;
                        mLastNbtGunId = held.gunId;
                        if (!isInventoryFeedLocked() && held.hasAmmoCount) {
                            mAmmo = std::clamp(held.ammoCount, 0, std::max(mMaxAmmo, held.ammoCount));
                        }
                        if (held.hasBarrel) {
                            mBarrel = held.bulletInBarrel;
                        }
                        if (held.hasFireMode) {
                            if (auto fm = parseFireMode(held.fireMode)) {
                                for (size_t m = 0; m < mAvailableModes.size(); ++m) {
                                    if (mAvailableModes[m] == *fm) {
                                        mFireModeIdx = m;
                                        break;
                                    }
                                }
                            }
                        }
                        ensureHudImageLocked(mCurrentDisplay, mAmmo == 0 && !mBarrel);
                        changed = true;
                        break;
                    }
                }
            }
        }
    } else if (nowHoldingGun && held.gunId.empty() && mBoundToNbt) {

        mBoundToNbt = false;
        mLastNbtGunId.clear();
        changed = true;
    }

    if (mHoldingGun && mBoundToNbt && mActiveInstalled != held.installed) {
        mActiveInstalled = held.installed;
        mScopeZoomIndex = 0;
        refreshAttachmentStateLocked(true);
        if (mRefitOpen) ensureRefitIconsUploadedLocked();
        changed = true;
    }
    if (mHoldingGun && mBoundToNbt && mCurrentGun && !isInventoryFeedLocked() &&
        held.loadedRounds >= 0 && !mReloading && !mBolting &&
        (mLastTick - mLastMagazineWrite > 0.55 || mLastMagazineWrite < 0.0)) {
        const auto bolt = mCurrentGun->data.bolt.value_or(pack::Bolt::OpenBolt);
        const bool chamber = bolt == pack::Bolt::ClosedBolt || bolt == pack::Bolt::ManualAction;
        const int loaded = std::min(held.loadedRounds, mMaxAmmo + int(chamber));
        if (mAmmo + int(mBarrel) != loaded) {
            mBarrel = chamber && loaded > 0;
            mAmmo = loaded - int(mBarrel);
            ensureHudImageLocked(mCurrentDisplay, loaded == 0);
            changed = true;
        }
    }
    if (changed) mRevision++;
}

void GunRuntime::publishMuzzle(uint64_t epoch, glm::vec3 origin, double time) {
    std::lock_guard lock(mMutex);
    if (epoch != mGunSessionEpoch || !mHoldingGun) return;
    mMuzzleSampleEpoch = epoch;
    mMuzzleSampleTime = time;
    mMuzzleOrigin = origin;
}

std::string GunRuntime::itemStateKeyLocked() const {
    return mHeldInstanceKey.empty() ? mCurrentGun->id.toString() : mHeldInstanceKey;
}

bool GunRuntime::queueGunActionLocked(std::string_view name, Json args) {
    if (!mHoldingGun || mHeldScriptSlot < 0 || mHeldTypeId.empty()) return false;
    auto held = Json::array({mHeldScriptSlot, mHeldTypeId, mHeldScriptInstance});
    return scriptBridge::queueAction(Json::array({name, std::move(args), std::move(held)}));
}

bool GunRuntime::requestHeldAttachmentLocked(size_t slot, std::string_view id) {
    if (!mBridgeActive || !mHoldingGun) return false;
    if (!queueGunActionLocked("refit", Json::array({slot, id.empty() ? "none" : std::string(id)}))) {
        mRefitNotice = "TaCZ behavior pack unavailable";
        mRefitNoticeUntil = (mLastTick >= 0.0 ? mLastTick : monotonicNow()) + 2.4;
        mRevision++;
    }
    return true;
}

std::string GunRuntime::toBedrockSlotPathLocked(const pack::ResourceId& slotId) const {
    const std::string packFile = pack::assetPath(slotId, "textures", ".png");
    if (!mRegistry.hasFile(packFile)) return {};
    return "textures/tacz_pack/" + slotId.ns + "/" + slotId.path;
}

std::string GunRuntime::slotTexForGunLocked(const pack::ResourceId& gunId) const {
    const auto* ge = mRegistry.gun(gunId);
    if (!ge) return {};
    const auto* disp = ge->index.display ? mRegistry.gunDisplay(*ge->index.display) : mRegistry.gunDisplay(gunId);
    if (disp && disp->raw.is_object()) {
        auto it = disp->raw.find("slot");
        if (it != disp->raw.end() && it->is_string()) {
            if (auto sid = parseResId(it->get_ref<const std::string&>())) {
                auto p = toBedrockSlotPathLocked(*sid);
                if (!p.empty()) return p;
            }
        }
    }
    return toBedrockSlotPathLocked(pack::ResourceId{gunId.ns, "gun/slot/" + gunId.path});
}

std::string GunRuntime::slotTexForAmmoLocked(const pack::ResourceId& ammoId) const {
    if (auto slot = mRegistry.ammoSlot(ammoId)) {
        auto p = toBedrockSlotPathLocked(*slot);
        if (!p.empty()) return p;
    }
    return toBedrockSlotPathLocked(pack::ResourceId{ammoId.ns, "ammo/slot/" + ammoId.path});
}

std::string GunRuntime::slotTexForAttachmentLocked(const pack::ResourceId& attId) const {
    if (const auto* ad = mRegistry.attachmentDisplay(attId)) {
        if (ad->slot) {
            auto p = toBedrockSlotPathLocked(*ad->slot);
            if (!p.empty()) return p;
        }
    }
    if (const auto* ae = mRegistry.attachment(attId)) {
        if (ae->index.display) {
            if (const auto* ad = mRegistry.attachmentDisplay(*ae->index.display)) {
                if (ad->slot) {
                    auto p = toBedrockSlotPathLocked(*ad->slot);
                    if (!p.empty()) return p;
                }
            }
        }
    }
    return toBedrockSlotPathLocked(pack::ResourceId{attId.ns, "attachment/slot/" + attId.path});
}

std::string GunRuntime::resolveSlotTexturePath(const CarrierNbt& item) const {
    std::lock_guard lock(mMutex);
    if (mSortedGuns.empty()) return {};

    std::string cacheKey;
    if (item.kind == CarrierKind::Gun) {
        const std::string& idStr = (!item.gunId.empty())
            ? item.gunId
            : (mCurrentGun ? mCurrentGun->id.toString() : std::string{});
        if (idStr.empty()) return {};
        cacheKey = "g:" + idStr;
        if (auto it = mSlotTexCache.find(cacheKey); it != mSlotTexCache.end()) return it->second;
        std::string resolved;
        if (auto rid = parseResId(idStr)) resolved = slotTexForGunLocked(*rid);
        mSlotTexCache.emplace(cacheKey, resolved);
        return resolved;
    }

    if (item.kind == CarrierKind::Ammo) {
        std::string idStr = item.ammoId;
        if (idStr.empty() && mCurrentGun && mCurrentGun->data.ammoId) {
            idStr = mCurrentGun->data.ammoId->toString();
        }
        if (idStr.empty()) return {};
        cacheKey = "a:" + idStr;
        if (auto it = mSlotTexCache.find(cacheKey); it != mSlotTexCache.end()) return it->second;
        std::string resolved;
        if (auto rid = parseResId(idStr)) resolved = slotTexForAmmoLocked(*rid);
        mSlotTexCache.emplace(cacheKey, resolved);
        return resolved;
    }

    if (item.kind == CarrierKind::Attachment && !item.attachmentId.empty()) {
        cacheKey = "t:" + item.attachmentId;
        if (auto it = mSlotTexCache.find(cacheKey); it != mSlotTexCache.end()) return it->second;
        std::string resolved;
        if (auto rid = parseResId(item.attachmentId)) resolved = slotTexForAttachmentLocked(*rid);
        mSlotTexCache.emplace(cacheKey, resolved);
        return resolved;
    }

    return {};
}

void GunRuntime::equipLocked(const pack::ResourceId& id, double nowSeconds, std::string heldKey) {
    if (!mBridgeActive || mBoundToNbt) saveCurrentMagStateLocked();
    mHeldInstanceKey = std::move(heldKey);

    mCurrentGun = mRegistry.gun(id);
    mCurrentDisplay = (mCurrentGun && mCurrentGun->index.display)
        ? mRegistry.gunDisplay(*mCurrentGun->index.display)
        : mRegistry.gunDisplay(id);
    mStateMachine.reset();
    mLuaReady = false;
    mLastPoseBones = 0;
    mLastTrigger = "draw";
    mLastSound.clear();

    mAvailableModes.clear();
    if (mCurrentGun) {
        for (const auto& m : mCurrentGun->data.fireModes) {
            if (m.has_value()) mAvailableModes.push_back(*m);
        }
    }
    if (mAvailableModes.empty()) mAvailableModes.push_back(pack::FireMode::Semi);
    mFireModeIdx = 0;

    flushPendingAmmoConsumeLocked(nowSeconds, true);
    mPendingConsumeTotal = 0;
    mLastObservedInvTotal = -1;
    mLastMagazineWrite = -10.0;
    mInvAmmo = InventoryAmmoState{};

    if (mStopSoundSink) {
        mStopSoundSink();
    }

    const bool invFeed = isInventoryFeedLocked();
    if (invFeed) {
        mMaxAmmo = 0;
        mAmmo = hasUnlimitedInventoryAmmoLocked() ? 9999 : 0;
    } else {
        mMaxAmmo = (mCurrentGun && mCurrentGun->data.ammoAmount > 0) ? mCurrentGun->data.ammoAmount : 30;
        mAmmo = mMaxAmmo;
    }
    const auto boltKind = mCurrentGun ? mCurrentGun->data.bolt.value_or(pack::Bolt::OpenBolt) : pack::Bolt::OpenBolt;
    mBarrel = !invFeed && (boltKind == pack::Bolt::ClosedBolt || boltKind == pack::Bolt::ManualAction);
    mFireHeld = false;
    mSemiLatched = false;
    mBurstRemaining = 0;
    mTapShotUntil = -1.0;
    mNextShotTime = 0.0;
    mLastShotTime = nowSeconds - 10.0;

    mChargeState.clear();
    mChargeTickAccum = 0.0;
    mChargeInputSent = false;

    mAiming = false;
    mAimProgress = 0.0f;
    mReloading = false;
    mReloadEmpty = false;
    mReloadFed = false;
    mReloadState = gun::ReloadState{};
    mBolting = false;
    mBoltTimestampMs = 0;
    mBoltMinEnd = 0.0;
    mInspecting = false;
    mMeleeing = false;
    mHeatState = gun::HeatState{};
    mHeatTimestampMs = static_cast<int64_t>(nowSeconds * 1000.0);
    mHeatTickAccum = 0.0;
    mRecoilKick = 0.0f;
    mCameraRecoil.clear();
    resetCameraAnimLocked();
    mLastMoveState = "idle";
    mLastMoveTrigTime = -1.0;
    mActualWalkDist = 0.0;
    mWalkDist = 0.0;
    mAnimCtx.walkAnchor = 0.0f;
    if (mCurrentGun && !mCurrentGun->data.canCrawl) {
        mCrawling = mNativeCrawling;
    }
    if (mGunLogic) mGunLogic->clearScriptData(1);
    mLastTick = nowSeconds;

    if (mCurrentGun && mCurrentDisplay) {
        auto warnFn = [this](const std::string& w) { logWarn("[anim] " + w); };
        mAnimations = pack::loadGunAnimations(mRegistry, *mCurrentDisplay, warnFn);

        mAnimCtx = lua::AnimationContext{};
        mAnimCtx.ammo = mAmmo;
        mAnimCtx.maxAmmo = mMaxAmmo;
        mAnimCtx.barrel = mBarrel;
        mAnimCtx.ammoToConsume = true;
        mAnimCtx.reloadState = static_cast<int>(gun::ReloadStateType::NotReloading);
        mAnimCtx.fireMode = fireModeToLuaInt(mAvailableModes[mFireModeIdx]);
        mAnimCtx.onGround = true;
        mAnimCtx.crawling = mCrawling;
        mAnimCtx.canSlide = mCurrentGun->data.canSlide;
        mAnimCtx.putAwayTime = mCurrentGun->data.putAwayTime;

    mGunSessionEpoch++;
    mPendingTracers.clear();
    mPendingShells.clear();
    mScopeZoomIndex = 0;
    mRefitDesiredSlot = model::refitview::None;
    mRefitPage = 0;
    mRefitView.reset();
    if (mRefitOpen) {
        mRefitView.setOpen(true);
    }
    mActiveInstalled = {};
    if (mCurrentGun && mHeldInstanceKey.empty()) {
        if (auto it = mGunLoadouts.find(mCurrentGun->id.toString()); it != mGunLoadouts.end()) {
            mActiveInstalled = it->second;
        }
    }
    rebuildCompatibleAttachmentsLocked();
    refreshAttachmentStateLocked(true);

    if (mCurrentGun && !invFeed) {
        if (auto mit = mSavedGunMags.find(itemStateKeyLocked()); mit != mSavedGunMags.end()) {
            mAmmo = std::clamp(mit->second.ammo, 0, mMaxAmmo);
            mBarrel = mit->second.barrel && (boltKind == pack::Bolt::ClosedBolt || boltKind == pack::Bolt::ManualAction);
            if (!mAvailableModes.empty()) {
                mFireModeIdx = mit->second.fireModeIdx % mAvailableModes.size();
            }
            mHeatState.amount = mit->second.heat;
            mAnimCtx.ammo = mAmmo;
            mAnimCtx.maxAmmo = mMaxAmmo;
            mAnimCtx.barrel = mBarrel;
            mAnimCtx.fireMode = fireModeToLuaInt(mAvailableModes[mFireModeIdx]);
        }
    }
    if (mRefitOpen) {
        ensureRefitIconsUploadedLocked();
    }

        mAnimCtx.timestamp = static_cast<int64_t>(nowSeconds * 1000.0);
        mAnimCtx.shootInterval = mEffStats.rpm > 0 ? (60000 / mEffStats.rpm) : 200;
        mAnimCtx.params = mCurrentDisplay->stateMachineParam.is_object()
            ? mCurrentDisplay->stateMachineParam
            : nlohmann::json::object();
        mAnimCtx.allowedAttachmentTypes = mCurrentGun ? &mCurrentGun->data.allowAttachmentTypes : nullptr;
        mAnimCtx.readNbt = [this](const std::vector<std::string>& path, const std::string& key, int mode) -> nlohmann::json {

            if (path.empty() && mode == 0 && key.rfind("Attachment", 0) == 0) {
                const std::string_view typeConst = std::string_view(key).substr(10);
                for (size_t s = 0; s < gun::RenderAttachmentSlots; ++s) {
                    if (typeConst == gun::AttachmentTypes[s].constant && mActiveRenderAtts[s]) {
                        return 10;
                    }
                }
                return 0;
            }
            if (path.size() == 1 && key == "tag" && mode == 0 && path[0].rfind("Attachment", 0) == 0) {
                const std::string_view typeConst = std::string_view(path[0]).substr(10);
                for (size_t s = 0; s < gun::RenderAttachmentSlots; ++s) {
                    if (typeConst == gun::AttachmentTypes[s].constant && mActiveRenderAtts[s]) {
                        return 10;
                    }
                }
                return 0;
            }
            if (path.size() == 2 && path[1] == "tag" && key == "AttachmentId" && path[0].rfind("Attachment", 0) == 0) {
                const std::string_view typeConst = std::string_view(path[0]).substr(10);
                for (size_t s = 0; s < gun::RenderAttachmentSlots; ++s) {
                    if (typeConst == gun::AttachmentTypes[s].constant && mActiveRenderAtts[s]) {
                        return (mode == 0) ? nlohmann::json(8) : nlohmann::json(mActiveRenderAtts[s]->toString());
                    }
                }
            }
            return {};
        };
        mAnimCtx.emitShell = [this](int window) {
            if (!mCurrentModel || !mCurrentModel->shellSettings || mCurrentModel->shellWindows.empty()) return;
            const int w = (window >= 0 && static_cast<size_t>(window) < mCurrentModel->shellWindows.size()) ? window : 0;
            std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
            const auto& rv = mCurrentModel->shellSettings->randomVelocity;
            model::shell::Request req;
            req.window = w;
            req.at = static_cast<int64_t>(((mLastTick >= 0.0) ? mLastTick : monotonicNow()) * 1000.0);
            req.randomOffset = {dist(mShellRng) * rv[0], dist(mShellRng) * rv[1], dist(mShellRng) * rv[2]};
            if (mPendingShells.size() >= 24) mPendingShells.erase(mPendingShells.begin());
            mPendingShells.push_back(req);
            mShellEmittedThisShot = true;
        };

        const pack::ResourceId scriptId = mCurrentDisplay->stateMachine.value_or(
            pack::ResourceId{"tacz", "default_state_machine"}
        );
        auto soundFn = [this](const std::string& anim, double from, double to) {
            dispatchAnimSoundsLocked(anim, from, to);
        };
        mStateMachine = std::make_unique<lua::AnimationStateMachine>(
            mRegistry, mAnimations, scriptId, mAnimCtx, warnFn, soundFn
        );
        mLuaReady = mStateMachine->initialize(nowSeconds);
        mLatestPose.clear();
        if (mLuaReady) {
            mStateMachine->trigger("draw");
            mLatestPose = mStateMachine->update(nowSeconds);
            mLastPoseBones = mLatestPose.size();
        }
        if (mHoldingGun || !mBridgeActive || !mHoldOnlyHud) {
            if (!animHasPlayableSoundsLocked("draw")) {
                playDisplaySoundLocked("draw", 0.85f);
            }
        }
    }

    const pack::ResourceId dispId = (mCurrentGun && mCurrentGun->index.display)
        ? *mCurrentGun->index.display
        : id;
    ensureModelAssetLocked(dispId, mCurrentDisplay);
    ensureHudImageLocked(mCurrentDisplay, false);
}

void GunRuntime::ensureHudImageLocked(const pack::GunDisplay* display, bool empty) {
    if (!display) {
        mActiveHudImageId.clear();
        mActiveHudImageW = 0;
        mActiveHudImageH = 0;
        return;
    }

    std::optional<pack::ResourceId> texId = (empty && display->hudEmpty) ? display->hudEmpty : display->hud;
    if (!texId) {
        mActiveHudImageId.clear();
        mActiveHudImageW = 0;
        mActiveHudImageH = 0;
        return;
    }

    const std::string imageKey = "tacz.hud." + texId->toString();
    mActiveHudImageId = imageKey;

    auto dimIt = mImageDims.find(imageKey);
    if (dimIt != mImageDims.end()) {
        mActiveHudImageW = dimIt->second.first;
        mActiveHudImageH = dimIt->second.second;
        return;
    }

    const std::string relPath = pack::assetPath(*texId, "textures", ".png");
    auto bytes = mRegistry.readFile(relPath);
    if (!bytes || bytes->empty()) {
        mActiveHudImageW = 0;
        mActiveHudImageH = 0;
        return;
    }

    int w = 0, h = 0, ch = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        reinterpret_cast<const stbi_uc*>(bytes->data()),
        static_cast<int>(bytes->size()),
        &w, &h, &ch, 4
    );
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return;
    }

    const float scale = std::min({1.0f, 256.0f / w, 128.0f / h});
    const int dw = std::max(1, static_cast<int>(std::round(w * scale)));
    const int dh = std::max(1, static_cast<int>(std::round(h * scale)));
    DecodedImage decoded;
    decoded.id = imageKey; decoded.width = dw; decoded.height = dh;
    decoded.rgba.resize(static_cast<size_t>(dw) * dh * 4u);
    for (int y = 0; y < dh; ++y) for (int x = 0; x < dw; ++x) {
        const size_t si = (static_cast<size_t>(y * h / dh) * w + (x * w / dw)) * 4u;
        const size_t di = (static_cast<size_t>(y) * dw + x) * 4u;
        const uint32_t a = pixels[si + 3u];
        for (int c = 0; c < 3; ++c) decoded.rgba[di + c] = static_cast<uint8_t>((pixels[si + c] * a + 127u) / 255u);
        decoded.rgba[di + 3] = static_cast<uint8_t>(a);
    }
    stbi_image_free(pixels);
    if (mImageSink) mImageSink(decoded);
    mImageDims[imageKey] = {dw, dh};
    mActiveHudImageW = dw; mActiveHudImageH = dh;
    mUploadedImageIds.push_back(imageKey);
}

void GunRuntime::sendLuaTriggerLocked(const char* name) {
    mLastTrigger = name;
    if (mStateMachine && mLuaReady) {
        mStateMachine->trigger(name);
    }
}

void GunRuntime::cancelInputState() {
    std::lock_guard lock(mMutex);
    const bool aiming=mAiming;
    mFireHeld=false; mSemiLatched=false; mTapShotUntil=-1.0; mBurstRemaining=0; mAiming=false;
    mChargeState.clear(); mChargeInputSent=false; mAnimCtx.charging=false; mAnimCtx.chargeProgress=0.f;
    mCameraRecoil.clear(); resetCameraAnimLocked();
    if(mConfig.holdToCrawl) {mCrawlRequested=false; mCrawling=mNativeCrawling;}
    if(aiming) sendLuaTriggerLocked("unaim");
    ++mRevision;
}

void GunRuntime::setFireHeld(bool held) {
    std::lock_guard lock(mMutex);
    if (mFireHeld == held) return;
    if (held && mCurrentGun && !mReloading && !mBolting && !mRefitOpen) {
        const auto mode = mAvailableModes[mFireModeIdx];
        if (mode == pack::FireMode::Semi && !mCurrentGun->data.chargeDataFor(mode))
            mTapShotUntil = monotonicNow() + 0.13;
    }
    mFireHeld = held;
    mChargeState.input(held);
    if (!held) mSemiLatched = false;
    mRevision++;
}

void GunRuntime::onAimInput(bool pressedOrState) {
    std::lock_guard lock(mMutex);
    if (mAimToggleMode) {
        if (!pressedOrState) return;
        mAiming = !mAiming;
    } else {
        if (mAiming == pressedOrState) return;
        mAiming = pressedOrState;
    }
    if (mAiming) {
        mInspecting = false;
        sendLuaTriggerLocked("aim");
    } else {
        sendLuaTriggerLocked("unaim");
    }
    mRevision++;
}

void GunRuntime::setAimToggleMode(bool toggleMode) {
    std::lock_guard lock(mMutex);
    mAimToggleMode = toggleMode;
    mRevision++;
}

lua::ScriptApi GunRuntime::makeScriptApiLocked(double nowSeconds) const {
    lua::ScriptApi api;
    const int64_t nowMs = static_cast<int64_t>(nowSeconds * 1000.0);
    if (mCurrentGun) {
        api.gunId = mCurrentGun->id;
        api.data = &mCurrentGun->data;
    }
    api.ammo = gun::GunAmmo{mAmmo, mBarrel};
    api.maxAmmo = mMaxAmmo;
    if (!mAvailableModes.empty()) {
        api.fireMode = mAvailableModes[mFireModeIdx];
    }
    api.needCheckAmmo = false;
    api.consumesAmmo = true;
    api.reloadState = mReloadState.type;
    api.reloadTimeMs = mReloading ? std::max<int64_t>(0, static_cast<int64_t>((nowSeconds - mReloadStart) * 1000.0)) : 0;
    api.nowMs = nowMs;
    api.aimingProgress = mAimProgress;
    api.isBolting = mBolting;
    api.boltNowMs = nowMs;
    api.boltTimestamp = mBoltTimestampMs;
    api.shooterKey = 1;
    api.extractAmmo = [](int n) { return std::max(0, n); };
    api.inventoryHasAmmo = []() { return true; };

    api.unload = [](lua::ScriptApi& a, int barrel, int amount) -> int {
        (void)barrel;
        if (amount < -1) return 0;
        int& mag = a.ammo.magazine;
        if (amount == -1 || amount > mag) {
            const int removed = mag;
            mag = 0;
            return removed;
        }
        mag -= amount;
        return amount;
    };
    return api;
}

void GunRuntime::syncAnimCtxLocked(double nowSeconds) {
    if (!mCurrentGun) return;
    const bool invFeed = isInventoryFeedLocked();
    mAnimCtx.ammo = invFeed ? (hasUnlimitedInventoryAmmoLocked() ? 9999 : effectiveInventoryAmmoLocked()) : mAmmo;
    mAnimCtx.maxAmmo = invFeed ? std::max(1, mAnimCtx.ammo) : mMaxAmmo;
    mAnimCtx.barrel = mBarrel;
    mAnimCtx.ammoToConsume = invFeed ? (hasUnlimitedInventoryAmmoLocked() || effectiveInventoryAmmoLocked() > 0) : true;
    mAnimCtx.fireMode = fireModeToLuaInt(mAvailableModes[mFireModeIdx]);
    mAnimCtx.reloadState = static_cast<int>(mReloadState.type);
    mAnimCtx.aiming = !mRefitOpen && mAiming;
    mAnimCtx.aimingProgress = mRefitOpen ? 0.0f : mAimProgress;
    mAnimCtx.crawling = !mRefitOpen && mCrawling;
    mAnimCtx.overHeat = mHeatState.locked;
    mAnimCtx.heatProgress = mCurrentGun->data.heat
        ? gun::heatProgress(*mCurrentGun->data.heat, mHeatState.amount)
        : 0.0f;

    const bool freezeMove = mRefitOpen;
    mAnimCtx.inputAvailable = mKinValid;
    mAnimCtx.walkDist = static_cast<float>(freezeMove ? mRefitFrozenWalkDist : mWalkDist);
    mAnimCtx.inputUp = !freezeMove && mInputUp;
    mAnimCtx.inputDown = !freezeMove && mInputDown;
    mAnimCtx.inputLeft = !freezeMove && mInputLeft;
    mAnimCtx.inputRight = !freezeMove && mInputRight;
    mAnimCtx.onGround = freezeMove ? true : mOnGround;
    mAnimCtx.crouching = !freezeMove && mCrouching;
    mAnimCtx.sprinting = !freezeMove && mSprinting;
    mAnimCtx.movingSlowly = !freezeMove && mCrouching;
    mAnimCtx.moveMagnitude = (!freezeMove && mWalkMoving)
        ? std::clamp(mSmoothHorizSpeed / 4.32f, 0.08f, 1.5f)
        : 0.0f;
    mAnimCtx.timestamp = static_cast<int64_t>(nowSeconds * 1000.0);
    mAnimCtx.lastShootTimestamp = static_cast<int64_t>(mLastShotTime * 1000.0);
    mAnimCtx.shootCooldown = static_cast<int64_t>(std::max(0.0, (mNextShotTime - nowSeconds) * 1000.0));
}

void GunRuntime::startBoltLocked(double nowSeconds) {
    if (!mCurrentGun || mBolting || mReloading || mBarrel || mAmmo <= 0) return;
    if (mCurrentGun->data.bolt.value_or(pack::Bolt::OpenBolt) != pack::Bolt::ManualAction) return;

    mBolting = true;
    mBoltTimestampMs = static_cast<int64_t>(nowSeconds * 1000.0);

    bool started = true;
    if (mGunLogic) {
        auto api = makeScriptApiLocked(nowSeconds);
        started = mGunLogic->startBolt(api);
        mAmmo = api.ammo.magazine;
        mBarrel = api.ammo.barrel;
        mBoltTimestampMs = api.boltTimestamp > 0 ? api.boltTimestamp : mBoltTimestampMs;
    }
    if (!started) {
        mBolting = false;
        return;
    }

    double boltDur = std::max(0.0, static_cast<double>(mCurrentGun->data.boltActionTime));
    if (auto bit = mAnimations.find("bolt"); bit != mAnimations.end() && bit->second.duration > 0.05f) {
        boltDur = std::max(boltDur, static_cast<double>(bit->second.duration) * 0.80);
    }
    if (boltDur < 0.25) boltDur = 0.45;
    mBoltMinEnd = nowSeconds + boltDur;

    syncAnimCtxLocked(nowSeconds);

    sendLuaTriggerLocked("blot");
    if (!animHasPlayableSoundsLocked("bolt")) {
        playDisplaySoundLocked("bolt", 0.95f);
    }
}

void GunRuntime::triggerReload() {
    std::lock_guard lock(mMutex);
    triggerReloadLocked((mLastTick >= 0.0) ? mLastTick : monotonicNow());
}

void GunRuntime::triggerReloadLocked(double nowSeconds) {
    if (!mCurrentGun || mReloading || mBolting) return;

    if (isInventoryFeedLocked()) return;
    const auto boltKind = mCurrentGun->data.bolt.value_or(pack::Bolt::OpenBolt);
    const bool usesBarrel = (boltKind == pack::Bolt::ClosedBolt || boltKind == pack::Bolt::ManualAction);
    const bool full = (mAmmo >= mMaxAmmo) && (!usesBarrel || mBarrel);
    if (full) return;

    if (!hasUnlimitedReserveLocked() && effectiveInventoryAmmoLocked() <= 0) {
        playDisplaySoundLocked("dry_fire", 0.7f);
        mLastTrigger = "no_ammo";
        mRevision++;
        return;
    }

    const double now = nowSeconds;
    mReloadEmpty = (mAmmo == 0 && !mBarrel);
    mReloadFed = false;
    mReloadStart = now;
    mReloadState = gun::ReloadState{
        mReloadEmpty ? gun::ReloadStateType::EmptyFeeding : gun::ReloadStateType::TacticalFeeding,
        -1
    };
    mReloading = true;
    mInspecting = false;
    mBurstRemaining = 0;

    if (mGunLogic) {
        auto api = makeScriptApiLocked(now);
        const auto res = mGunLogic->startReload(api);
        mAmmo = api.ammo.magazine;
        mBarrel = api.ammo.barrel;
        if (res == lua::ReloadStartResult::Refused) {
            mReloading = false;
            mReloadState = gun::ReloadState{};
            return;
        }
    }

    const auto& rd = mCurrentGun->data.reload;
    mReloadFeedDur = std::max(0.15f, mReloadEmpty ? rd.feed.empty : rd.feed.tactical);
    mReloadEndDur = std::max(mReloadFeedDur + 0.1f, mReloadEmpty ? rd.cooldown.empty : rd.cooldown.tactical);

    if (mCurrentGun->data.forceAimExitOnReload) mAiming = false;

    syncAnimCtxLocked(now);
    sendLuaTriggerLocked("reload");
    if (mBridgeActive) queueGunActionLocked("reload", Json::array());

    const char* clipName = mReloadEmpty ? "reload_empty" : "reload_tactical";
    const char* introClip = mReloadEmpty ? "reload_intro_empty" : "reload_intro";
    const bool hasAnimSfx = animHasPlayableSoundsLocked(clipName)
                         || animHasPlayableSoundsLocked(introClip)
                         || animHasPlayableSoundsLocked("reload_loop");
    if (!hasAnimSfx) {
        playDisplaySoundLocked(clipName, 0.95f);
    }
    mRevision++;
}

void GunRuntime::triggerUnload() {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun || mReloading || mHeatState.locked) return;
    if (isInventoryFeedLocked()) return;
    const int chamber = (mBarrel && gun::hasChamberedRound(mCurrentGun->data.bolt, mBarrel)) ? 1 : 0;
    const int total = std::max(0, mAmmo) + chamber;
    if (total <= 0) {
        mRefitNotice = "Magazine already empty";
        mRefitNoticeUntil = ((mLastTick >= 0.0) ? mLastTick : monotonicNow()) + 1.8;
        mRevision++;
        return;
    }
    if (mBridgeActive && !queueGunActionLocked("unload", Json::array())) return;
    mLastMagazineWrite = mLastTick;
    mAmmo = 0;
    mBarrel = false;
    mFireHeld = false;
    mBurstRemaining = 0;
    mInspecting = false;
    mAnimCtx.ammo = 0;
    mAnimCtx.barrel = false;

    if (mCurrentDisplay && mCurrentDisplay->sounds.contains("reload_tactical")) {
        playDisplaySoundLocked("reload_tactical", 0.65f);
    } else {
        playDisplaySoundLocked("dry_fire", 0.85f);
    }
    ensureHudImageLocked(mCurrentDisplay, true);
    mSavedGunMags[itemStateKeyLocked()] = SavedMagState{0, false};
    mRefitNotice = "Unloaded " + std::to_string(total) + " rounds";
    mRefitNoticeUntil = ((mLastTick >= 0.0) ? mLastTick : monotonicNow()) + 2.0;
    mRevision++;
}

void GunRuntime::recordHitFeedback(bool killed, bool headshot, double nowSeconds, bool showMarker) {
    std::lock_guard lock(mMutex);
    const int64_t nowMs = static_cast<int64_t>(nowSeconds * 1000.0);
    if (showMarker && mConfig.hitMarkerEnable) {
        mHitMarker.mark(nowMs, killed, headshot);
    }
    if (killed && mConfig.killAmountEnable) {
        const int64_t timeoutMs = model::killamount::durationMsFromSeconds(mConfig.killAmountDurationSec);
        mKillAmount.markKill(nowMs, timeoutMs);
        mLastKillPopMs = nowMs;
    }
    mRevision++;
}

glm::vec3 GunRuntime::resolveTracerColorLocked(const pack::GunEntry& gun, const pack::GunDisplay* display) {

    const std::string cacheKey = (display ? gun.id.toString() : std::string("?")) + "|" +
                                 (gun.data.ammoId ? gun.data.ammoId->toString() : std::string());
    if (auto it = mTracerColorCache.find(cacheKey); it != mTracerColorCache.end()) {
        return it->second;
    }
    auto parseHex = [](const std::string& raw, glm::vec3& out) -> bool {
        size_t i = 0;
        while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '#')) ++i;
        if (i + 6 > raw.size()) return false;
        uint32_t v = 0;
        for (size_t k = 0; k < 6; ++k) {
            const char c = raw[i + k];
            uint32_t d = 0;
            if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(10 + c - 'A');
            else return false;
            v = (v << 4) | d;
        }
        out = glm::vec3(
            static_cast<float>((v >> 16) & 0xFFu) / 255.0f,
            static_cast<float>((v >> 8) & 0xFFu) / 255.0f,
            static_cast<float>(v & 0xFFu) / 255.0f
        );
        return true;
    };
    glm::vec3 resolved(1.0f, 0.91f, 0.74f);
    bool found = false;
    if (display) {
        if (auto it = display->raw.find("ammo"); it != display->raw.end() && it->is_object()) {
            if (auto tc = it->find("tracer_color"); tc != it->end() && tc->is_string()) {
                found = parseHex(tc->get<std::string>(), resolved);
            }
        }
    }
    if (!found && gun.data.ammoId) {
        if (const auto* entry = mRegistry.ammo(*gun.data.ammoId); entry && entry->index.display) {
            const std::string path = "assets/" + entry->index.display->ns + "/display/ammo/" +
                                     entry->index.display->path + ".json";
            if (auto txt = mRegistry.readFile(path, pack::ResourceLookup::Direct)) {
                try {
                    const auto j = nlohmann::json::parse(*txt);
                    if (auto tc = j.find("tracer_color"); tc != j.end() && tc->is_string()) {
                        found = parseHex(tc->get<std::string>(), resolved);
                    }
                } catch (...) {

                }
            }
        }
    }
    mTracerColorCache.emplace(cacheKey, resolved);
    return resolved;
}

void GunRuntime::triggerFireMode() {
    std::lock_guard lock(mMutex);
    if (mAvailableModes.size() <= 1) return;
    mFireModeIdx = (mFireModeIdx + 1) % mAvailableModes.size();
    mBurstRemaining = 0;
    sendLuaTriggerLocked("fire_select");
    playDisplaySoundLocked("fire_select", 0.75f);
    mRevision++;
}

void GunRuntime::triggerInspect() {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun || mReloading || mAiming || mHeatState.locked) return;

    if (mInspecting) {
        mInspecting = false;
        mInspectEnd = -1.0;
        sendLuaTriggerLocked("idle");
        if (mStopSoundSink) mStopSoundSink();
        mRevision++;
        return;
    }
    const bool isEmpty = isInventoryFeedLocked()
        ? (!hasUnlimitedInventoryAmmoLocked() && effectiveInventoryAmmoLocked() == 0)
        : (mAmmo == 0 && !mBarrel);
    const char* clipName = isEmpty ? "inspect_empty" : "inspect";
    double dur = 2.8;
    if (auto it = mAnimations.find(clipName); it != mAnimations.end() && it->second.duration > 0.25f) {
        dur = std::clamp(static_cast<double>(it->second.duration), 1.2, 8.0);
    } else if (auto it2 = mAnimations.find("inspect"); it2 != mAnimations.end() && it2->second.duration > 0.25f) {
        dur = std::clamp(static_cast<double>(it2->second.duration), 1.2, 8.0);
    }
    mInspecting = true;
    mInspectEnd = ((mLastTick >= 0.0) ? mLastTick : monotonicNow()) + dur;
    sendLuaTriggerLocked("inspect");
    if (!animHasPlayableSoundsLocked(clipName)) {
        playDisplaySoundLocked(isEmpty && mCurrentDisplay && mCurrentDisplay->sounds.contains("inspect_empty")
                                   ? "inspect_empty"
                                   : "inspect",
                               0.85f);
    }
    mRevision++;
}

void GunRuntime::triggerRefitToggle() {
    std::lock_guard lock(mMutex);
    mRefitOpen = !mRefitOpen;
    if (mRefitOpen) {
        mAiming = false;
        mFireHeld = false;
        mInspecting = false;
        mRefitFrozenWalkDist = mWalkDist;
        mRefitDesiredSlot = model::refitview::None;
        mRefitView.setOpen(true);
        sendLuaTriggerLocked("idle");
        mLastMoveState = "idle";
        mRefitPage = 0;
        ensureRefitIconsUploadedLocked();
    } else {
        mRefitDesiredSlot = model::refitview::None;
        mRefitPage = 0;
        mRefitView.setOpen(false);
        mLastMoveTrigTime = -1.0;
    }
    mRevision++;
}

void GunRuntime::closeRefit() {
    std::lock_guard lock(mMutex);
    if (!mRefitOpen) return;
    mRefitOpen = false;
    mRefitDesiredSlot = model::refitview::None;
    mRefitPage = 0;
    mRefitView.setOpen(false);
    mLastMoveTrigTime = -1.0;
    mRevision++;
}

void GunRuntime::selectRefitSlot(int slot) {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun) return;
    if (!mRefitOpen) {
        mRefitOpen = true;
        mAiming = false;
        mFireHeld = false;
        mInspecting = false;
        mRefitFrozenWalkDist = mWalkDist;
        mRefitView.setOpen(true);
        sendLuaTriggerLocked("idle");
        mLastMoveState = "idle";
    }
    const bool allowed = (slot >= 0 && slot < 6 && !mCompatAtts[static_cast<size_t>(slot)].empty());
    const int next = model::refit::nextSlotSelection(mRefitDesiredSlot, slot, allowed);
    mRefitDesiredSlot = next;
    mRefitPage = 0;
    mRefitView.changeView(mRefitDesiredSlot);
    ensureRefitIconsUploadedLocked();
    mRevision++;
}

void GunRuntime::equipRefitAttachment(int slot, const std::string& attId) {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun || slot < 0 || slot >= 6) return;
    const size_t s = static_cast<size_t>(slot);
    const bool enforceSurvival = mBridgeActive && mGameTypeKnown && !mIsCreative && mConfig.survivalAttLock;
    const std::string prevId = mActiveInstalled[s];

    if (attId.empty()) {
        if (!prevId.empty()) {
            if (requestHeldAttachmentLocked(s, {})) {
                if (auto rid = pack::ResourceId::parse(prevId)) playAttachmentSoundLocked(*rid, "uninstall");
                return;
            }
            if (auto rid = pack::ResourceId::parse(prevId)) {
                playAttachmentSoundLocked(*rid, "uninstall");
            }
            if (enforceSurvival) {
                mOwnedAttachments[prevId] += 1;
            }
            mActiveInstalled[s].clear();
            if (s == 0) mScopeZoomIndex = 0;
            mGunLoadouts[mCurrentGun->id.toString()] = mActiveInstalled;
            refreshAttachmentStateLocked(true);
            saveLoadoutsToDiskLocked();
            mRevision++;
        }
        return;
    }

    const auto& list = mCompatAtts[s];
    const pack::ResourceId* matched = nullptr;
    for (const auto& cid : list) {
        if (cid.toString() == attId) { matched = &cid; break; }
    }
    if (!matched) return;

    if (prevId == attId) return;

    const bool isBuiltinNow = prevId.empty() && mActiveRenderAtts[s] && mActiveRenderAtts[s]->toString() == attId;
    if (isBuiltinNow) return;

    if (enforceSurvival) {
        auto it = mOwnedAttachments.find(attId);
        const int have = (it != mOwnedAttachments.end()) ? it->second : 0;
        if (have <= 0) {
            playDisplaySoundLocked("dry_fire", 0.55f);
            mRefitNotice = "Locked - requires attachment item in inventory";
            mRefitNoticeUntil = (mLastTick >= 0.0 ? mLastTick : monotonicNow()) + 2.4;
            mRevision++;
            return;
        }

        if (requestHeldAttachmentLocked(s, attId)) {
            playAttachmentSoundLocked(*matched, "install");
            return;
        }
        if (have <= 1) mOwnedAttachments.erase(it);
        else it->second = have - 1;
        if (!prevId.empty()) {
            mOwnedAttachments[prevId] += 1;
        }
    }

    if (requestHeldAttachmentLocked(s, attId)) {
        playAttachmentSoundLocked(*matched, "install");
        return;
    }
    mRefitNotice.clear();
    mActiveInstalled[s] = attId;
    playAttachmentSoundLocked(*matched, "install");
    if (s == 0) mScopeZoomIndex = 0;
    mGunLoadouts[mCurrentGun->id.toString()] = mActiveInstalled;
    refreshAttachmentStateLocked(true);
    saveLoadoutsToDiskLocked();
    ensureRefitIconsUploadedLocked();
    mRevision++;
}

void GunRuntime::stepRefitPage(int delta, int perPage) {
    std::lock_guard lock(mMutex);
    if (!mRefitOpen || mRefitDesiredSlot < 0 || mRefitDesiredSlot >= 6 || delta == 0) return;
    const int pp = std::clamp(perPage, 1, model::refit::PerPage);
    const int total = static_cast<int>(mCompatAtts[static_cast<size_t>(mRefitDesiredSlot)].size());
    const int pages = std::max(1, (total + pp - 1) / pp);
    const int next = std::clamp(mRefitPage + delta, 0, pages - 1);
    if (next == mRefitPage) return;
    mRefitPage = next;
    ensureRefitIconsUploadedLocked();
    mRevision++;
}

void GunRuntime::cycleRefitSlot() {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun) return;
    if (!mRefitOpen) {
        mRefitOpen = true;
        mAiming = false;
        mFireHeld = false;
        mInspecting = false;
        mRefitFrozenWalkDist = mWalkDist;
        mRefitView.setOpen(true);
        sendLuaTriggerLocked("idle");
        mLastMoveState = "idle";
    }

    std::vector<int> order;
    order.push_back(model::refitview::None);
    for (int s = 0; s < 6; ++s) {
        if (!mCompatAtts[static_cast<size_t>(s)].empty()) {
            order.push_back(s);
        }
    }
    size_t pos = 0;
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == mRefitDesiredSlot) { pos = i; break; }
    }
    mRefitDesiredSlot = order[(pos + 1) % order.size()];
    mRefitPage = 0;
    mRefitView.changeView(mRefitDesiredSlot);
    ensureRefitIconsUploadedLocked();
    mRevision++;
}

void GunRuntime::stepRefitAttachment(int delta) {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun || delta == 0) return;

    if (mRefitDesiredSlot < 0 || mRefitDesiredSlot >= 6 ||
        mCompatAtts[static_cast<size_t>(mRefitDesiredSlot)].empty()) {
        int firstSlot = -1;
        for (int s = 0; s < 6; ++s) {
            if (!mCompatAtts[static_cast<size_t>(s)].empty()) { firstSlot = s; break; }
        }
        if (firstSlot < 0) return;
        mRefitDesiredSlot = firstSlot;
        mRefitView.changeView(mRefitDesiredSlot);
    }

    const size_t s = static_cast<size_t>(mRefitDesiredSlot);
    const auto& list = mCompatAtts[s];
    if (list.empty()) return;

    const int count = static_cast<int>(list.size()) + 1;
    int cur = 0;
    if (!mActiveInstalled[s].empty()) {
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].toString() == mActiveInstalled[s]) {
                cur = static_cast<int>(i) + 1;
                break;
            }
        }
    }
    const std::string prevId = mActiveInstalled[s];
    const bool enforceSurvival = mBridgeActive && mGameTypeKnown && !mIsCreative && mConfig.survivalAttLock;
    const int stepDir = (delta > 0) ? 1 : -1;
    int next = cur;
    for (int tries = 0; tries < count; ++tries) {
        const int cand = ((next + stepDir) % count + count) % count;
        next = cand;
        if (cand == cur) break;
        if (cand == 0 || !enforceSurvival) break;
        const std::string cid = list[static_cast<size_t>(cand - 1)].toString();
        auto oit = mOwnedAttachments.find(cid);
        if (oit != mOwnedAttachments.end() && oit->second > 0) break;
    }
    if (next == cur) {
        if (enforceSurvival) {
            playDisplaySoundLocked("dry_fire", 0.55f);
            mRefitNotice = "No other owned attachments for this slot";
            mRefitNoticeUntil = (mLastTick >= 0.0 ? mLastTick : monotonicNow()) + 2.2;
            mRevision++;
        }
        return;
    }

    if (requestHeldAttachmentLocked(s, next == 0 ? std::string{} : list[static_cast<size_t>(next - 1)].toString())) {
        if (auto sound = pack::ResourceId::parse(next == 0 ? prevId : list[static_cast<size_t>(next - 1)].toString()))
            playAttachmentSoundLocked(*sound, next == 0 ? "uninstall" : "install");
        return;
    }
    if (next == 0) {
        if (enforceSurvival && !prevId.empty()) {
            mOwnedAttachments[prevId] += 1;
        }
        mActiveInstalled[s].clear();
        if (auto rid = pack::ResourceId::parse(prevId)) {
            playAttachmentSoundLocked(*rid, "uninstall");
        }
    } else {
        const auto& newId = list[static_cast<size_t>(next - 1)];
        const std::string newStr = newId.toString();
        if (enforceSurvival) {
            auto oit = mOwnedAttachments.find(newStr);
            if (oit == mOwnedAttachments.end() || oit->second <= 0) return;
            if (oit->second <= 1) mOwnedAttachments.erase(oit);
            else oit->second -= 1;
            if (!prevId.empty()) mOwnedAttachments[prevId] += 1;
        }
        mActiveInstalled[s] = newStr;
        playAttachmentSoundLocked(newId, "install");
    }

    if (s == 0) mScopeZoomIndex = 0;
    mGunLoadouts[mCurrentGun->id.toString()] = mActiveInstalled;
    refreshAttachmentStateLocked(true);
    saveLoadoutsToDiskLocked();
    ensureRefitIconsUploadedLocked();
    mRevision++;
}

void GunRuntime::toggleRefitStats() {
    std::lock_guard lock(mMutex);
    mRefitShowStats = !mRefitShowStats;
    playDisplaySoundLocked("fire_select", 0.25f);
    mRevision++;
}

void GunRuntime::clearRefitAttachment() {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun) return;
    const bool enforceSurvival = mBridgeActive && mGameTypeKnown && !mIsCreative && mConfig.survivalAttLock;
    if (mBridgeActive && mHoldingGun) {
        for (size_t i = 0; i < mActiveInstalled.size(); ++i) {
            if (!mActiveInstalled[i].empty() && (mRefitDesiredSlot < 0 || static_cast<int>(i) == mRefitDesiredSlot))
                requestHeldAttachmentLocked(i, {});
        }
        return;
    }
    bool changed = false;
    pack::ResourceId sfxId{"tacz", "attachments/attachment_general_uninstall"};
    bool played = false;
    if (mRefitDesiredSlot >= 0 && mRefitDesiredSlot < 6) {
        const size_t s = static_cast<size_t>(mRefitDesiredSlot);
        if (!mActiveInstalled[s].empty()) {
            const std::string prevId = mActiveInstalled[s];
            if (auto rid = pack::ResourceId::parse(prevId)) {
                playAttachmentSoundLocked(*rid, "uninstall");
                played = true;
            }
            if (enforceSurvival) {
                mOwnedAttachments[prevId] += 1;
            }
            mActiveInstalled[s].clear();
            if (s == 0) mScopeZoomIndex = 0;
            changed = true;
        }
    } else {
        for (size_t s = 0; s < 6; ++s) {
            if (!mActiveInstalled[s].empty()) {
                const std::string prevId = mActiveInstalled[s];
                if (enforceSurvival) {
                    mOwnedAttachments[prevId] += 1;
                }
                mActiveInstalled[s].clear();
                changed = true;
            }
        }
        mScopeZoomIndex = 0;
    }
    if (!changed) return;
    if (!played) playSoundResourceLocked(sfxId, 0.75f, 1.0f);
    mGunLoadouts[mCurrentGun->id.toString()] = mActiveInstalled;
    refreshAttachmentStateLocked(true);
    saveLoadoutsToDiskLocked();
    mRevision++;
}

void GunRuntime::cycleScopeZoom() {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun || mEffStats.zoomCount <= 1) return;
    mScopeZoomIndex = (mScopeZoomIndex + 1) % mEffStats.zoomCount;
    refreshAttachmentStateLocked(false);
    playDisplaySoundLocked("fire_select", 0.55f);
    mRevision++;
}

bool GunRuntime::isRefitOpen() const {
    std::lock_guard lock(mMutex);
    return mRefitOpen;
}

bool GunRuntime::isAiming() const {
    std::lock_guard lock(mMutex);
    return mAiming || mAimProgress > 0.35f;
}

bool GunRuntime::hasMultiZoomScope() const {
    std::lock_guard lock(mMutex);
    return mCurrentGun != nullptr && mEffStats.zoomCount > 1;
}

void GunRuntime::toggleWeaponSling() {
    (void)scriptBridge::queueAction(Json::array({"sling", Json::array()}));
}

void GunRuntime::triggerMelee() {
    std::lock_guard lock(mMutex);
    if (!mCurrentGun || mMeleeing) return;
    const double now = (mLastTick >= 0.0) ? mLastTick : monotonicNow();
    mMeleeing = true;
    mMeleeStart = now;
    mMeleeDuration = 0.42;
    mMeleeEnd = now + mMeleeDuration;
    mInspecting = false;
    if (mAiming) mAiming = false;

    const bool hasPush = mAnimations.contains("melee_push");
    const bool hasStock = mAnimations.contains("melee_stock");
    const bool hasBayonet = mAnimations.contains("melee_bayonet_1");
    mMeleeHasLuaClip = (hasPush || hasStock || hasBayonet);

    if (hasBayonet) {
        sendLuaTriggerLocked("bayonet_muzzle");
    } else if (hasStock) {
        sendLuaTriggerLocked("bayonet_stock");
    } else {
        sendLuaTriggerLocked("bayonet_push");
    }

    bool played = false;
    if (mCurrentDisplay) {
        if (mCurrentDisplay->sounds.contains("melee_push")) {
            playDisplaySoundLocked("melee_push", 0.92f);
            played = true;
        } else if (mCurrentDisplay->sounds.contains("melee_stock")) {
            playDisplaySoundLocked("melee_stock", 0.92f);
            played = true;
        } else if (mCurrentDisplay->sounds.contains("melee_bayonet")) {
            playDisplaySoundLocked("melee_bayonet", 0.92f);
            played = true;
        }
    }
    if (!played) {
        const int variant = 1 + static_cast<int>(nextRandomUnitLocked() * 3.0f) % 3;
        char spath[48];
        std::snprintf(spath, sizeof(spath), "melee_stock/melee_stock_0%d", variant);
        playSoundResourceLocked(pack::ResourceId{"tacz", spath}, 0.88f, 0.96f + nextRandomUnitLocked() * 0.08f);
    }

    if (mServerBallisticsEnabled) queueGunActionLocked("melee", Json::array());
    mRevision++;
}

void GunRuntime::setCrawl(bool crawling) {
    std::lock_guard lock(mMutex);
    if (!mConfig.enableCrawl) {
        mCrawlRequested = false;
        mCrawling = mNativeCrawling;
        mRevision++;
        return;
    }
    mCrawlRequested = crawling;
    const bool allowCrawl = !mCurrentGun || mCurrentGun->data.canCrawl;
    const bool gunActive = !mHoldOnlyHud || !mBridgeActive || mHoldingGun;
    mCrawling = (mCrawlRequested && allowCrawl && gunActive) || mNativeCrawling;
    mRevision++;
}

void GunRuntime::setHudVisible(bool visible) {
    std::lock_guard lock(mMutex);
    mHudVisible = visible;
    mRevision++;
}

void GunRuntime::setHoldOnlyHud(bool holdOnly) {
    std::lock_guard lock(mMutex);
    mHoldOnlyHud = holdOnly;
    mRevision++;
}

void GunRuntime::fireOneShotLocked(double nowSeconds) {
    if (!mCurrentGun) return;
    const auto boltKind = mCurrentGun->data.bolt.value_or(pack::Bolt::OpenBolt);
    const bool invFeed = isInventoryFeedLocked();
    const bool infinite = invFeed ? hasUnlimitedInventoryAmmoLocked() : mCurrentGun->data.reload.infinite;

    const int previousMagazine = mAmmo;
    const bool previousChamber = mBarrel;
    const int previousPending = mPendingConsumeTotal;
    if (invFeed) {
        if (!infinite) {
            if (effectiveInventoryAmmoLocked() <= 0) return;
            mPendingConsumeTotal++;

            int pickSlot = -1;
            int skip = mPendingConsumeTotal - 1;
            for (const auto& entry : mInvAmmo.slots) {
                if (skip < entry.count) {
                    pickSlot = entry.slot;
                    break;
                }
                skip -= entry.count;
            }
            if (pickSlot >= 0) {
                if (mPendingConsumeSlot >= 0 && mPendingConsumeSlot != pickSlot) {
                    flushPendingAmmoConsumeLocked(nowSeconds, true);
                }
                mPendingConsumeSlot = pickSlot;
                mPendingConsumeSlotCount++;
                flushPendingAmmoConsumeLocked(nowSeconds, false);
            }
            mAmmo = effectiveInventoryAmmoLocked();
        } else {
            mAmmo = (mIsCreative && mInvAmmo.creativeBox) ? 9999 : (mInvAmmo.totalCount > 0 ? mInvAmmo.totalCount : 9999);
        }
    } else if (!infinite) {
        if (boltKind == pack::Bolt::ManualAction) {

            if (!mBarrel) return;
            mBarrel = false;
        } else if (boltKind == pack::Bolt::ClosedBolt) {
            if (!mBarrel) {
                if (mAmmo <= 0) return;
                mAmmo--;
                mBarrel = true;
            }
            if (mAmmo > 0) {
                mAmmo--;
                mBarrel = true;
            } else {
                mBarrel = false;
            }
        } else {
            if (mAmmo <= 0) return;
            mAmmo--;
        }
    }

    const auto mode = mAvailableModes[mFireModeIdx];
    if (mServerBallisticsEnabled && mCurrentGun) {
        const auto& b = mCurrentGun->data.bullet;
        const auto& data = mCurrentGun->data;
        float heatInaccMul = 1.f;
        if (data.heat) {
            auto nextHeat = mHeatState;
            gun::addShotHeat(*data.heat, nextHeat);
            heatInaccMul = std::clamp(gun::heatInaccuracyMod(*data.heat, nextHeat.amount), 0.25f, 4.0f);
        }
        const auto type = gun::inaccuracyType(mAiming, mCrouching, mTickSpeed / 20.0, mCrawling);
        const float base = gun::inaccuracy(data, mode, type);
        const float spread = std::clamp(pack::attachmentInaccuracy(mRegistry, data, mActiveInstalled, type, base)
                                        * heatInaccMul, 0.f, 18.f);
        const auto* adjust = data.fireModeAdjustFor(mode);
        const float speed = static_cast<float>(pack::attachmentProperty(mRegistry, data, mActiveInstalled,
            b.speed + (adjust ? adjust->speed : 0.f), "ammo_speed"));
        const float spdScaled = std::clamp(static_cast<float>(gun::bulletSpeedPerTick(speed) * 20.0)
                                          * mConfig.bulletSpeedMult, 0.01f, 3600.f);
        const int pellets = std::clamp(pack::attachmentBulletAmount(mRegistry, data, mActiveInstalled), 1, 24);
        const float pitch = mKinValid && mHasTurnAngles ? mShotPitch : 999.f;
        const float yaw = mKinValid && mHasTurnAngles ? std::remainder(mShotYaw, 360.f) : 999.f;
        const float p = glm::radians(pitch == 999.f ? 0.f : pitch);
        const float y = glm::radians(yaw == 999.f ? 0.f : yaw);
        const glm::vec3 right{-std::cos(y), 0.f, -std::sin(y)};
        const glm::vec3 up{-std::sin(y)*std::sin(p), std::cos(p), std::cos(y)*std::sin(p)};
        const glm::vec3 view = glm::cross(up, right);
        Json jitter = Json::array();
        const int tInt = b.tracerCountInterval;
        const int isTracer = (mConfig.fpBulletTracer && tInt >= 0 && (mTracerCounter % (tInt + 1) == 0)) ? 1 : 0;
        mTracerCounter++;

        const auto color = isTracer ? resolveTracerColorLocked(*mCurrentGun, mCurrentDisplay) : glm::vec3(0.f);
        size_t newTracers = 0;
        for (int i = 0; i < pellets; ++i) {
            const glm::vec3 delta = glm::vec3(gun::spreadVelocity({0., 0., 1.}, 1., spread, mShellRng))
                                    - glm::vec3(0.f, 0.f, 1.f);
            jitter.push_back(delta.x);
            jitter.push_back(delta.y);
            jitter.push_back(delta.z);
            if (!isTracer || i >= 6 || !mFirstPerson || !mKinValid || !mHasTurnAngles) continue;
            RenderFrame3D::TracerRequest tr;
            tr.color = color;
            tr.origin = {mTickPosX, mTickPosY, mTickPosZ};
            tr.velocity = (view + delta) * (spdScaled * 0.05f);
            tr.gravity = b.gravity;
            tr.friction = b.friction;
            tr.lifeTicks = std::max(1, std::clamp(static_cast<int>(b.life * 20.f), 1, 160) - 1);
            tr.startMs = static_cast<int64_t>(nowSeconds * 1000.0);
            tr.size = (pellets > 1) ? 0.78f : ((b.damage >= 18.0f) ? 1.25f : 1.0f);
            if (mPendingTracers.size() >= 32) mPendingTracers.erase(mPendingTracers.begin());
            mPendingTracers.push_back(tr);
            ++newTracers;
        }

        const float aim = std::clamp(mAimProgress, 0.0f, 1.0f);
        const int modeId = mode == pack::FireMode::Burst ? 2 : (mode == pack::FireMode::Auto ? 1 : 0);
        const bool liveMuzzle = mMuzzleSampleEpoch == mGunSessionEpoch &&
            nowSeconds - mMuzzleSampleTime >= 0.0 && nowSeconds - mMuzzleSampleTime < 0.12;
        const glm::vec3 origin = liveMuzzle ? mMuzzleOrigin : glm::vec3(0.17f, -0.13f, -0.6f);
        if (queueGunActionLocked("fire", Json::array({aim, pitch, yaw, modeId,
            origin.x, origin.y, -origin.z, std::move(jitter), spdScaled,
            mEffStats.silenced || mEffStats.muzzleFlashScale <= 0.01f ? 0 : 1}))) {
            mLastMagazineWrite = nowSeconds;
        } else if (mBridgeActive) {
            mAmmo = previousMagazine;
            mBarrel = previousChamber;
            mPendingConsumeTotal = previousPending;
            mPendingTracers.resize(mPendingTracers.size() - newTracers);
            mBurstRemaining = 0;
            mNextShotTime = nowSeconds + 0.05;
            return;
        }
    }

    mShotsFired++;
    mLastShotTime = nowSeconds;
    mMuzzleShotTime = nowSeconds;
    mMuzzleRotationDeg = nextRandomUnitLocked() * 360.0f;
    mInspecting = false;
    mRecoilKick = std::min(1.0f, mRecoilKick + (mAiming ? 0.28f : 0.48f));

    const bool mk23 = isStockMk23(*mCurrentGun);
    const int baseModRpm = std::max(30, mEffStats.rpm + (mk23 ? 250 : 0));
    int effectiveRpm = baseModRpm;
    if (mCurrentGun->data.heat.has_value()) {
        const auto& h = *mCurrentGun->data.heat;
        const bool wasLocked = mHeatState.locked;
        gun::addShotHeat(h, mHeatState);
        mHeatTimestampMs = static_cast<int64_t>(nowSeconds * 1000.0);
        effectiveRpm = std::max(30, gun::heatRpm(baseModRpm, h, mHeatState.amount));
        if (!wasLocked && mHeatState.locked) {
            mBurstRemaining = 0;
            flushPendingAmmoConsumeLocked(nowSeconds, true);
            syncAnimCtxLocked(nowSeconds);
            sendLuaTriggerLocked("over_heat");
            playDisplaySoundLocked("over_heat", 1.0f);
        }
    }

    double interval = 60.0 / static_cast<double>(effectiveRpm);
    if (mode == pack::FireMode::Burst && mCurrentGun->data.burst.bpm > 0) {
        interval = 60.0 / static_cast<double>(mk23 ? 900 : mCurrentGun->data.burst.bpm);
    }
    const bool continuing = (mode == pack::FireMode::Auto || mBurstRemaining > 0) &&
        mNextShotTime > 0.0 && nowSeconds - mNextShotTime < std::min(interval, 0.04);
    mNextShotTime = (continuing ? mNextShotTime : nowSeconds) + interval;

    mShellEmittedThisShot = false;
    syncAnimCtxLocked(nowSeconds);
    sendLuaTriggerLocked("shoot");

    if (!mShellEmittedThisShot && boltKind != pack::Bolt::ManualAction &&
        mCurrentModel && mCurrentModel->shellSettings && !mCurrentModel->shellWindows.empty() &&
        !mLuaReady) {
        std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
        const auto& rv = mCurrentModel->shellSettings->randomVelocity;
        model::shell::Request req;
        req.window = 0;
        req.at = static_cast<int64_t>(nowSeconds * 1000.0);
        req.randomOffset = {dist(mShellRng) * rv[0], dist(mShellRng) * rv[1], dist(mShellRng) * rv[2]};
        if (mPendingShells.size() >= 24) mPendingShells.erase(mPendingShells.begin());
        mPendingShells.push_back(req);
    }

    if (mEffStats.silenced && mCurrentDisplay && mCurrentDisplay->sounds.contains("silence")) {
        playDisplaySoundLocked("silence", 0.65f);
    } else if (mEffStats.silenced) {
        playDisplaySoundLocked("shoot", 0.45f);
    } else {
        playDisplaySoundLocked("shoot", 1.0f);
    }

    if (mCameraRecoilEnabled && mCurrentGun) {
        const float zoom = std::max(1.0f, mEffStats.zoom);
        const float crawlMul = mCrawling ? std::clamp(mCurrentGun->data.crawlRecoilMultiplier, 0.1f, 2.0f) : 1.0f;
        const float baseMod = model::cameraRecoilModifier(mAimProgress, zoom, crawlMul, 1.0f);
        auto pCurve = model::buildRecoilCurve(mCurrentGun->data.recoil.pitch, baseMod * mEffStats.recoilPitchMul, mRecoilRng);
        auto yCurve = model::buildRecoilCurve(mCurrentGun->data.recoil.yaw, baseMod * mEffStats.recoilYawMul, mRecoilRng);
        if (pCurve.spline || yCurve.spline) {
            mCameraRecoil.shot(std::move(pCurve.spline), std::move(yCurve.spline), nowSeconds * 1000.0);
        }
    }

    const bool nowEmpty = invFeed
        ? (!hasUnlimitedInventoryAmmoLocked() && effectiveInventoryAmmoLocked() == 0)
        : (mAmmo == 0 && !mBarrel);
    ensureHudImageLocked(mCurrentDisplay, nowEmpty);
    if (nowEmpty && mConfig.autoReload && !invFeed && !mReloading && !mRefitOpen) {

        if (hasUnlimitedReserveLocked() || effectiveInventoryAmmoLocked() > 0) {
            mFireHeld = false;
            triggerReloadLocked(nowSeconds);
        }
    }
    mRevision++;
}

void GunRuntime::tick(double nowSeconds) {
    std::lock_guard lock(mMutex);
    const bool walkCap = mKinValid && mHoldingGun && (mAiming || mFireHeld || mReloading || mBurstRemaining > 0);
    if (walkCap != mWalkCapArmed) {
        mWalkCapArmed = walkCap;
        setWalkCapActive(walkCap);
    }
    if (walkCap) mSprinting = false;
    if (mBridgeActive && mHoldingGun && mCurrentGun && mHeldScriptSlot >= 0) {
        const bool aiming = mAiming && !mRefitOpen;
        const int stance = (aiming ? 1 : 0) | (mReloading ? 2 : 0) | (mSprinting ? 4 : 0);
        if (stance != mSentStance || nowSeconds >= mNextStanceSync) {
            const float factor = mEffStats.weightFactor *
                (1.f + model::movementModifier(mEffStats.movement, aiming, mReloading));
            const bool sent = queueGunActionLocked("stance", Json::array({stance, factor}));
            mSentStance = stance;
            mNextStanceSync = nowSeconds + (sent ? 0.4 : 0.05);
        }
    } else mSentStance = -1;
    if (mStartTime < 0.0) mStartTime = nowSeconds;
    if (mLastTick >= 0.0 && (nowSeconds - mLastTick) < 0.002) {

        return;
    }
    if (!mRefitNotice.empty() && mRefitNoticeUntil > 0.0 && nowSeconds > mRefitNoticeUntil) {
        mRefitNotice.clear();
        mRefitNoticeUntil = -1.0;
        mRevision++;
    }

    const bool thermViewNow = GunRenderer3D::thermalViewActive();
    if (thermViewNow != gLastThermCfgView) {
        gLastThermCfgView = thermViewNow;
        mConfigSyncPending = true;
    }
    if (mConfigSyncPending && mBridgeActive && mKinValid && nowSeconds - mLastCfgSyncTime >= 0.25) {
        mLastCfgSyncTime = nowSeconds;
        const int flags =
            (mConfig.destroyGlass ? 1 : 0) |
            (mConfig.explosiveBreaksBlocks ? 2 : 0) |
            (mConfig.igniteBlock ? 4 : 0) |
            (mConfig.igniteEntity ? 8 : 0) |
            (mConfig.creativeConsumeAmmo ? 16 : 0) |
            (mConfig.hitMarkerEnable ? 32 : 0) |
            (mConfig.killAmountEnable ? 64 : 0) |
            (thermViewNow ? 128 : 0);
        mConfigSyncPending = !scriptBridge::queueAction(Json::array({"preferences", Json::array({
            flags, std::clamp(mConfig.soundAlertDistance, 0, 128),
            std::clamp(mConfig.targetSoundDistance, 16, 256),
            std::clamp(mConfig.damageCounterResetSec, 1, 30)
        })}));
    }
    if (mLastTick < 0.0) mLastTick = nowSeconds;
    const float dt = static_cast<float>(std::clamp(nowSeconds - mLastTick, 0.0, 0.2));
    mLastTick = nowSeconds;
    if (!mCurrentGun) return;

    bool changed = false;

    const float aimDur = std::max(0.04f, mEffStats.adsSeconds);
    const float targetAim = (mAiming && !mReloading && !mRefitOpen) ? 1.0f : 0.0f;

    {
        const auto rSnap = mRefitView.advance(static_cast<int64_t>(nowSeconds * 1000.0));
        if (mRefitOpen && rSnap.opening >= 1.0f && rSnap.transition >= 1.0f && rSnap.to != mRefitDesiredSlot) {
            mRefitView.changeView(mRefitDesiredSlot);
        }
    }
    if (std::fabs(mAimProgress - targetAim) > 0.001f) {
        const float step = dt / aimDur;
        mAimProgress = targetAim > mAimProgress
            ? std::min(targetAim, mAimProgress + step)
            : std::max(targetAim, mAimProgress - step);
        changed = true;
    }

    if (mRecoilKick > 0.001f) {
        mRecoilKick = std::max(0.0f, mRecoilKick - dt * 4.5f);
        changed = true;
    }

    if (mInspecting && nowSeconds >= mInspectEnd) {
        mInspecting = false;
        changed = true;
    }
    if (mMeleeing && nowSeconds >= mMeleeEnd) {
        mMeleeing = false;
        changed = true;
    }

    const auto boltKind = mCurrentGun->data.bolt.value_or(pack::Bolt::OpenBolt);

    if (mReloading) {
        const int prevAmmo = mAmmo;
        const bool prevBarrel = mBarrel;

        if (mFireHeld && !mSemiLatched && (mBarrel || mAmmo > 0) && mAnimations.contains("reload_loop")) {
            if (mGunLogic) {
                auto api = makeScriptApiLocked(nowSeconds);
                mGunLogic->interruptReload(api);
                mAmmo = api.ammo.magazine;
                mBarrel = api.ammo.barrel;
            }
            sendLuaTriggerLocked("cancel_reload");
            mSemiLatched = true;
        }
        if (mGunLogic) {
            auto api = makeScriptApiLocked(nowSeconds);
            mReloadState = mGunLogic->tickReload(api);
            int nextAmmo = api.ammo.magazine;
            bool nextBarrel = api.ammo.barrel;
            const int prevTotal = prevAmmo + (prevBarrel ? 1 : 0);
            const int wantTotal = nextAmmo + (nextBarrel ? 1 : 0);
            const int gained = wantTotal - prevTotal;
            if (gained > 0 && !hasUnlimitedReserveLocked()) {
                const int avail = effectiveInventoryAmmoLocked();
                const int fed = std::min(gained, avail);
                if (fed < gained) {
                    int deficit = gained - fed;
                    const int takeMag = std::min(deficit, nextAmmo);
                    nextAmmo -= takeMag;
                    deficit -= takeMag;
                    if (deficit > 0 && nextBarrel) {
                        nextBarrel = false;
                    }

                    mReloadState = gun::ReloadState{};
                }
            }
            mAmmo = nextAmmo;
            mBarrel = nextBarrel;
            mReloading = gun::isReloading(mReloadState.type);
            if ((mAmmo != prevAmmo || mBarrel != prevBarrel) && (mAmmo > 0 || mBarrel)) {
                ensureHudImageLocked(mCurrentDisplay, false);
            }
        } else {
            const double elapsed = nowSeconds - mReloadStart;
            if (!mReloadFed && elapsed >= mReloadFeedDur) {
                mReloadFed = true;
                const bool usesBarrel = (boltKind == pack::Bolt::ClosedBolt || boltKind == pack::Bolt::ManualAction);
                const int targetMag = mMaxAmmo;
                const bool wantBarrel = usesBarrel;
                if (hasUnlimitedReserveLocked()) {
                    mAmmo = targetMag;
                    if (wantBarrel) mBarrel = true;
                } else {
                    int avail = effectiveInventoryAmmoLocked();
                    if (wantBarrel && !mBarrel && avail > 0) {
                        mBarrel = true;
                        avail--;
                    }
                    const int needMag = std::max(0, targetMag - mAmmo);
                    const int addMag = std::min(needMag, avail);
                    mAmmo += addMag;
                }
                ensureHudImageLocked(mCurrentDisplay, !(mAmmo > 0 || mBarrel));
            }
            if (elapsed >= mReloadEndDur) {
                mReloading = false;
                mReloadState = gun::ReloadState{};
            }
        }
        const int added = mAmmo + int(mBarrel) - prevAmmo - int(prevBarrel);
        if (added > 0 && mBridgeActive) {
            if (queueGunActionLocked("feed", Json::array({added}))) {
                mLastMagazineWrite = nowSeconds;
                if (!hasUnlimitedReserveLocked()) mPendingConsumeTotal += added;
            } else {
                mAmmo = prevAmmo;
                mBarrel = prevBarrel;
                mReloading = false;
                mReloadState = gun::ReloadState{};
                ensureHudImageLocked(mCurrentDisplay, mAmmo == 0 && !mBarrel);
            }
        }
        changed = true;
    }

    if (mBolting) {
        bool stillBolting = (nowSeconds < mBoltMinEnd);
        if (mGunLogic && !mBarrel) {
            auto api = makeScriptApiLocked(nowSeconds);
            const bool scriptBusy = mGunLogic->tickBolt(api);
            mAmmo = api.ammo.magazine;
            mBarrel = api.ammo.barrel;
            stillBolting = stillBolting || scriptBusy;
        }
        if (!stillBolting) {
            if (!mBarrel && mAmmo > 0) {
                mAmmo--;
                mBarrel = true;
            }
            mBolting = false;
            ensureHudImageLocked(mCurrentDisplay, !(mAmmo > 0 || mBarrel));
        }
        changed = true;
    }

    const bool invFeed = isInventoryFeedLocked();
    const bool hasRound = invFeed
        ? (hasUnlimitedInventoryAmmoLocked() || effectiveInventoryAmmoLocked() > 0)
        : (mCurrentGun->data.reload.infinite || mAmmo > 0 || mBarrel);
    const bool allowActions = !mBridgeActive || mHoldingGun;

    if (allowActions && !invFeed && boltKind == pack::Bolt::ManualAction && !mReloading && !mMeleeing && !mBolting &&
        !mBarrel && mAmmo > 0 && nowSeconds >= mNextShotTime) {
        startBoltLocked(nowSeconds);
        changed = true;
    }

    const bool readyToFire = (!invFeed && boltKind == pack::Bolt::ManualAction)
        ? (mCurrentGun->data.reload.infinite || mBarrel)
        : hasRound;

    if (allowActions) {
        mChargeTickAccum += static_cast<double>(dt);
        if (mChargeTickAccum >= 0.05) {
            mChargeTickAccum -= 0.05;
            const auto chargeMode = mAvailableModes[mFireModeIdx];
            auto const* chargeCfg = mCurrentGun->data.chargeDataFor(chargeMode);
            if (chargeCfg && gun::ChargeState::valid(*chargeCfg)) {
                const bool continuous = (chargeMode == pack::FireMode::Auto);
                const bool cooldownReady = nowSeconds >= mNextShotTime;
                const bool canCharge = !mReloading && !mMeleeing && !mBolting && !mHeatState.locked;
                mChargeState.input(mFireHeld);
                mChargeState.tick(chargeCfg, canCharge, cooldownReady, continuous);
                if (mChargeState.charging && !mChargeInputSent) {
                    sendLuaTriggerLocked("input_charging");
                    mChargeInputSent = true;
                }
                if (!mChargeState.charging && mChargeInputSent) {
                    sendLuaTriggerLocked("input_charging_exit");
                    mChargeInputSent = false;
                }
                mAnimCtx.charging = mChargeState.charging;
                mAnimCtx.chargeProgress = mChargeState.progress;
                mAnimCtx.maxCharge = chargeCfg->maxCharge;
                mAnimCtx.chargeThreshold = chargeCfg->fireThreshold;
            } else if (mChargeState.charging || mChargeState.progress > 0.f || mChargeInputSent) {
                mChargeState.clear();
                if (mChargeInputSent) {
                    sendLuaTriggerLocked("input_charging_exit");
                    mChargeInputSent = false;
                }
                mAnimCtx.charging = false;
                mAnimCtx.chargeProgress = 0.f;
            }
        }
    }

    if (allowActions && !mReloading && !mMeleeing && !mBolting && !mHeatState.locked && readyToFire && nowSeconds >= mNextShotTime) {
        const auto mode = mAvailableModes[mFireModeIdx];
        auto const* chargeCfg = mCurrentGun->data.chargeDataFor(mode);
        const bool chargeGated = chargeCfg && gun::ChargeState::valid(*chargeCfg);
        if (mode == pack::FireMode::Auto && mFireHeld) {
            if (!chargeGated || mChargeState.ready) {
                if (chargeGated) mChargeState.fired(*chargeCfg);
                fireOneShotLocked(nowSeconds);
                changed = true;
            }
        } else if (mode == pack::FireMode::Semi && ((mFireHeld && !mSemiLatched) || nowSeconds <= mTapShotUntil)) {

            if (!chargeGated || mChargeState.ready) {
                mSemiLatched = true;
                mTapShotUntil = -1.0;
                if (chargeGated) mChargeState.fired(*chargeCfg);
                fireOneShotLocked(nowSeconds);
                changed = true;
            }
        } else if (mode == pack::FireMode::Burst) {
            if (mBurstRemaining > 0) {
                mBurstRemaining--;
                fireOneShotLocked(nowSeconds);
                if (mBurstRemaining == 0) {
                    mNextShotTime = std::max(mNextShotTime, nowSeconds + mCurrentGun->data.burst.minInterval);
                }
                changed = true;
            } else if (mFireHeld && (!mSemiLatched || mCurrentGun->data.burst.continuousShoot)) {
                mSemiLatched = true;
                const bool mk23 = isStockMk23(*mCurrentGun);
                mBurstRemaining = (mk23 ? 3 : std::max(1, mCurrentGun->data.burst.count)) - 1;
                fireOneShotLocked(nowSeconds);
                if (mBurstRemaining == 0)
                    mNextShotTime = std::max(mNextShotTime, nowSeconds + mCurrentGun->data.burst.minInterval);
                changed = true;
            }
        }
    } else if (allowActions && mFireHeld && !hasRound && !mReloading && !mBolting && !mSemiLatched) {
        mSemiLatched = true;
        mTapShotUntil = -1.0;
        sendLuaTriggerLocked("dry_fire");
        playDisplaySoundLocked("dry_fire", 0.85f);
        changed = true;
    }

    if (mPendingConsumeSlotCount > 0) {
        flushPendingAmmoConsumeLocked(nowSeconds, !mFireHeld);
    }
    if (mPendingConsumeTotal > 0 && (nowSeconds - std::max(mLastShotTime, mLastMagazineWrite)) > 1.2) {

        mPendingConsumeTotal = 0;
        if (invFeed) {
            mAmmo = effectiveInventoryAmmoLocked();
            changed = true;
        }
    }

    if (mCurrentGun->data.heat.has_value()) {
        const auto& h = *mCurrentGun->data.heat;
        mHeatTickAccum += static_cast<double>(dt);
        if (mHeatTickAccum > 0.25) mHeatTickAccum = 0.25;
        const int64_t nowMs = static_cast<int64_t>(nowSeconds * 1000.0);
        const bool activeAutoFire = (allowActions && mFireHeld && !mHeatState.locked && readyToFire &&
                                     (nowSeconds - mLastShotTime) <= (60.0 / std::max(60, mCurrentGun->data.rpm)) + 0.025);
        while (mHeatTickAccum >= 0.05) {
            mHeatTickAccum -= 0.05;
            if (!activeAutoFire && mHeatState.amount > 0.0f) {
                const auto before = mHeatState;
                gun::coolHeat(h, mHeatState, nowMs, mHeatTimestampMs);
                if (mHeatState != before) changed = true;
            }
        }
    }

    if (mWbOpen && mWbNoticeUntil > 0.0 && nowSeconds >= mWbNoticeUntil) {
        mWbNotice.clear();
        mWbNoticeUntil = -1.0;
        changed = true;
    }

    if (mStateMachine && mLuaReady && allowActions) {
        syncAnimCtxLocked(nowSeconds);

        const std::string_view moveTrig = mRefitOpen ? std::string_view("idle") : lua::movementInput(mAnimCtx);
        const bool moveChanged = (moveTrig != mLastMoveState);
        if (moveChanged || mLastMoveTrigTime < 0.0 || (nowSeconds - mLastMoveTrigTime) >= 0.05) {
            mStateMachine->trigger(std::string(moveTrig));
            mLastMoveTrigTime = nowSeconds;
        }
        if (moveChanged) {
            mLastMoveState = std::string(moveTrig);
            changed = true;
        }
        mLatestPose = mStateMachine->update(nowSeconds);
        mLastPoseBones = mLatestPose.size();
    }

    if (mCameraRecoilEnabled && mCameraRecoil.active() && mRecoilSink) {
        const auto javaDelta = mCameraRecoil.update(nowSeconds * 1000.0);
        const auto brDelta = model::bedrockRecoilTurn(javaDelta);
        if (std::fabs(brDelta.pitch) > 1e-4 || std::fabs(brDelta.yaw) > 1e-4) {
            mRecoilSink(static_cast<float>(brDelta.pitch), static_cast<float>(brDelta.yaw));
        }
    }

    updateCameraAnimLocked(nowSeconds, dt);

    if (changed) mRevision++;
}

HudSnapshot GunRuntime::snapshot() const {
    std::lock_guard lock(mMutex);
    HudSnapshot s;
    s.revision = mRevision;
    s.hudVisible = mHudVisible;
    s.holdOnlyHud = mHoldOnlyHud;
    s.holdingGun = mHoldingGun;
    s.boundToNbt = mBoundToNbt;
    s.bridgeActive = mBridgeActive;
    s.refitOpen = mRefitOpen;
    s.aimToggleMode = mAimToggleMode;
    s.stats = mStats;
    s.gunIndex = mSelectedIdx;
    s.gunCount = mSortedGuns.size();
    s.shotsFired = mShotsFired;
    s.creativeConsumeAmmo = mConfig.creativeConsumeAmmo;
    s.survivalAttLock = mConfig.survivalAttLock;
    s.crosshairType = mConfig.crosshairType;
    s.ammoHudX = mConfig.ammoHudX;
    s.ammoHudY = mConfig.ammoHudY;
    s.ammoHudScale = mConfig.ammoHudScale;
    s.ammoHudOpacity = mConfig.ammoHudOpacity;
    s.refitHudX = mConfig.refitHudX;
    s.refitHudY = mConfig.refitHudY;
    s.refitHudScale = mConfig.refitHudScale;
    s.refitHudOpacity = mConfig.refitHudOpacity;
    s.buttonScale = mConfig.buttonScale;
    s.buttonOpacity = mConfig.buttonOpacity;
    s.showButtons = mConfig.showButtons;
    s.autoHideButtons = mConfig.autoHideButtons;
    s.fireDragLook = mConfig.fireDragLook;
    s.fireDragSensitivity = mConfig.fireDragSensitivity;
    s.btnX = mConfig.btnX;
    s.btnY = mConfig.btnY;
    s.btnScale = mConfig.btnScale;
    s.btnOpacity = mConfig.btnOpacity;
    s.btnDrag = mConfig.btnDrag;
    s.btnDrag[0] = mConfig.fireDragLook;
    s.btnDragSens = mConfig.btnDragSens;
    s.btnDragSens[0] = mConfig.fireDragSensitivity;
    s.hudEditMode = mConfig.hudEditMode;
    s.refitBgBlur = mConfig.refitBgBlur;
    s.isCreative = !mBridgeActive || !mGameTypeKnown || mIsCreative;

    const int64_t nowMs = static_cast<int64_t>(((mLastTick >= 0.0) ? mLastTick : monotonicNow()) * 1000.0);
    s.hitMarkerEnable = mConfig.hitMarkerEnable;
    if (mConfig.killAmountEnable) {
        const int64_t timeoutMs = model::killamount::durationMsFromSeconds(mConfig.killAmountDurationSec);
        const auto ks = mKillAmount.sample(nowMs, timeoutMs);
        s.killVisible = ks.visible;
        s.killText = ks.text;
        s.killRgb24 = ks.rgb24;
        s.killAlpha = ks.alpha;
        if (ks.visible && mLastKillPopMs >= 0 && nowMs >= mLastKillPopMs) {
            const float popT = std::clamp(static_cast<float>(nowMs - mLastKillPopMs) / 160.0f, 0.0f, 1.0f);
            s.killPopScale = 1.0f + 0.24f * (1.0f - popT) * (1.0f - popT);
        }
    }
    if (mConfig.hitMarkerEnable) {
        const auto hf = mHitMarker.sample(nowMs, 4.0f);
        s.hitMarkerAlpha = hf.alpha;
        s.hitMarkerOffset = hf.offset;
        s.hitMarkerRed = hf.red;
    }

    s.workbenchOpen = mWbOpen;
    if (mWbOpen) {
        s.workbenchKind = mWbKind;
        if (mWbKind == "ammo") {
            s.workbenchTitle = "Ammo Workbench";
            s.workbenchBatchMax = 16;
        } else if (mWbKind == "attachment") {
            s.workbenchTitle = "Attachment Workbench";
            s.workbenchBatchMax = 8;
        } else {
            s.workbenchTitle = "Gun Smith Table";
            s.workbenchBatchMax = 1;
        }
        s.workbenchBatch = std::clamp(mWbBatch, 1, s.workbenchBatchMax);
        s.workbenchPreviewScale = std::clamp(mWbPreviewScale, 30, 170);
        s.workbenchOnlyCraftable = mWbOnlyCraftable;
        s.workbenchShowInfo = mWbShowInfo;
        s.workbenchNotice = mWbNotice;
        s.workbenchNoticeOk = mWbNoticeOk;
        s.workbenchTabPage = mWbTabPage;

        if (const auto* pi = mRegistry.packInfo("tacz")) {
            s.workbenchPackName = resolveHudLabel(mRegistry, pi->name, "TaCZ Default Pack");
            s.workbenchPackVersion = stripFormattingCodes(pi->version);
            s.workbenchPackDesc = resolveHudLabel(mRegistry, pi->desc, "Default official TaCZ gun pack.");
            s.workbenchPackLicense = stripFormattingCodes(pi->license);
            std::string joined;
            for (size_t a = 0; a < pi->authors.size(); ++a) {
                if (a) joined += ", ";
                joined += stripFormattingCodes(pi->authors[a]);
            }
            s.workbenchPackAuthors = std::move(joined);
            s.workbenchPackDate = stripFormattingCodes(pi->date);
        } else {
            s.workbenchPackName = "TaCZ Default Pack";
            s.workbenchPackVersion = "1.1.8";
            s.workbenchPackDesc = "Timeless & Classics Guns: Zero";
            s.workbenchPackLicense = "CC BY-NC-ND 4.0";
            s.workbenchPackAuthors = "TACZ Dev Team";
            s.workbenchPackDate = "2024-06-01";
        }

        auto mapIngIcon = [](std::string_view raw) -> std::string {
            auto has = [&](std::string_view sub) { return raw.find(sub) != std::string_view::npos; };
            if (has("iron_nugget") || has("nuggets/iron")) return "tacz.ing.iron_nugget";
            if (has("iron")) return "tacz.ing.iron_ingot";
            if (has("gold")) return "tacz.ing.gold_ingot";
            if (has("copper_block")) return "tacz.ing.copper_block";
            if (has("copper")) return "tacz.ing.copper_ingot";
            if (has("netherite")) return "tacz.ing.netherite_ingot";
            if (has("redstone")) return "tacz.ing.redstone";
            if (has("glowstone")) return "tacz.ing.glowstone_dust";
            if (has("gunpowder")) return "tacz.ing.gunpowder";
            if (has("blaze_powder")) return "tacz.ing.blaze_powder";
            if (has("blaze")) return "tacz.ing.blaze_rod";
            if (has("diamond")) return "tacz.ing.diamond";
            if (has("lapis")) return "tacz.ing.lapis";
            if (has("quartz")) return "tacz.ing.quartz";
            if (has("amethyst")) return "tacz.ing.amethyst";
            if (has("leather")) return "tacz.ing.leather";
            if (has("stick") || has("rods/wooden")) return "tacz.ing.stick";
            if (has("glass")) return "tacz.ing.glass";
            if (has("log")) return "tacz.ing.oak_log";
            if (has("plank")) return "tacz.ing.oak_planks";
            if (has("wool")) return "tacz.ing.wool";
            if (has("crying_obsidian") || has("obsidian")) return "tacz.ing.crying_obsidian";
            if (has("shroomlight")) return "tacz.ing.shroomlight";
            if (has("observer")) return "tacz.ing.observer";
            if (has("ender_eye")) return "tacz.ing.ender_eye";
            if (has("end_crystal")) return "tacz.ing.end_crystal";
            if (has("fire_charge")) return "tacz.ing.fire_charge";
            return "tacz.ing.fallback";
        };

        std::vector<const CachedWbRecipe*> filtered;
        buildWorkbenchViewLocked(s.workbenchTabs, filtered);
        const int tabCount = static_cast<int>(s.workbenchTabs.size());
        s.workbenchTabIdx = tabCount > 0 ? std::clamp(mWbTabIdx, 0, tabCount - 1) : 0;
        const int recCount = static_cast<int>(filtered.size());
        s.workbenchRecipeIdx = recCount > 0 ? std::clamp(mWbRecipeIdx, 0, recCount - 1) : 0;
        s.workbenchScroll = recCount > 0 ? std::clamp(mWbScroll, 0, std::max(0, recCount - 1)) : 0;
        s.workbenchRecipes.reserve(filtered.size());
        for (const auto* r : filtered) {
            HudSnapshot::WbRecipeInfo ri;
            ri.recipeId = r->recipeId;
            ri.resultId = r->resultId;
            ri.name = r->name;
            ri.group = r->group;
            if (!r->imageId.empty() && mImageDims.find(r->imageId) != mImageDims.end()) {
                ri.iconImageId = r->imageId;
            }
            ri.count = r->count;
            ri.subtitle = r->subtitle;
            ri.desc = r->desc;
            ri.damage = r->damage;
            ri.rpm = r->rpm;
            ri.mag = r->mag;
            ri.adsSec = r->adsSec;
            ri.speed = r->speed;
            bool allOk = true;
            for (const auto& mat : r->materials) {
                HudSnapshot::WbIngredientInfo ii;
                ii.itemId = mat.displayId;
                ii.iconImageId = mapIngIcon(mat.displayId);
                ii.label = mat.label;
                ii.need = mat.count * s.workbenchBatch;
                ii.have = countInventoryMatLocked(mat);
                ii.enough = s.isCreative || (ii.have >= ii.need);
                if (!ii.enough) allOk = false;
                ri.ingredients.push_back(std::move(ii));
            }
            ri.craftable = s.isCreative || allOk;
            s.workbenchRecipes.push_back(std::move(ri));
        }
    }

    if (!mCurrentGun) return s;

    s.hasGun = true;
    s.gunId = mCurrentGun->id.toString();
    s.gunName = resolveHudLabel(mRegistry, mCurrentGun->index.name, mCurrentGun->id.path);
    s.gunType = mCurrentGun->index.type;
    if (mCurrentGun->data.ammoId) {
        s.ammoId = mCurrentGun->data.ammoId->toString();
        if (const auto* ae = mRegistry.ammo(*mCurrentGun->data.ammoId)) {
            s.ammoName = resolveHudLabel(mRegistry, ae->index.name, mCurrentGun->data.ammoId->path);
        } else {
            s.ammoName = mCurrentGun->data.ammoId->path;
        }
    }
    s.hudImageId = mActiveHudImageId;
    s.hudImageW = mActiveHudImageW;
    s.hudImageH = mActiveHudImageH;

    s.inventoryFeed = isInventoryFeedLocked();
    s.isCreative = !mBridgeActive || !mGameTypeKnown || mIsCreative;
    s.infiniteAmmo = mCurrentGun->data.reload.infinite || (mIsCreative && mInvAmmo.creativeBox);
    s.reserveAmmo = effectiveInventoryAmmoLocked();
    s.ammoPercent = mCurrentDisplay ? mCurrentDisplay->ammoPercent : false;
    if (s.inventoryFeed) {
        s.creativeAmmo = s.infiniteAmmo || !mBridgeActive ||
                         (mGameTypeKnown && mIsCreative && mInvAmmo.totalCount <= 0);
        s.ammo = s.creativeAmmo ? 9999 : s.reserveAmmo;
        s.maxAmmo = 0;
        s.hasBulletInBarrel = false;
        s.closedBolt = false;
    } else {
        s.ammo = mAmmo;
        s.maxAmmo = mMaxAmmo;
        s.hasBulletInBarrel = mBarrel;
        s.closedBolt = mCurrentGun->data.bolt.value_or(pack::Bolt::OpenBolt) != pack::Bolt::OpenBolt;
        s.creativeAmmo = s.isCreative || s.infiniteAmmo;
        const int totalLoaded = model::hud::currentAmmo(mAmmo, mBarrel, mCurrentGun->data.bolt);
        s.lowAmmo = (mMaxAmmo > 0) && model::hud::lowAmmo(totalLoaded, mMaxAmmo);
    }
    s.fireMode = fireModeName(mAvailableModes[mFireModeIdx]);

    s.firing = mFireHeld;
    s.aiming = mAiming;
    s.aimProgress = mAimProgress;
    s.reloading = mReloading;
    s.emptyReload = mReloadEmpty;
    if (mReloading) {
        if (mAnimations.contains("reload_loop") && mMaxAmmo > 0) {
            const float target = static_cast<float>(mMaxAmmo + (s.closedBolt ? 1 : 0));
            const float cur = static_cast<float>(mAmmo + (mBarrel ? 1 : 0));
            s.reloadProgress = std::clamp(cur / std::max(1.0f, target), 0.05f, 0.99f);
        } else if (mReloadEndDur > 0.0f) {
            s.reloadProgress = static_cast<float>(
                std::clamp((mLastTick - mReloadStart) / static_cast<double>(mReloadEndDur), 0.0, 1.0)
            );
        }
    }
    s.inspecting = mInspecting;
    s.meleeing = mMeleeing;
    s.crawling = mCrawling;

    if (mCurrentGun->data.heat && mCurrentGun->data.heat->max > 0.0f) {
        s.hasHeat = true;
        s.overheated = mHeatState.locked;
        s.heatProgress = gun::heatProgress(*mCurrentGun->data.heat, mHeatState.amount);
    }
    s.moveState = mLastMoveState;
    s.hideCrosshair = mAnimCtx.hideCrossHair || ((mEffStats.isScope || mEffStats.isSight) && mAimProgress > 0.55f);
    s.recoilKick = mRecoilKick;
    s.damage = mEffStats.damage;
    s.speed = mEffStats.speed;
    s.rpm = mEffStats.rpm;
    s.pierce = mEffStats.pierce;
    s.baseDamage = mCurrentGun->data.bullet.damage;
    s.baseRpm = std::max(30, mCurrentGun->data.rpm);
    s.baseMaxAmmo = std::max(1, mCurrentGun->data.ammoAmount);
    s.adsSeconds = mEffStats.adsSeconds;
    s.baseAdsSeconds = std::max(0.04f, mCurrentGun->data.aimTime);
    s.recoilPitchMul = mEffStats.recoilPitchMul;
    s.recoilYawMul = mEffStats.recoilYawMul;
    s.flashScaleMul = mEffStats.muzzleFlashScale;
    s.silenced = mEffStats.silenced;
    s.hasScope = mEffStats.isScope;
    s.hasSight = mEffStats.isSight;
    s.scopeIsMagnified = mEffStats.isScope || (mActiveRenderAtts[0].has_value() && mEffStats.zoom >= 1.8f);
    s.activeZoom = mEffStats.zoom;
    s.zoomIndex = mScopeZoomIndex;
    s.zoomCount = mEffStats.zoomCount;
    s.refitSlot = mRefitDesiredSlot;

    static constexpr std::array<const char*, 6> kSlotBadges = {"SCP", "MUZ", "STK", "GRP", "LSR", "MAG"};
    int instCount = 0;
    for (size_t i = 0; i < 6; ++i) {
        auto& info = s.refitSlots[i];
        info.key = std::string(gun::AttachmentTypes[i].serialized);
        info.badge = kSlotBadges[i];
        info.compatCount = static_cast<int>(mCompatAtts[i].size());
        info.allowed = (info.compatCount > 0);
        if (!mActiveInstalled[i].empty()) {
            info.installed = true;
            info.builtin = false;
            info.attId = mActiveInstalled[i];
            instCount++;
            for (size_t k = 0; k < mCompatAtts[i].size(); ++k) {
                if (mCompatAtts[i][k].toString() == mActiveInstalled[i]) {
                    info.selectedIdx = static_cast<int>(k) + 1;
                    break;
                }
            }
            if (auto rid = pack::ResourceId::parse(info.attId)) {
                if (const auto* ae = mRegistry.attachment(*rid)) {
                    info.attName = resolveHudLabel(mRegistry, ae->index.name, rid->path);
                } else {
                    info.attName = rid->path;
                }
                const std::string key = "tacz.att." + rid->toString();
                if (mImageDims.find(key) != mImageDims.end()) {
                    info.iconImageId = key;
                }
            }
        } else if (mActiveRenderAtts[i]) {
            info.installed = true;
            info.builtin = true;
            info.attId = mActiveRenderAtts[i]->toString();
            if (const auto* ae = mRegistry.attachment(*mActiveRenderAtts[i])) {
                info.attName = resolveHudLabel(mRegistry, ae->index.name, mActiveRenderAtts[i]->path) + " (OEM)";
            } else {
                info.attName = mActiveRenderAtts[i]->path;
            }
            const std::string key = "tacz.att." + mActiveRenderAtts[i]->toString();
            if (mImageDims.find(key) != mImageDims.end()) {
                info.iconImageId = key;
            }
        }
    }
    s.installedAttachmentCount = instCount;
    s.refitPage = mRefitPage;
    s.refitShowStats = mRefitShowStats;
    s.diagram = mDiagramStats;
    s.creativeConsumeAmmo = mConfig.creativeConsumeAmmo;
    s.survivalAttLock = mConfig.survivalAttLock;
    s.crosshairType = mConfig.crosshairType;
    s.refitNotice = mRefitNotice;
    s.ammoHudX = mConfig.ammoHudX;
    s.ammoHudY = mConfig.ammoHudY;
    s.ammoHudScale = mConfig.ammoHudScale;
    s.ammoHudOpacity = mConfig.ammoHudOpacity;
    s.refitHudX = mConfig.refitHudX;
    s.refitHudY = mConfig.refitHudY;
    s.refitHudScale = mConfig.refitHudScale;
    s.refitHudOpacity = mConfig.refitHudOpacity;
    s.hudEditMode = mConfig.hudEditMode;
    const bool enforceSurvival = mBridgeActive && mGameTypeKnown && !mIsCreative && mConfig.survivalAttLock;
    if (mRefitOpen && mRefitDesiredSlot >= 0 && mRefitDesiredSlot < 6) {
        const size_t slotIdx = static_cast<size_t>(mRefitDesiredSlot);
        const auto& list = mCompatAtts[slotIdx];
        s.refitPage = std::max(0, mRefitPage);
        s.refitEntries.reserve(list.size());
        for (const auto& cid : list) {
            HudSnapshot::RefitEntryInfo e;
            e.attId = cid.toString();
            if (const auto* ae = mRegistry.attachment(cid)) {
                e.attName = resolveHudLabel(mRegistry, ae->index.name, cid.path);
            } else {
                e.attName = cid.path;
            }
            const std::string key = "tacz.att." + e.attId;
            if (mImageDims.find(key) != mImageDims.end()) {
                e.iconImageId = key;
            }
            e.installed = (!mActiveInstalled[slotIdx].empty() && mActiveInstalled[slotIdx] == e.attId);
            e.builtin = (mActiveInstalled[slotIdx].empty() && mActiveRenderAtts[slotIdx] &&
                         mActiveRenderAtts[slotIdx]->toString() == e.attId);
            auto oit = mOwnedAttachments.find(e.attId);
            e.ownedCount = (oit != mOwnedAttachments.end()) ? oit->second : 0;
            e.owned = !enforceSurvival || e.installed || e.builtin || (e.ownedCount > 0);
            e.locked = enforceSurvival && !e.owned;
            s.refitEntries.push_back(std::move(e));
        }

        if (enforceSurvival) {
            std::stable_sort(s.refitEntries.begin(), s.refitEntries.end(),
                [](const HudSnapshot::RefitEntryInfo& a, const HudSnapshot::RefitEntryInfo& b) {
                    const int ra = a.installed ? 0 : (a.builtin ? 1 : (!a.locked ? 2 : 3));
                    const int rb = b.installed ? 0 : (b.builtin ? 1 : (!b.locked ? 2 : 3));
                    return ra < rb;
                });
        }
    }

    for (const auto& t : mCurrentGun->data.allowAttachmentTypes) {
        if (t && !t->empty()) s.allowedAttachments.push_back(*t);
    }

    s.lastTrigger = mLastTrigger;
    s.lastSound = mLastSound;
    s.activePoseBones = mLastPoseBones;
    s.luaReady = mLuaReady;
    s.currentWorldFov = mLastRenderedFov;
    return s;
}

RenderFrame3D GunRuntime::renderSnapshot3D(double nowSeconds) const {
    std::lock_guard lock(mMutex);
    RenderFrame3D f;
    f.workbenchOpen = mWbOpen;
    f.worldFov = mLastRenderedFov;
    f.cameraPosition = {mTickPosX, mTickPosY, mTickPosZ};
    f.cameraPitch = mShotPitch;
    f.cameraYaw = mShotYaw;
    f.bgBlurEnabled = mConfig.refitBgBlur;
    if (!mCurrentGun || !mCurrentModel) return f;
    if (mBridgeActive && !mHoldingGun) return f;
    if (mWbOpen) return f;

    if (!mFirstPerson) {
        if (!mHoldingGun || !mThirdPersonViewValid || mThirdPersonGunId != mCurrentGun->id.toString()) return f;
        if (mThirdPersonViewTime < 0.0 || nowSeconds - mThirdPersonViewTime > 0.25) return f;
        f.visible = true;
        f.thirdPerson = true;
        f.thirdPersonHand = mThirdPersonHand;
        f.thirdPersonProjection = mThirdPersonProjection;
        f.gunSessionEpoch = mGunSessionEpoch;
        f.nowMs = static_cast<int64_t>(nowSeconds * 1000.0);
        f.asset = mCurrentModel;
        f.ammo = mAmmo;
        f.bulletInBarrel = mBarrel;
        f.gunState = mActiveGunState;
        f.attachments = mActiveAttModels;
        f.muzzleFlashScaleMul = mEffStats.muzzleFlashScale;
        f.muzzleFlashOffset = mEffStats.muzzleFlashOffset;
        const double flashAgeMs = (nowSeconds - mMuzzleShotTime) * 1000.0;
        if (flashAgeMs >= 0.0 && flashAgeMs <= 55.0) {
            f.showMuzzleFlash = true;
            f.muzzleAgeMs = static_cast<float>(flashAgeMs);
            f.muzzleRotationDeg = mMuzzleRotationDeg;
        }
        return f;
    }

    f.visible = true;
    f.gunSessionEpoch = mGunSessionEpoch;
    f.nowMs = static_cast<int64_t>(nowSeconds * 1000.0);
    f.asset = mCurrentModel;
    f.pose = mLatestPose;
    f.ammo = mAmmo;
    f.bulletInBarrel = mBarrel;
    f.aimProgress = mAimProgress;
    f.recoilKick = mRecoilKick;
    f.idleTime = (mStartTime >= 0.0) ? static_cast<float>(nowSeconds - mStartTime) : 0.0f;
    if (mMeleeing && !mMeleeHasLuaClip && mMeleeDuration > 0.01) {
        const float mp = static_cast<float>((nowSeconds - mMeleeStart) / mMeleeDuration);
        if (mp >= 0.0f && mp <= 1.0f) {
            f.meleeProgress = mp;
        }
    }
    f.reloading = mReloading;
    f.crawling = mCrawling;
    f.refitOpen = mRefitOpen;
    f.refitSnapshot = mRefitView.advance(f.nowMs);
    if (mRefitOpen && f.refitSnapshot.opening >= 1.0f && f.refitSnapshot.transition >= 1.0f &&
        f.refitSnapshot.to != mRefitDesiredSlot) {
        mRefitView.changeView(mRefitDesiredSlot);
        f.refitSnapshot = mRefitView.snapshot();
    }

    f.worldCameraAnimActive = (!mWorldCameraBonesHooked && mWorldCameraAnimAvailable && mCameraRecoilEnabled);

    f.gunState = mActiveGunState;
    f.attachments = mActiveAttModels;
    f.activeZoom = mEffStats.zoom;
    f.activeZoomModelFov = mEffStats.zoomModelFov;
    f.scopeViewIndex = mEffStats.scopeViewIndex;
    f.idleScopeHeightAdjust = mEffStats.idleScopeHeightAdjust;
    f.muzzleFlashScaleMul = mEffStats.muzzleFlashScale;
    f.muzzleFlashOffset = mEffStats.muzzleFlashOffset;
    if (mActiveAttModels[0] && mCurrentModel->attachLocatorBones[0] >= 0) {
        const auto& scopeAtt = *mActiveAttModels[0];
        if (model::scope::scopeViewBone(scopeAtt.geo, scopeAtt.views, mScopeZoomIndex) >= 0) {
            f.scopeAimView = model::scope::aimInverse(
                mCurrentModel->geo, scopeAtt.geo, scopeAtt.mountOffset, scopeAtt.views, mScopeZoomIndex
            );
            f.hasScopeAim = true;
        }
    }

    f.viewTurn = mLatestViewTurn;
    if (!mPendingShells.empty()) {
        f.newShells.swap(mPendingShells);
    }
    if (!mPendingTracers.empty()) {
        f.newTracers.swap(mPendingTracers);
    }

    const double flashAgeMs = (nowSeconds - mMuzzleShotTime) * 1000.0;
    if (flashAgeMs >= 0.0 && flashAgeMs <= 55.0) {
        f.showMuzzleFlash = true;
        f.muzzleAgeMs = static_cast<float>(flashAgeMs);
        f.muzzleRotationDeg = mMuzzleRotationDeg;
    }
    return f;
}

float GunRuntime::computeWorldFov(float nativeFov, bool variableFov, double nowSeconds) {
    std::lock_guard lock(mMutex);
    if (!variableFov || !mAdsFovZoomEnabled) return nativeFov;
    const bool gunActive = (mCurrentGun != nullptr) && (!mHoldOnlyHud || !mBridgeActive || mHoldingGun);
    const double dt = (mLastFovTime >= 0.0)
        ? std::clamp(nowSeconds - mLastFovTime, 0.0, 0.1)
        : 0.0;
    mLastFovTime = nowSeconds;

    if (!gunActive) {
        const float out = mWorldAimFov.update(nativeFov, 1.0f, 0.0f, false, std::nullopt, dt);
        mLastBaseFov = mWorldAimFov.base();
        mLastRenderedFov = out;
        return out;
    }

    const float zoom = std::clamp(mEffStats.zoom, 1.0f, 16.0f);
    const auto curve = (mCurrentDisplay && mCurrentDisplay->ads.fov)
        ? mCurrentDisplay->ads.fov->world
        : std::nullopt;
    const float out = mWorldAimFov.update(nativeFov, zoom, mRefitOpen ? 0.0f : mAimProgress, mAiming && !mRefitOpen, curve, dt);
    mLastBaseFov = mWorldAimFov.base();
    mLastRenderedFov = std::clamp(out, 6.0f, 140.0f);
    return mLastRenderedFov;
}

float GunRuntime::aimSensitivityScale() const {
    std::lock_guard lock(mMutex);
    if (!mAdsLowSensEnabled || mAimProgress <= 0.01f) return 1.0f;
    if (mLastBaseFov <= 1.0f) return 1.0f;
    const float fovRatio = std::clamp(mLastRenderedFov / mLastBaseFov, 0.12f, 1.0f);
    const float mult = std::clamp(mConfig.zoomSensitivityMult, 0.10f, 1.50f);
    const float target = std::clamp(fovRatio * (mult * 2.0f), 0.08f, 1.25f);
    return 1.0f + (target - 1.0f) * std::clamp(mAimProgress, 0.0f, 1.0f);
}

void GunRuntime::uploadBuiltinUiImages() {
    std::lock_guard lock(mMutex);
    if (mBuiltinUiUploaded || !mImageSink) return;

    auto findBuiltinPng = [](std::string_view suffix) -> const pack::builtin::Image* {
        for (const auto& img : pack::builtin::images) {
            const std::string_view p(img.path);
            if (p.size() >= suffix.size() && p.substr(p.size() - suffix.size()) == suffix) {
                return &img;
            }
        }
        return nullptr;
    };

    auto uploadSubRectScaled = [&](const std::string& id, const stbi_uc* src, int sw, int sh,
                                   int rx, int ry, int rw, int rh, int scale) {
        if (!src || rw <= 0 || rh <= 0 || rx < 0 || ry < 0 || rx + rw > sw || ry + rh > sh) return;
        scale = std::max(1, scale);
        const int dw = rw * scale;
        const int dh = rh * scale;
        DecodedImage out;
        out.id = id;
        out.width = dw;
        out.height = dh;
        out.rgba.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4u);
        for (int y = 0; y < dh; ++y) {
            const int sy = ry + (y / scale);
            for (int x = 0; x < dw; ++x) {
                const int sx = rx + (x / scale);
                const size_t si = (static_cast<size_t>(sy) * static_cast<size_t>(sw) + static_cast<size_t>(sx)) * 4u;
                const size_t di = (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 4u;
                const uint32_t a = src[si + 3u];
                if (a == 255u) {
                    out.rgba[di + 0u] = src[si + 0u];
                    out.rgba[di + 1u] = src[si + 1u];
                    out.rgba[di + 2u] = src[si + 2u];
                    out.rgba[di + 3u] = 255u;
                } else if (a == 0u) {
                    out.rgba[di + 0u] = 0u;
                    out.rgba[di + 1u] = 0u;
                    out.rgba[di + 2u] = 0u;
                    out.rgba[di + 3u] = 0u;
                } else {
                    out.rgba[di + 0u] = static_cast<uint8_t>((static_cast<uint32_t>(src[si + 0u]) * a + 127u) / 255u);
                    out.rgba[di + 1u] = static_cast<uint8_t>((static_cast<uint32_t>(src[si + 1u]) * a + 127u) / 255u);
                    out.rgba[di + 2u] = static_cast<uint8_t>((static_cast<uint32_t>(src[si + 2u]) * a + 127u) / 255u);
                    out.rgba[di + 3u] = static_cast<uint8_t>(a);
                }
            }
        }
        mImageSink(out);
        mImageDims[id] = {dw, dh};
    };

    auto uploadSubRect = [&](const std::string& id, const stbi_uc* src, int sw, int sh,
                             int rx, int ry, int rw, int rh, bool nearestUpscale = false) {
        uploadSubRectScaled(id, src, sw, sh, rx, ry, rw, rh, nearestUpscale ? 4 : 1);
    };

    auto loadAndRun = [&](std::string_view suffix, auto&& fn) {
        const auto* img = findBuiltinPng(suffix);
        if (!img || !img->data || img->size == 0) return;
        int w = 0, h = 0, ch = 0;
        stbi_uc* px = stbi_load_from_memory(img->data, static_cast<int>(img->size), &w, &h, &ch, 4);
        if (!px || w <= 0 || h <= 0) {
            if (px) stbi_image_free(px);
            return;
        }
        fn(px, w, h);
        stbi_image_free(px);
    };

    loadAndRun("textures/gui/refit_slot.png", [&](const stbi_uc* px, int w, int h) {
        uploadSubRect("tacz.ui.refit_slot_full", px, w, h, 0, 0, w, h, true);
        if (w >= 4 && h >= 4) {
            uploadSubRect("tacz.ui.refit_slot_inner", px, w, h, 1, 1, w - 2, h - 2, true);
        }
    });
    loadAndRun("textures/gui/refit_slot_icons.png", [&](const stbi_uc* px, int w, int h) {

        const int cellW = w / model::refit::IconCells;
        if (cellW > 0) {
            for (int c = 0; c < model::refit::IconCells; ++c) {
                uploadSubRect("tacz.ui.slot_icon." + std::to_string(c), px, w, h, c * cellW, 0, cellW, h, false);
            }
        }
    });
    loadAndRun("textures/gui/refit_unload.png", [&](const stbi_uc* px, int w, int h) {

        const int half = w / 2;
        if (half > 0) {
            uploadSubRect("tacz.ui.refit_unload_hover", px, w, h, 0, 0, half, h, false);
            uploadSubRect("tacz.ui.refit_unload", px, w, h, half, 0, half, h, false);
        }
    });
    loadAndRun("textures/gui/refit_turn_page.png", [&](const stbi_uc* px, int w, int h) {

        const int half = h / 2;
        if (half > 0) {
            uploadSubRect("tacz.ui.refit_page_up", px, w, h, 0, 0, w, half, false);
            uploadSubRect("tacz.ui.refit_page_down", px, w, h, 0, half, w, half, false);
        }
    });

    loadAndRun("textures/hud/fire_mode_auto.png", [&](const stbi_uc* px, int w, int h) {
        uploadSubRect("tacz.ui.mode.auto", px, w, h, 0, 0, w, h, false);
    });
    loadAndRun("textures/hud/fire_mode_burst.png", [&](const stbi_uc* px, int w, int h) {
        uploadSubRect("tacz.ui.mode.burst", px, w, h, 0, 0, w, h, false);
    });
    loadAndRun("textures/hud/fire_mode_semi.png", [&](const stbi_uc* px, int w, int h) {
        uploadSubRect("tacz.ui.mode.semi", px, w, h, 0, 0, w, h, false);
    });
    loadAndRun("textures/hud/heat_base.png", [&](const stbi_uc* px, int w, int h) {
        uploadSubRect("tacz.ui.heat_base", px, w, h, 0, 0, w, h, false);
    });

    loadAndRun("textures/gui/gun_smith_table_side.png", [&](const stbi_uc* px, int w, int h) {
        uploadSubRectScaled("tacz.ui.wb_side", px, w, h, 0, 0, 134, 187, 3);
    });
    loadAndRun("textures/gui/gun_smith_table.png", [&](const stbi_uc* px, int w, int h) {

        uploadSubRectScaled("tacz.ui.wb_main", px, w, h, 0, 0, 208, 160, 3);

        uploadSubRectScaled("tacz.ui.wb_arr_l", px, w, h, 0, 162, 18, 20, 3);
        uploadSubRectScaled("tacz.ui.wb_arr_l_on", px, w, h, 0, 182, 18, 20, 3);
        uploadSubRectScaled("tacz.ui.wb_arr_r", px, w, h, 20, 162, 18, 20, 3);
        uploadSubRectScaled("tacz.ui.wb_arr_r_on", px, w, h, 20, 182, 18, 20, 3);

        uploadSubRectScaled("tacz.ui.wb_up", px, w, h, 40, 166, 96, 6, 3);
        uploadSubRectScaled("tacz.ui.wb_up_on", px, w, h, 40, 172, 96, 6, 3);
        uploadSubRectScaled("tacz.ui.wb_dn", px, w, h, 40, 186, 96, 6, 3);
        uploadSubRectScaled("tacz.ui.wb_dn_on", px, w, h, 40, 192, 96, 6, 3);

        uploadSubRectScaled("tacz.ui.wb_craft", px, w, h, 138, 164, 48, 18, 3);
        uploadSubRectScaled("tacz.ui.wb_craft_on", px, w, h, 138, 182, 48, 18, 3);

        uploadSubRectScaled("tacz.ui.wb_zoom_plus", px, w, h, 188, 173, 10, 10, 3);
        uploadSubRectScaled("tacz.ui.wb_zoom_plus_on", px, w, h, 188, 183, 10, 10, 3);
        uploadSubRectScaled("tacz.ui.wb_zoom_minus", px, w, h, 200, 173, 10, 10, 3);
        uploadSubRectScaled("tacz.ui.wb_zoom_minus_on", px, w, h, 200, 183, 10, 10, 3);
        uploadSubRectScaled("tacz.ui.wb_zoom_reset", px, w, h, 212, 173, 10, 10, 3);
        uploadSubRectScaled("tacz.ui.wb_zoom_reset_on", px, w, h, 212, 183, 10, 10, 3);

        uploadSubRectScaled("tacz.ui.wb_tab_sel", px, w, h, 0, 204, 24, 25, 3);
        uploadSubRectScaled("tacz.ui.wb_tab_sel_on", px, w, h, 0, 229, 24, 25, 3);
        uploadSubRectScaled("tacz.ui.wb_tab", px, w, h, 26, 204, 24, 25, 3);
        uploadSubRectScaled("tacz.ui.wb_tab_on", px, w, h, 26, 229, 24, 25, 3);

        uploadSubRectScaled("tacz.ui.wb_row", px, w, h, 53, 212, 94, 16, 3);
        uploadSubRectScaled("tacz.ui.wb_row_sel", px, w, h, 52, 229, 96, 18, 3);

        uploadSubRectScaled("tacz.ui.wb_info", px, w, h, 149, 211, 18, 18, 3);
        uploadSubRectScaled("tacz.ui.wb_info_on", px, w, h, 149, 229, 18, 18, 3);
    });

    loadAndRun("textures/crosshair/hit/hit_marker.png", [&](const stbi_uc* px, int w, int h) {
        uploadSubRect("tacz.ui.hit_marker", px, w, h, 0, 0, w, h, false);

        DecodedImage red;
        red.id = "tacz.ui.hit_marker_red";
        red.width = w;
        red.height = h;
        red.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        for (int i = 0; i < w * h; ++i) {
            const size_t o = static_cast<size_t>(i) * 4u;
            const uint32_t a = px[o + 3u];
            red.rgba[o + 0u] = static_cast<uint8_t>((255u * a + 127u) / 255u);
            red.rgba[o + 1u] = static_cast<uint8_t>((56u * a + 127u) / 255u);
            red.rgba[o + 2u] = static_cast<uint8_t>((56u * a + 127u) / 255u);
            red.rgba[o + 3u] = static_cast<uint8_t>(a);
        }
        mImageSink(red);
        mImageDims[red.id] = {w, h};
    });
    for (const auto xhName : model::hud::Crosshairs) {
        if (xhName == "empty") continue;
        const std::string suffix = "textures/crosshair/normal/" + std::string(xhName) + ".png";
        loadAndRun(suffix, [&](const stbi_uc* px, int w, int h) {
            uploadSubRect("tacz.xh." + std::string(xhName), px, w, h, 0, 0, w, h, false);
        });
    }

    for (const auto& ing : pack::builtin::ingredientIcons) {
        if (!ing.data || ing.size == 0) continue;
        int w = 0, h = 0, ch = 0;
        stbi_uc* px = stbi_load_from_memory(ing.data, static_cast<int>(ing.size), &w, &h, &ch, 4);
        if (px && w > 0 && h > 0) {
            uploadSubRectScaled(std::string("tacz.ing.") + ing.path, px, w, h, 0, 0, w, h, 4);
        }
        if (px) stbi_image_free(px);
    }

    for (const auto& btn : pack::builtin::buttonIcons) {
        if (!btn.data || btn.size == 0) continue;
        int w = 0, h = 0, ch = 0;
        stbi_uc* px = stbi_load_from_memory(btn.data, static_cast<int>(btn.size), &w, &h, &ch, 4);
        if (px && w > 0 && h > 0) {
            const int tw = (w > 128) ? 128 : w;
            const int th = (h > 128) ? 128 : h;
            DecodedImage out;
            out.id = std::string("tacz.btn.") + btn.path;
            out.width = tw;
            out.height = th;
            out.rgba.resize(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u);
            for (int y = 0; y < th; ++y) {
                const int sy = (y * h) / th;
                for (int x = 0; x < tw; ++x) {
                    const int sx = (x * w) / tw;
                    const size_t si = (static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx)) * 4u;
                    const size_t di = (static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(x)) * 4u;
                    const uint32_t a = px[si + 3u];
                    out.rgba[di + 0u] = static_cast<uint8_t>((static_cast<uint32_t>(px[si + 0u]) * a + 127u) / 255u);
                    out.rgba[di + 1u] = static_cast<uint8_t>((static_cast<uint32_t>(px[si + 1u]) * a + 127u) / 255u);
                    out.rgba[di + 2u] = static_cast<uint8_t>((static_cast<uint32_t>(px[si + 2u]) * a + 127u) / 255u);
                    out.rgba[di + 3u] = static_cast<uint8_t>(a);
                }
            }
            mImageSink(out);
            mImageDims[out.id] = {tw, th};
        }
        if (px) stbi_image_free(px);
    }

    if (mFontSink && pack::builtin::mojanglesFontSize > 16u) {
        mFontSink("tacz.mojangles", pack::builtin::mojanglesFontData, pack::builtin::mojanglesFontSize);
    }

    mBuiltinUiUploaded = true;
    logInfo("[ui] Uploaded 4x crisp upstream Refit, Workbench, 28 Ingredient, 16 Touch Button sprites + Mojangles font");
}

std::string GunRuntime::ensureAttachmentIconImageLocked(const pack::ResourceId& attId) {
    const std::string key = "tacz.att." + attId.toString();
    if (mImageDims.find(key) != mImageDims.end()) return key;
    if (!mImageSink) return {};

    const auto* entry = mRegistry.attachment(attId);
    const auto* disp = (entry && entry->index.display) ? mRegistry.attachmentDisplay(*entry->index.display) : nullptr;
    if (!disp || !disp->slot) return {};

    const std::string relPath = pack::assetPath(*disp->slot, "textures", ".png");
    auto bytes = mRegistry.readFile(relPath);
    if (!bytes || bytes->empty()) return {};

    int w = 0, h = 0, ch = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        reinterpret_cast<const stbi_uc*>(bytes->data()),
        static_cast<int>(bytes->size()),
        &w, &h, &ch, 4
    );
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return {};
    }

    const size_t totalBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    DecodedImage decoded;
    decoded.id = key;
    decoded.width = w;
    decoded.height = h;
    decoded.rgba.resize(totalBytes);
    for (size_t i = 0; i < totalBytes; i += 4u) {
        const uint32_t a = pixels[i + 3u];
        if (a == 255u) {
            decoded.rgba[i + 0u] = pixels[i + 0u];
            decoded.rgba[i + 1u] = pixels[i + 1u];
            decoded.rgba[i + 2u] = pixels[i + 2u];
            decoded.rgba[i + 3u] = 255u;
        } else if (a == 0u) {
            decoded.rgba[i + 0u] = 0u;
            decoded.rgba[i + 1u] = 0u;
            decoded.rgba[i + 2u] = 0u;
            decoded.rgba[i + 3u] = 0u;
        } else {
            decoded.rgba[i + 0u] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 0u]) * a + 127u) / 255u);
            decoded.rgba[i + 1u] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 1u]) * a + 127u) / 255u);
            decoded.rgba[i + 2u] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[i + 2u]) * a + 127u) / 255u);
            decoded.rgba[i + 3u] = static_cast<uint8_t>(a);
        }
    }
    stbi_image_free(pixels);
    mImageSink(decoded);
    mImageDims[key] = {w, h};
    return key;
}

void GunRuntime::ensureRefitIconsUploadedLocked() {
    if (!mImageSink) return;

    for (size_t i = 0; i < 6; ++i) {
        if (!mActiveInstalled[i].empty()) {
            if (auto rid = pack::ResourceId::parse(mActiveInstalled[i])) {
                ensureAttachmentIconImageLocked(*rid);
            }
        } else if (mActiveRenderAtts[i]) {
            ensureAttachmentIconImageLocked(*mActiveRenderAtts[i]);
        }
    }

    if (mRefitDesiredSlot >= 0 && mRefitDesiredSlot < 6) {
        const auto& list = mCompatAtts[static_cast<size_t>(mRefitDesiredSlot)];
        for (const auto& cid : list) {
            ensureAttachmentIconImageLocked(cid);
        }
    }
}

std::vector<std::string> GunRuntime::ammoIds() const {
    std::lock_guard lock(mMutex);
    const auto& am = mRegistry.ammos();
    std::vector<std::string> out;
    out.reserve(am.size());
    for (const auto& [id, _] : am) {
        out.push_back(id.toString());
    }
    return out;
}

ThirdPersonPoseState GunRuntime::thirdPersonPoseState() const {
    std::lock_guard lock(mMutex);
    ThirdPersonPoseState st;
    if (!mCurrentGun) return st;
    if (!mHoldingGun || mFirstPerson) return st;
    st.holdingGun = true;
    st.gunId = mCurrentGun->id.toString();
    std::string anim = mCurrentDisplay ? mCurrentDisplay->thirdPersonAnimation : "default";
    if (anim.empty() || anim == "empty") anim = "default";
    st.animName = std::move(anim);
    st.aimProgress = mRefitOpen ? 0.0f : mAimProgress;
    st.sprinting = mSprinting && !mAiming && !mReloading;
    st.reloading = mReloading;
    if (mReloading && mReloadEndDur > 0.0f) {
        st.reloadProgress = static_cast<float>(
            std::clamp((mLastTick - mReloadStart) / static_cast<double>(mReloadEndDur), 0.0, 1.0)
        );
    }
    if (mMeleeing && mMeleeDuration > 0.) {
        const double t = std::clamp((mLastTick - mMeleeStart) / mMeleeDuration, 0., 1.);
        st.melee = static_cast<float>(std::sin(3.14159265 * t));
    }
    const float age = static_cast<float>(mLastTick - mMuzzleShotTime);
    const float kick = age < 0.f ? 0.f : std::clamp(1.f - age / 0.17f, 0.f, 1.f);
    st.recoilKick = kick * kick * (1.f - 0.45f * st.aimProgress);
    st.idleTime = (mStartTime >= 0.0 && mLastTick >= mStartTime)
        ? static_cast<float>(mLastTick - mStartTime) : 0.0f;
    return st;
}

std::string GunRuntime::thirdPersonAnimForGun(const std::string& gunIdStr) const {
    std::lock_guard lock(mMutex);
    auto rid = pack::ResourceId::parse(gunIdStr);
    if (!rid) return "default";
    const auto* ge = mRegistry.gun(*rid);
    const auto* gd = (ge && ge->index.display) ? mRegistry.gunDisplay(*ge->index.display) : mRegistry.gunDisplay(*rid);
    if (gd && !gd->thirdPersonAnimation.empty() && gd->thirdPersonAnimation != "empty") {
        return gd->thirdPersonAnimation;
    }
    return "default";
}

namespace {

std::string titleCaseSlug(std::string_view raw) {
    const auto colon = raw.rfind(':');
    if (colon != std::string_view::npos) raw = raw.substr(colon + 1);
    const auto slash = raw.rfind('/');
    if (slash != std::string_view::npos) raw = raw.substr(slash + 1);
    std::string out;
    out.reserve(raw.size());
    bool cap = true;
    for (char c : raw) {
        if (c == '_' || c == '-') {
            out.push_back(' ');
            cap = true;
        } else {
            out.push_back(cap && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
            cap = false;
        }
    }
    return out;
}

std::vector<std::string> expandRecipeTag(std::string_view id, bool isTag) {
    std::string s(id);
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (!isTag) {
        if (s.find(':') == std::string::npos) s = "minecraft:" + s;
        if (s == "minecraft:blaze_rod") return {"minecraft:blaze_rod"};
        return {s};
    }
    if (s == "forge:ingots/iron" || s == "c:iron_ingots") return {"minecraft:iron_ingot"};
    if (s == "forge:ingots/gold" || s == "c:gold_ingots") return {"minecraft:gold_ingot"};
    if (s == "forge:ingots/copper" || s == "c:copper_ingots") return {"minecraft:copper_ingot"};
    if (s == "forge:ingots/netherite" || s == "c:netherite_ingots") return {"minecraft:netherite_ingot"};
    if (s == "forge:nuggets/iron") return {"minecraft:iron_nugget"};
    if (s == "forge:nuggets/gold") return {"minecraft:gold_nugget"};
    if (s == "forge:storage_blocks/iron") return {"minecraft:iron_block"};
    if (s == "forge:storage_blocks/gold") return {"minecraft:gold_block"};
    if (s == "forge:storage_blocks/copper") return {"minecraft:copper_block"};
    if (s == "forge:storage_blocks/diamond") return {"minecraft:diamond_block"};
    if (s == "forge:storage_blocks/redstone") return {"minecraft:redstone_block"};
    if (s == "forge:storage_blocks/coal") return {"minecraft:coal_block"};
    if (s == "forge:gems/diamond") return {"minecraft:diamond"};
    if (s == "forge:gems/emerald") return {"minecraft:emerald"};
    if (s == "forge:gems/lapis") return {"minecraft:lapis_lazuli"};
    if (s == "forge:gems/quartz") return {"minecraft:quartz"};
    if (s == "forge:gems/amethyst") return {"minecraft:amethyst_shard"};
    if (s == "forge:dusts/redstone") return {"minecraft:redstone"};
    if (s == "forge:dusts/glowstone") return {"minecraft:glowstone_dust"};
    if (s == "forge:gunpowder") return {"minecraft:gunpowder"};
    if (s == "forge:leather") return {"minecraft:leather"};
    if (s == "forge:string") return {"minecraft:string"};
    if (s == "forge:slimeballs") return {"minecraft:slime_ball"};
    if (s == "forge:obsidian") return {"minecraft:obsidian"};
    if (s == "forge:glass" || s == "forge:glass/colorless") return {"minecraft:glass", "minecraft:tinted_glass"};
    if (s == "forge:glass_panes" || s == "forge:glass_panes/colorless") return {"minecraft:glass_pane"};
    if (s == "forge:rods/wooden") return {"minecraft:stick"};
    if (s == "forge:rods/blaze") return {"minecraft:blaze_rod"};
    if (s == "forge:feathers") return {"minecraft:feather"};
    if (s == "forge:ender_pearls") return {"minecraft:ender_pearl"};
    if (s == "forge:dyes/green") return {"minecraft:green_dye"};
    if (s == "forge:dyes/red") return {"minecraft:red_dye"};
    if (s == "forge:dyes/black") return {"minecraft:black_dye"};
    if (s == "forge:dyes/white") return {"minecraft:white_dye"};
    if (s == "minecraft:coals") return {"minecraft:coal", "minecraft:charcoal"};
    if (s == "minecraft:planks") {
        return {"minecraft:planks", "minecraft:oak_planks", "minecraft:spruce_planks", "minecraft:birch_planks",
                "minecraft:jungle_planks", "minecraft:acacia_planks", "minecraft:dark_oak_planks",
                "minecraft:mangrove_planks", "minecraft:cherry_planks", "minecraft:bamboo_planks"};
    }
    if (s == "minecraft:logs" || s == "minecraft:logs_that_burn") {
        return {"minecraft:log", "minecraft:oak_log", "minecraft:spruce_log", "minecraft:birch_log",
                "minecraft:jungle_log", "minecraft:acacia_log", "minecraft:dark_oak_log"};
    }
    if (s == "minecraft:wool") return {"minecraft:wool", "minecraft:white_wool", "minecraft:black_wool", "minecraft:gray_wool"};
    if (s == "minecraft:sand") return {"minecraft:sand", "minecraft:red_sand"};
    return {s};
}

std::pair<std::string, std::string> wbGroupLabels(std::string_view tableKey, std::string_view group) {
    if (group == "all") return {"ALL", "All Recipes"};
    if (tableKey == "gun") {
        if (group == "pistol") return {"PST", "Pistol"};
        if (group == "sniper") return {"SR", "Sniper"};
        if (group == "dmr") return {"DMR", "DMR"};
        if (group == "rifle") return {"AR", "Rifle"};
        if (group == "shotgun") return {"SG", "Shotgun"};
        if (group == "smg") return {"SMG", "SMG"};
        if (group == "rpg") return {"HVY", "Heavy"};
        if (group == "mg") return {"MG", "MG"};
        if (group == "misc") return {"MSC", "Misc"};
    } else if (tableKey == "attachment") {
        if (group == "scope") return {"SCP", "Scope"};
        if (group == "muzzle") return {"MUZ", "Muzzle"};
        if (group == "stock") return {"STK", "Stock"};
        if (group == "grip") return {"GRP", "Grip"};
        if (group == "laser") return {"LSR", "Laser"};
        if (group == "extended_mag") return {"MAG", "Extended Mag"};
    } else if (tableKey == "ammo") {
        if (group == "pd_cartridges") return {"PD", "Pistol / SMG Ammo"};
        if (group == "ifp_rifle_cartridges") return {"RIF", "Rifle Ammo"};
        if (group == "lc_specialized") return {"HVY", "Large Caliber"};
        if (group == "explosives") return {"EXP", "Explosives"};
        if (group == "shotgun_shells") return {"SHG", "Shotgun Shells"};
        if (group == "alternative_proj") return {"ALT", "Special Ammo"};
        return {"AMO", "Ammo"};
    }
    std::string full = titleCaseSlug(group);
    std::string badge = full.substr(0, std::min<size_t>(3, full.size()));
    for (char& c : badge) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return {badge, full};
}

int wbGroupOrder(std::string_view tableKey, std::string_view g) {
    if (tableKey == "gun") {
        if (g == "pistol") return 1;
        if (g == "smg") return 2;
        if (g == "rifle") return 3;
        if (g == "shotgun") return 4;
        if (g == "sniper") return 5;
        if (g == "mg") return 6;
        if (g == "rpg") return 7;
    } else if (tableKey == "attachment") {
        if (g == "scope") return 1;
        if (g == "muzzle") return 2;
        if (g == "stock") return 3;
        if (g == "grip") return 4;
        if (g == "laser") return 5;
        if (g == "extended_mag") return 6;
    }
    return 99;
}

}

std::string GunRuntime::ensureSlotImageUploadedLocked(const std::string& assetPath, const std::string& imgId) {
    if (assetPath.empty() || imgId.empty() || !mImageSink) return {};
    if (mImageDims.find(imgId) != mImageDims.end()) return imgId;
    auto bytes = mRegistry.readFile(assetPath);
    if (!bytes || bytes->empty()) return {};
    int w = 0, h = 0, ch = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        reinterpret_cast<const stbi_uc*>(bytes->data()),
        static_cast<int>(bytes->size()),
        &w, &h, &ch, 4
    );
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return {};
    }

    const int scale = (std::max(w, h) <= 48) ? 2 : 1;
    const int dw = w * scale;
    const int dh = h * scale;
    DecodedImage img;
    img.id = imgId;
    img.width = dw;
    img.height = dh;
    img.rgba.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4u);
    for (int y = 0; y < dh; ++y) {
        const int sy = y / scale;
        for (int x = 0; x < dw; ++x) {
            const int sx = x / scale;
            const size_t si = (static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx)) * 4u;
            const size_t di = (static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)) * 4u;
            const uint32_t a = pixels[si + 3u];
            img.rgba[di + 0u] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[si + 0u]) * a + 127u) / 255u);
            img.rgba[di + 1u] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[si + 1u]) * a + 127u) / 255u);
            img.rgba[di + 2u] = static_cast<uint8_t>((static_cast<uint32_t>(pixels[si + 2u]) * a + 127u) / 255u);
            img.rgba[di + 3u] = static_cast<uint8_t>(a);
        }
    }
    stbi_image_free(pixels);
    mImageSink(img);
    mImageDims[imgId] = {dw, dh};
    return imgId;
}

void GunRuntime::ensureWorkbenchCatalogLocked() {
    if (mWbCatalogBuilt) return;
    mWbCatalog.clear();
    for (const auto& [rid, rec] : mRegistry.recipes()) {
        CachedWbRecipe cr;
        cr.recipeId = rid.toString();
        cr.resultId = rec.result.id.toString();
        cr.count = std::max(1, rec.result.count);
        const auto grp = rec.effectiveGroup(mRegistry);
        cr.group = grp.path;
        for (char& c : cr.group) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }

        if (rec.result.kind == pack::RecipeResultKind::Gun) {
            cr.tableKey = "gun";
            if (const auto* ge = mRegistry.gun(rec.result.id)) {
                cr.name = resolveHudLabel(mRegistry, ge->index.name, rec.result.id.path);
                if (!ge->index.type.empty()) cr.group = ge->index.type;
                cr.damage = ge->data.bullet.damage;
                cr.rpm = ge->data.rpm;
                cr.mag = ge->data.ammoAmount;
                cr.adsSec = ge->data.aimTime;
                cr.speed = ge->data.bullet.speed;
                std::string cal;
                if (ge->data.ammoId) {
                    if (const auto* ae = mRegistry.ammo(*ge->data.ammoId)) {
                        cal = resolveHudLabel(mRegistry, ae->index.name, ge->data.ammoId->path);
                    } else {
                        cal = ge->data.ammoId->path;
                    }
                }
                std::string gUp = cr.group;
                for (char& c : gUp) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
                cr.subtitle = cal.empty() ? gUp : (gUp + "  |  " + cal);
                if (!ge->index.tooltip.empty()) {
                    cr.desc = resolveHudLabel(mRegistry, ge->index.tooltip, "");
                }
                const auto* gd = ge->index.display ? mRegistry.gunDisplay(*ge->index.display) : mRegistry.gunDisplay(rec.result.id);
                std::optional<pack::ResourceId> slotRid;
                if (gd && gd->raw.is_object()) {
                    if (auto sit = gd->raw.find("slot"); sit != gd->raw.end() && sit->is_string()) {
                        slotRid = parseResId(sit->get_ref<const std::string&>());
                    }
                }
                if (!slotRid) slotRid = pack::ResourceId{rec.result.id.ns, "gun/slot/" + rec.result.id.path};
                cr.slotPngPath = pack::assetPath(*slotRid, "textures", ".png");
                cr.imageId = "tacz.wb.gun." + rec.result.id.toString();
            } else {
                continue;
            }
        } else if (rec.result.kind == pack::RecipeResultKind::Ammo) {
            cr.tableKey = "ammo";
            if (cr.group.empty()) cr.group = "ammo";
            if (const auto* ae = mRegistry.ammo(rec.result.id)) {
                cr.name = resolveHudLabel(mRegistry, ae->index.name, rec.result.id.path);
                cr.subtitle = "AMMUNITION  |  STACK x" + std::to_string(cr.count);
                auto slotRid = mRegistry.ammoSlot(rec.result.id);
                if (!slotRid) slotRid = pack::ResourceId{rec.result.id.ns, "ammo/slot/" + rec.result.id.path};
                cr.slotPngPath = pack::assetPath(*slotRid, "textures", ".png");
                cr.imageId = "tacz.wb.ammo." + rec.result.id.toString();
            } else {
                continue;
            }
        } else if (rec.result.kind == pack::RecipeResultKind::Attachment) {
            cr.tableKey = "attachment";
            if (const auto* ae = mRegistry.attachment(rec.result.id)) {
                if (ae->index.hidden) continue;
                cr.name = resolveHudLabel(mRegistry, ae->index.name, rec.result.id.path);
                if (!ae->index.type.empty()) cr.group = ae->index.type;
                std::string gUp = wbGroupLabels("attachment", cr.group).second;
                for (char& c : gUp) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
                cr.subtitle = "ATTACHMENT  |  " + gUp;
                if (!ae->index.tooltip.empty()) {
                    cr.desc = resolveHudLabel(mRegistry, ae->index.tooltip, "");
                }
                const auto* ad = ae->index.display ? mRegistry.attachmentDisplay(*ae->index.display) : mRegistry.attachmentDisplay(rec.result.id);
                if (ad && ad->slot) {
                    cr.slotPngPath = pack::assetPath(*ad->slot, "textures", ".png");
                    cr.imageId = "tacz.att." + rec.result.id.toString();
                }
            } else {
                continue;
            }
        } else {
            continue;
        }

        for (const auto& mat : rec.materials) {
            if (mat.options.empty() || mat.count <= 0) continue;
            CachedWbRecipe::Mat cm;
            cm.count = mat.count;
            for (const auto& opt : mat.options) {
                auto expanded = expandRecipeTag(opt.id, opt.isTag);
                for (auto& eid : expanded) {
                    if (std::find(cm.itemIds.begin(), cm.itemIds.end(), eid) == cm.itemIds.end()) {
                        cm.itemIds.push_back(std::move(eid));
                    }
                }
            }
            if (cm.itemIds.empty()) continue;
            cm.displayId = cm.itemIds.front();
            cm.label = titleCaseSlug(cm.displayId);
            cr.materials.push_back(std::move(cm));
        }

        mWbCatalog.push_back(std::move(cr));
    }

    std::sort(mWbCatalog.begin(), mWbCatalog.end(), [](const CachedWbRecipe& a, const CachedWbRecipe& b) {
        if (a.tableKey != b.tableKey) return a.tableKey < b.tableKey;
        const int oa = wbGroupOrder(a.tableKey, a.group);
        const int ob = wbGroupOrder(b.tableKey, b.group);
        if (oa != ob) return oa < ob;
        if (a.group != b.group) return a.group < b.group;
        return a.name < b.name;
    });
    mWbCatalogBuilt = true;
}

int GunRuntime::countInventoryMatLocked(const CachedWbRecipe::Mat& m) const {
    int total = 0;
    for (const auto& id : m.itemIds) {
        if (auto it = mInvItemCounts.find(id); it != mInvItemCounts.end()) {
            total += it->second;
        }
    }
    return total;
}

bool GunRuntime::isRecipeCraftableLocked(const CachedWbRecipe& r, int batch) const {
    if (!mBridgeActive || !mGameTypeKnown || mIsCreative) return true;
    for (const auto& m : r.materials) {
        if (countInventoryMatLocked(m) < m.count * std::max(1, batch)) return false;
    }
    return true;
}

void GunRuntime::buildWorkbenchViewLocked(
    std::vector<HudSnapshot::WbTabInfo>& outTabs,
    std::vector<const CachedWbRecipe*>& outFiltered
) const {
    outTabs.clear();
    outFiltered.clear();
    std::unordered_map<std::string, int> groupCounts;
    std::unordered_map<std::string, std::string> groupIcon;
    std::vector<std::string> seenOrder;

    auto preferredIconForGroup = [&](std::string_view g) -> const char* {
        if (g == "pistol") return "tacz.wb.gun.tacz:glock_17";
        if (g == "sniper") return "tacz.wb.gun.tacz:ai_awp";
        if (g == "dmr") return "tacz.wb.gun.tacz:mk14";
        if (g == "rifle") return "tacz.wb.gun.tacz:ak47";
        if (g == "shotgun") return "tacz.wb.gun.tacz:db_short";
        if (g == "smg") return "tacz.wb.gun.tacz:hk_mp5a5";
        if (g == "rpg") return "tacz.wb.gun.tacz:rpg7";
        if (g == "mg") return "tacz.wb.gun.tacz:m249";
        if (g == "ammo") return "tacz.wb.ammo.tacz:762x39";
        if (g == "pd_cartridges") return "tacz.wb.ammo.tacz:9mm";
        if (g == "ifp_rifle_cartridges") return "tacz.wb.ammo.tacz:556x45";
        if (g == "lc_specialized") return "tacz.wb.ammo.tacz:50bmg";
        if (g == "explosives") return "tacz.wb.ammo.tacz:rpg_rocket";
        if (g == "shotgun_shells") return "tacz.wb.ammo.tacz:12g";
        if (g == "scope") return "tacz.wb.att.tacz:scope_acog_ta31";
        if (g == "muzzle") return "tacz.wb.att.tacz:muzzle_compensator_trident";
        if (g == "stock") return "tacz.wb.att.tacz:stock_militech_b5";
        if (g == "grip") return "tacz.wb.att.tacz:grip_magpul_afg_2";
        if (g == "extended_mag") return "tacz.wb.att.tacz:extended_mag_3";
        if (g == "laser") return "tacz.wb.att.tacz:laser_compact";
        return nullptr;
    };

    for (const auto& r : mWbCatalog) {
        if (r.tableKey != mWbKind) continue;
        if (mWbOnlyCraftable && !isRecipeCraftableLocked(r, mWbBatch)) continue;
        if (groupCounts.find(r.group) == groupCounts.end()) {
            seenOrder.push_back(r.group);
        }
        groupCounts[r.group]++;
        if (groupIcon[r.group].empty() && !r.imageId.empty() && mImageDims.find(r.imageId) != mImageDims.end()) {
            groupIcon[r.group] = r.imageId;
        }
    }

    std::vector<std::string> ordered;
    auto pushIfPresent = [&](const char* g) {
        if (groupCounts.find(g) != groupCounts.end()) ordered.emplace_back(g);
    };
    if (mWbKind == "gun") {
        for (const char* g : {"pistol", "sniper", "dmr", "rifle", "shotgun", "smg", "rpg", "mg", "misc"}) pushIfPresent(g);
    } else if (mWbKind == "ammo") {
        for (const char* g : {"ammo", "pd_cartridges", "ifp_rifle_cartridges", "lc_specialized", "explosives", "shotgun_shells", "alternative_proj"}) pushIfPresent(g);
    } else {
        for (const char* g : {"scope", "muzzle", "stock", "grip", "extended_mag", "laser"}) pushIfPresent(g);
    }
    for (const auto& g : seenOrder) {
        if (std::find(ordered.begin(), ordered.end(), g) == ordered.end()) ordered.push_back(g);
    }

    for (const auto& g : ordered) {
        auto [badge, full] = wbGroupLabels(mWbKind, g);
        HudSnapshot::WbTabInfo ti;
        ti.group = g;
        ti.label = std::move(badge);
        ti.fullName = std::move(full);
        if (const char* pref = preferredIconForGroup(g); pref && mImageDims.find(pref) != mImageDims.end()) {
            ti.iconImageId = pref;
        } else {
            ti.iconImageId = groupIcon[g];
        }
        ti.count = groupCounts[g];
        outTabs.push_back(std::move(ti));
    }
    if (outTabs.empty()) {
        HudSnapshot::WbTabInfo emptyTab;
        emptyTab.group = "all";
        emptyTab.label = "ALL";
        emptyTab.fullName = "Empty";
        emptyTab.count = 0;
        outTabs.push_back(std::move(emptyTab));
    }
    const int safeTab = std::clamp(mWbTabIdx, 0, static_cast<int>(outTabs.size()) - 1);
    const std::string& activeGroup = outTabs[static_cast<size_t>(safeTab)].group;
    for (const auto& r : mWbCatalog) {
        if (r.tableKey != mWbKind) continue;
        if (activeGroup != "all" && r.group != activeGroup) continue;
        if (mWbOnlyCraftable && !isRecipeCraftableLocked(r, mWbBatch)) continue;
        outFiltered.push_back(&r);
    }
}

void GunRuntime::ensureVisibleWorkbenchIconsLocked() {
    if (!mWbOpen || mWbKind.empty()) return;

    static constexpr const char* kPrefTabIcons[] = {
        "tacz.wb.gun.tacz:glock_17", "tacz.wb.gun.tacz:ai_awp", "tacz.wb.gun.tacz:mk14",
        "tacz.wb.gun.tacz:ak47", "tacz.wb.gun.tacz:db_short", "tacz.wb.gun.tacz:hk_mp5a5",
        "tacz.wb.gun.tacz:rpg7", "tacz.wb.gun.tacz:m249",
        "tacz.wb.ammo.tacz:762x39", "tacz.wb.ammo.tacz:9mm", "tacz.wb.ammo.tacz:556x45",
        "tacz.wb.ammo.tacz:50bmg", "tacz.wb.ammo.tacz:rpg_rocket", "tacz.wb.ammo.tacz:12g",
        "tacz.wb.att.tacz:scope_acog_ta31", "tacz.wb.att.tacz:muzzle_compensator_trident",
        "tacz.wb.att.tacz:stock_militech_b5", "tacz.wb.att.tacz:grip_magpul_afg_2",
        "tacz.wb.att.tacz:extended_mag_3", "tacz.wb.att.tacz:laser_compact",
    };
    std::unordered_map<std::string, bool> groupHasIcon;
    for (const auto& r : mWbCatalog) {
        if (r.tableKey != mWbKind || r.slotPngPath.empty() || r.imageId.empty()) continue;
        bool isPref = false;
        for (const char* pid : kPrefTabIcons) {
            if (r.imageId == pid) { isPref = true; break; }
        }
        if (isPref) {
            ensureSlotImageUploadedLocked(r.slotPngPath, r.imageId);
            groupHasIcon[r.group] = true;
        }
    }
    for (const auto& r : mWbCatalog) {
        if (r.tableKey != mWbKind || r.slotPngPath.empty() || r.imageId.empty()) continue;
        if (!groupHasIcon[r.group]) {
            ensureSlotImageUploadedLocked(r.slotPngPath, r.imageId);
            groupHasIcon[r.group] = true;
        }
    }

    std::vector<HudSnapshot::WbTabInfo> tabs;
    std::vector<const CachedWbRecipe*> filtered;
    buildWorkbenchViewLocked(tabs, filtered);
    if (filtered.empty()) return;
    const int n = static_cast<int>(filtered.size());
    const int start = std::clamp(mWbScroll, 0, n - 1);
    const int end = std::min(n, start + 8);
    for (int i = start; i < end; ++i) {
        const auto* r = filtered[static_cast<size_t>(i)];
        if (r && !r->slotPngPath.empty() && !r->imageId.empty()) {
            ensureSlotImageUploadedLocked(r->slotPngPath, r->imageId);
        }
    }
    const int sel = std::clamp(mWbRecipeIdx, 0, n - 1);
    if (const auto* sr = filtered[static_cast<size_t>(sel)]; sr && !sr->slotPngPath.empty() && !sr->imageId.empty()) {
        ensureSlotImageUploadedLocked(sr->slotPngPath, sr->imageId);
    }
}

void GunRuntime::openNativeWorkbench(std::string_view kind) {
    std::lock_guard lock(mMutex);
    std::string k = (kind == "ammo" || kind == "attachment") ? std::string(kind) : std::string("gun");
    if (mWbOpen && mWbKind == k) return;
    ensureWorkbenchCatalogLocked();
    mFireHeld = false;
    mAiming = false;
    mInspecting = false;
    if (mRefitOpen) {
        mRefitOpen = false;
        mRefitDesiredSlot = model::refitview::None;
        mRefitPage = 0;
        mRefitView.setOpen(false);
    }
    mWbOpen = true;
    if (mWbKind != k) {
        mWbKind = k;
        mWbTabIdx = 0;
        mWbTabPage = 0;
        mWbRecipeIdx = 0;
        mWbScroll = 0;
        mWbBatch = 1;
        mWbOnlyCraftable = false;
        mWbShowInfo = false;
    }
    ensureVisibleWorkbenchIconsLocked();
    mWbNotice.clear();
    mWbNoticeUntil = -1.0;
    mRevision++;
}

void GunRuntime::closeNativeWorkbench() {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    mWbOpen = false;
    mWbNotice.clear();
    mWbNoticeUntil = -1.0;
    mRevision++;
}

bool GunRuntime::isWorkbenchOpen() const {
    std::lock_guard lock(mMutex);
    return mWbOpen;
}

bool GunRuntime::isInspecting() const {
    std::lock_guard lock(mMutex);
    return mInspecting;
}

void GunRuntime::workbenchSelectTab(int tabIdx) {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    mWbTabIdx = std::max(0, tabIdx);
    mWbRecipeIdx = 0;
    mWbScroll = 0;
    ensureVisibleWorkbenchIconsLocked();
    playDisplaySoundLocked("fire_select", 0.35f);
    mRevision++;
}

void GunRuntime::workbenchStepTabPage(int delta) {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    std::vector<HudSnapshot::WbTabInfo> tabs;
    std::vector<const CachedWbRecipe*> filtered;
    buildWorkbenchViewLocked(tabs, filtered);
    const int maxPage = std::max(0, (static_cast<int>(tabs.size()) - 1) / 5);
    mWbTabPage = std::clamp(mWbTabPage + delta, 0, maxPage);
    ensureVisibleWorkbenchIconsLocked();
    mRevision++;
}

void GunRuntime::workbenchSelectRecipe(int filteredIdx) {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    mWbRecipeIdx = std::max(0, filteredIdx);
    ensureVisibleWorkbenchIconsLocked();
    playDisplaySoundLocked("fire_select", 0.30f);
    mRevision++;
}

void GunRuntime::workbenchScrollRows(int delta) {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    std::vector<HudSnapshot::WbTabInfo> tabs;
    std::vector<const CachedWbRecipe*> filtered;
    buildWorkbenchViewLocked(tabs, filtered);
    constexpr int kRowsVisible = 6;
    const int maxScroll = std::max(0, static_cast<int>(filtered.size()) - kRowsVisible);
    mWbScroll = std::clamp(mWbScroll + delta, 0, maxScroll);
    ensureVisibleWorkbenchIconsLocked();
    mRevision++;
}

void GunRuntime::workbenchStepBatch(int delta) {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    const int maxB = (mWbKind == "ammo") ? 16 : ((mWbKind == "attachment") ? 8 : 1);
    mWbBatch = std::clamp(mWbBatch + delta, 1, maxB);
    mRevision++;
}

void GunRuntime::workbenchToggleCraftableOnly() {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    mWbOnlyCraftable = !mWbOnlyCraftable;
    mWbTabIdx = 0;
    mWbTabPage = 0;
    mWbRecipeIdx = 0;
    mWbScroll = 0;
    ensureVisibleWorkbenchIconsLocked();
    mRevision++;
}

void GunRuntime::workbenchToggleInfo() {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    mWbShowInfo = !mWbShowInfo;
    mRevision++;
}

void GunRuntime::workbenchStepPreviewZoom(int delta) {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    if (delta == 0) {
        mWbPreviewScale = 70;
    } else {
        mWbPreviewScale = std::clamp(mWbPreviewScale + delta, 30, 170);
    }
    mRevision++;
}

void GunRuntime::workbenchCraftSelected() {
    std::lock_guard lock(mMutex);
    if (!mWbOpen) return;
    std::vector<HudSnapshot::WbTabInfo> tabs;
    std::vector<const CachedWbRecipe*> filtered;
    buildWorkbenchViewLocked(tabs, filtered);
    if (filtered.empty()) return;
    const int idx = std::clamp(mWbRecipeIdx, 0, static_cast<int>(filtered.size()) - 1);
    const CachedWbRecipe& r = *filtered[static_cast<size_t>(idx)];
    const int maxB = (mWbKind == "ammo") ? 16 : ((mWbKind == "attachment") ? 8 : 1);
    const int batch = std::clamp(mWbBatch, 1, maxB);
    const double now = (mLastTick >= 0.0) ? mLastTick : monotonicNow();

    if (!isRecipeCraftableLocked(r, batch)) {
        mWbNotice = "Missing materials for " + r.name;
        mWbNoticeOk = false;
        mWbNoticeUntil = now + 2.2;
        playDisplaySoundLocked("dry_fire", 0.50f);
        mRevision++;
        return;
    }

    if (!scriptBridge::queueAction(Json::array({"craft", Json::array({mWbKind, r.resultId, batch})}))) {
        mWbNotice = "TaCZ behavior pack unavailable";
        mWbNoticeOk = false;
        mWbNoticeUntil = now + 2.2;
        mRevision++;
        return;
    }
    const int totalOut = r.count * batch;
    mWbNotice = "Crafted " + r.name + (totalOut > 1 ? (" x" + std::to_string(totalOut)) : "!");
    mWbNoticeOk = true;
    mWbNoticeUntil = now + 2.2;
    playDisplaySoundLocked("fire_select", 0.65f);
    mRevision++;
}

}
