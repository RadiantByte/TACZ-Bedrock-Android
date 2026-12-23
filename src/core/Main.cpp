#include <android/log.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <deque>
#include <functional>
#include <fstream>
#include <jni.h>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <pl/Input.hpp>
#include <pl/ModMenu.hpp>

#include "InputDispatch.hpp"
#include "CreativeTabsBridge.hpp"
#include "EngineAnchors.hpp"
#include "GunAudio.hpp"
#include "GunRenderer3D.hpp"
#include "GunRuntime.hpp"
#include "HudOverlay.hpp"
#include "TouchControls.hpp"

extern "C" typedef struct PLModInfo {
    uint32_t size;
    const char* mod_id;
    const char* display_name;
    const char* author;
    const char* version;
    const char* entry_path;
    const char* entry_file_name;
    const char* library_path;
    const char* icon_path;
    const char* manifest_path;
    const char* mod_root_path;
} PLModInfo;

static_assert(sizeof(PLModInfo) == 0x58, "PLModInfo ABI mismatch for arm64");

namespace {

constexpr const char* kTag = "TaCZ-Android";
constexpr double kHudStepSeconds = 1.0 / 24.0;

struct ModState {
    std::string modId = "TaCZ Bedrock";
    std::string modRoot;
    tacz::android::CreativeTabsBridge creativeTabs;
    tacz::android::EngineAnchors anchors;
    tacz::android::GunAudio audio;
    tacz::android::GunRenderer3D renderer3d;
    tacz::android::GunRuntime runtime;
    tacz::android::TouchControls controls;
    tacz::android::HudOverlay hud{tacz::android::TouchControls::kModuleId};
    std::atomic<bool> active{false};
    std::atomic<bool> wasInWorld{false};
    double lastTabsRetrySec = -10.0;
    std::atomic<bool> dirty{true};
    std::atomic<bool> inMenu{false};
    std::atomic<bool> inWorld{false};
    std::atomic<bool> launcherHudEditor{false};
    std::atomic<bool> launcherModMenu{false};
    std::atomic<bool> overlayPollerStop{false};
    std::thread overlayPollerThread;
    tacz::android::InputDispatch inputs;
    tacz::android::HeldInput fireInput, aimInput, crawlInput;
    std::atomic<bool> localHudEditor{false};
    std::atomic<bool> acceptLook{false};
    std::atomic<bool> resetInputRequested{false};
    int lastInputContext = -1;
    std::string lastInputGun;
    double lastHudRenderTime = -1.0;
};

std::unique_ptr<ModState> gMod;
JavaVM* gJavaVm = nullptr;

void queueGameAction(std::function<void()> action,
                     tacz::android::InputDomain domain = tacz::android::InputDomain::Gameplay,
                     int key = 0, bool replace = false, uint64_t expectedEpoch = 0) {
    if (!gMod || !gMod->active.load(std::memory_order_acquire)) return;

    if (!gMod->anchors.report().screenViewRenderHooked) return;
    if (!gMod->inputs.push(std::move(action), domain, key, replace, expectedEpoch))
        gMod->resetInputRequested.store(true, std::memory_order_release);
}

void resetHeldInput() {
    gMod->fireInput.reset(); gMod->aimInput.reset(); gMod->crawlInput.reset();
    gMod->runtime.cancelInputState();
    gMod->anchors.clearPendingLook();
    gMod->hud.releaseAllButtons();
}

struct LauncherOverlayJni {
    std::mutex mu;
    bool resolved = false;
    int attempts = 0;
    jclass mgrClass = nullptr;
    jmethodID getInstance = nullptr;
    jfieldID hudEditorField = nullptr;
    jfieldID hudOverlayField = nullptr;
    jmethodID isHudEditorFn = nullptr;
    jmethodID isModMenuFn = nullptr;

    void clearEx(JNIEnv* env) {
        if (env && env->ExceptionCheck()) env->ExceptionClear();
    }

    bool ensureInit(JNIEnv* env, bool allowRetry) {
        if (!env) return false;
        std::lock_guard lock(mu);
        if (resolved) return mgrClass != nullptr && getInstance != nullptr;
        if (!allowRetry) return false;
        if (attempts >= 16) return false;
        ++attempts;

        jclass localMgr = env->FindClass("org/levimc/launcher/core/mods/inbuilt/overlay/InbuiltOverlayManager");
        if (!localMgr || env->ExceptionCheck()) {
            clearEx(env);
            if (localMgr) env->DeleteLocalRef(localMgr);
            return false;
        }
        jmethodID mInst = env->GetStaticMethodID(
            localMgr, "getInstance",
            "()Lorg/levimc/launcher/core/mods/inbuilt/overlay/InbuiltOverlayManager;"
        );
        clearEx(env);
        if (!mInst) {
            env->DeleteLocalRef(localMgr);
            return false;
        }
        jfieldID fEdit = env->GetFieldID(localMgr, "hudEditorMode", "Z");
        clearEx(env);
        jfieldID fOv = env->GetFieldID(
            localMgr, "hudOverlay",
            "Lorg/levimc/launcher/core/mods/inbuilt/overlay/HudOverlay;"
        );
        clearEx(env);
        jmethodID mOvEdit = nullptr;
        if (fOv) {
            jclass localOv = env->FindClass("org/levimc/launcher/core/mods/inbuilt/overlay/HudOverlay");
            if (localOv && !env->ExceptionCheck()) {
                mOvEdit = env->GetMethodID(localOv, "isHudEditorMode", "()Z");
                clearEx(env);
            } else {
                clearEx(env);
            }
            if (localOv) env->DeleteLocalRef(localOv);
        }
        jmethodID mMenu = env->GetMethodID(localMgr, "isModMenuShowing", "()Z");
        clearEx(env);

        mgrClass = static_cast<jclass>(env->NewGlobalRef(localMgr));
        env->DeleteLocalRef(localMgr);
        clearEx(env);
        if (!mgrClass) return false;

        getInstance = mInst;
        hudEditorField = fEdit;
        hudOverlayField = fOv;
        isHudEditorFn = mOvEdit;
        isModMenuFn = mMenu;
        resolved = true;
        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "LauncherOverlayJni bound (field=%d ovFn=%d menuFn=%d)",
            hudEditorField ? 1 : 0, isHudEditorFn ? 1 : 0, isModMenuFn ? 1 : 0
        );
        return true;
    }

    bool poll(JNIEnv* env, bool allowClassFind, bool& outHudEditor, bool& outModMenu) {
        outHudEditor = false;
        outModMenu = false;
        if (!env) return false;
        if (!ensureInit(env, allowClassFind)) return false;

        jclass cls = nullptr;
        jmethodID mInst = nullptr;
        jfieldID fEdit = nullptr;
        jfieldID fOv = nullptr;
        jmethodID mOvEdit = nullptr;
        jmethodID mMenu = nullptr;
        {
            std::lock_guard lock(mu);
            cls = mgrClass;
            mInst = getInstance;
            fEdit = hudEditorField;
            fOv = hudOverlayField;
            mOvEdit = isHudEditorFn;
            mMenu = isModMenuFn;
        }
        if (!cls || !mInst) return false;

        jobject inst = env->CallStaticObjectMethod(cls, mInst);
        if (env->ExceptionCheck() || !inst) {
            clearEx(env);
            if (inst) env->DeleteLocalRef(inst);
            return false;
        }
        if (fEdit) {
            outHudEditor = (env->GetBooleanField(inst, fEdit) == JNI_TRUE);
            clearEx(env);
        }
        if (allowClassFind && !outHudEditor && fOv && mOvEdit) {
            jobject ov = env->GetObjectField(inst, fOv);
            if (!env->ExceptionCheck() && ov) {
                outHudEditor = (env->CallBooleanMethod(ov, mOvEdit) == JNI_TRUE);
                clearEx(env);
            } else {
                clearEx(env);
            }
            if (ov) env->DeleteLocalRef(ov);
        }
        if (allowClassFind && mMenu) {
            outModMenu = (env->CallBooleanMethod(inst, mMenu) == JNI_TRUE);
            clearEx(env);
        }
        env->DeleteLocalRef(inst);
        return true;
    }

    void release(JNIEnv* env) {
        std::lock_guard lock(mu);
        if (mgrClass && env) {
            env->DeleteGlobalRef(mgrClass);
        }
        mgrClass = nullptr;
        getInstance = nullptr;
        hudEditorField = nullptr;
        hudOverlayField = nullptr;
        isHudEditorFn = nullptr;
        isModMenuFn = nullptr;
        resolved = false;
        attempts = 0;
    }
};

LauncherOverlayJni gOverlayJni;

void pollLauncherOverlayIfAttached(bool allowClassFind) {
    if (!gJavaVm || !gMod) return;
    JNIEnv* env = nullptr;
    if (gJavaVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) {
        return;
    }
    bool hudEd = false, modMenu = false;
    if (gOverlayJni.poll(env, allowClassFind, hudEd, modMenu)) {
        const bool prevEd = gMod->launcherHudEditor.exchange(hudEd, std::memory_order_relaxed);
        gMod->launcherModMenu.store(modMenu, std::memory_order_relaxed);
        if (prevEd != hudEd) {
            if (hudEd) gMod->hud.releaseAllButtons();
            gMod->dirty.store(true, std::memory_order_relaxed);
        }
    }
}

double monotonicNow() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

std::string readCurrentPackageName() {
    std::ifstream f("/proc/self/cmdline", std::ios::binary);
    std::string raw;
    if (!std::getline(f, raw, '\0')) return {};

    const auto colon = raw.find(':');
    if (colon != std::string::npos) raw.resize(colon);
    return raw;
}

void pushUnique(
    std::vector<std::filesystem::path>& out,
    std::set<std::string>& seen,
    const std::filesystem::path& p
) {
    const std::string key = p.lexically_normal().string();
    if (!key.empty() && seen.insert(key).second) {
        out.push_back(p);
    }
}

void appendPackContainer(
    std::vector<std::filesystem::path>& out,
    std::set<std::string>& seen,
    const std::filesystem::path& packDir
) {
    std::error_code ec;
    if (!std::filesystem::is_directory(packDir, ec)) return;

    pushUnique(out, seen, packDir);

    for (std::filesystem::directory_iterator it(packDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!std::filesystem::is_directory(it->path(), e2)) continue;
        const auto nested = it->path() / "gunpacks";
        if (std::filesystem::is_directory(nested, e2)) {
            pushUnique(out, seen, nested);
        }
    }
}

void appendMojangRoot(
    std::vector<std::filesystem::path>& out,
    std::set<std::string>& seen,
    const std::filesystem::path& comMojang
) {
    std::error_code ec;
    if (!std::filesystem::is_directory(comMojang, ec)) return;
    pushUnique(out, seen, comMojang / "tacz" / "gunpacks");
    appendPackContainer(out, seen, comMojang / "resource_packs");
    appendPackContainer(out, seen, comMojang / "development_resource_packs");
    appendPackContainer(out, seen, comMojang / "behavior_packs");
    appendPackContainer(out, seen, comMojang / "development_behavior_packs");
}

void scanLeviLauncherMediaRoot(
    std::vector<std::filesystem::path>& out,
    std::set<std::string>& seen,
    const std::filesystem::path& mcRoot,
    int depth
) {
    if (depth > 4) return;
    std::error_code ec;
    if (!std::filesystem::is_directory(mcRoot, ec)) return;
    const auto direct = mcRoot / "games" / "com.mojang";
    if (std::filesystem::is_directory(direct, ec)) {
        appendMojangRoot(out, seen, direct);
        return;
    }
    for (std::filesystem::directory_iterator it(mcRoot, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!std::filesystem::is_directory(it->path(), e2)) continue;
        const auto name = it->path().filename().string();
        if (name == "worlds" || name == "minecraftWorlds" || name == "cache" ||
            name == "backups" || name == "crash_logs" || name == "mods") {
            continue;
        }
        scanLeviLauncherMediaRoot(out, seen, it->path(), depth + 1);
    }
}

std::vector<std::filesystem::path> buildPackSearchPaths(const ModState& mod) {
    std::vector<std::filesystem::path> paths;
    std::set<std::string> seen;

    if (!mod.modRoot.empty()) {
        pushUnique(paths, seen, std::filesystem::path(mod.modRoot) / "gunpacks");
    }

    pushUnique(paths, seen, "/storage/emulated/0/games/com.mojang/tacz/gunpacks");
    pushUnique(paths, seen, "/storage/emulated/0/Download/tacz/gunpacks");

    const std::string pkg = readCurrentPackageName();
    std::vector<std::string> pkgs;
    if (!pkg.empty()) pkgs.push_back(pkg);
    if (pkg != "org.levimc.launcher") pkgs.push_back("org.levimc.launcher");

    for (const auto& p : pkgs) {

        scanLeviLauncherMediaRoot(
            paths, seen,
            std::filesystem::path("/storage/emulated/0/Android/media") / p / "minecraft",
            0
        );

        appendMojangRoot(
            paths, seen,
            std::filesystem::path("/storage/emulated/0/Android/data") / p / "files" / "games" / "com.mojang"
        );
        appendMojangRoot(
            paths, seen,
            std::filesystem::path("/data/user/0") / p / "games" / "com.mojang"
        );
    }

    appendMojangRoot(paths, seen, "/storage/emulated/0/games/com.mojang");
    appendMojangRoot(paths, seen, "/storage/emulated/0/Android/data/com.mojang.minecraftpe/files/games/com.mojang");
    return paths;
}

void pushCreativeTabCatalog(ModState& mod) {
    tacz::android::CreativeTabCatalog cat;
    cat.guns = mod.runtime.gunTypeCatalog();
    for (const auto& rawAmmo : mod.runtime.ammoIds()) {
        const auto pos = rawAmmo.find(':');
        if (pos != std::string::npos) {
            const std::string ns = rawAmmo.substr(0, pos);
            const std::string p = rawAmmo.substr(pos + 1);
            if (p.rfind("ammo_", 0) == 0) {
                cat.ammos.push_back(rawAmmo);
            } else {
                cat.ammos.push_back(ns + ":ammo_" + p);
            }
        } else {
            cat.ammos.push_back("tacz:ammo_" + rawAmmo);
        }
    }
    cat.attachments = mod.runtime.visibleAttachmentIds();
    cat.other = {
        "tacz:gun_smith_table",
        "tacz:ammo_workbench",
        "tacz:attachment_workbench",
        "tacz:ammo_box",
        "tacz:creative_ammo",
    };
    mod.creativeTabs.setCatalog(std::move(cat));
    (void)mod.creativeTabs.trySync();
}

void reloadAllPacks(ModState& mod) {
    mod.runtime.uploadBuiltinUiImages();
    const auto stats = mod.runtime.loadGunPacks(buildPackSearchPaths(mod));
    mod.anchors.registerKnownItemIds(mod.runtime.gunIds(), mod.runtime.ammoIds(), mod.runtime.attachmentIds());
    pushCreativeTabCatalog(mod);
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "GunPack load from '%s': packs=%zu guns=%zu ammos=%zu attachments=%zu recipes=%zu blocks=%zu lua=%zu/%zu warnings=%zu tabs=%d(%d)",
        stats.loadedFrom.c_str(),
        stats.packs, stats.guns, stats.ammos, stats.attachments,
        stats.recipes, stats.blocks,
        stats.luaDataScripts, stats.luaAssetScripts,
        stats.warnings.size(),
        mod.creativeTabs.isPublished() ? 1 : 0,
        mod.creativeTabs.publishedTabCount()
    );
    mod.dirty.store(true, std::memory_order_relaxed);
    auto snap = mod.runtime.snapshot(); snap.inputEpoch=mod.inputs.epoch();
    mod.hud.render(snap, true);
}

tacz::android::HudSnapshot buildTelemetrySnapshot(ModState& mod) {
    auto snap = mod.runtime.snapshot();
    snap.inputEpoch = mod.inputs.epoch();
    const auto r3 = mod.renderer3d.stats();
    const auto as = mod.audio.stats();
    const auto ic = mod.anchors.iconStats();
    const auto ns = mod.anchors.netStats();
    const auto& rep = mod.anchors.report();
    snap.render3dReady = r3.glReady;
    snap.render3dPreUi = r3.drewPreUi;
    snap.render3dTris = r3.lastTriangles;
    snap.render3dShells = r3.activeShells;
    snap.render3dAtts = r3.drawnAttachments;
    snap.audioPlayed = as.playedCount;
    snap.audioStreamReady = as.streamReady;
    snap.iconCalls = ic.calls;
    snap.iconsReplaced = ic.replaced;
    snap.fovHooked = rep.fovHooked;
    snap.recoilHooked = rep.turnDeltaHooked;
    snap.cameraBonesHooked = rep.cameraBonesHooked;
    snap.thirdPersonPoseHooked = rep.thirdPersonPoseHooked;
    snap.crawlHooked = rep.crawlBboxHooked;
    snap.packetReady = rep.packetBridgeReady;
    snap.commandsSent = ns.commandsSent;
    snap.serverCmdsHandled = ns.serverCmdsHandled;
    snap.scriptEventsExecuted = ns.scriptEventsExecuted;
    snap.cameraInjected = ns.cameraInjected;
    snap.launcherHudEditor = mod.launcherHudEditor.load(std::memory_order_relaxed);
    return snap;
}

void onGameRenderFrame(
    const tacz::android::CarrierNbt& held,
    bool heldValid,
    bool inMenu,
    const tacz::android::PlayerKinematics& kin,
    const tacz::android::InventoryAmmoState& invAmmo
) {
    if (!gMod || !gMod->active.load(std::memory_order_acquire)) return;
    const double now = monotonicNow();
    const bool firstPerson = (gMod->anchors.viewPerspective() == 0);
    gMod->inMenu.store(inMenu, std::memory_order_relaxed);
    gMod->inWorld.store(heldValid, std::memory_order_relaxed);
    gMod->renderer3d.setInMenu(inMenu);
    gMod->renderer3d.setInWorld(heldValid);
    gMod->renderer3d.setFirstPerson(firstPerson);
    gMod->runtime.setFirstPerson(firstPerson);
    if (!gMod->creativeTabs.isPublished() && (now - gMod->lastTabsRetrySec) >= 0.5) {
        gMod->lastTabsRetrySec = now;
        (void)gMod->creativeTabs.trySync();
    }
    const bool prevInWorld = gMod->wasInWorld.exchange(heldValid, std::memory_order_relaxed);
    if (heldValid && !prevInWorld) {
        gMod->runtime.queueServerConfigSync();
    }
    if (heldValid) {
        gMod->runtime.syncHeldCarrier(held);
        gMod->runtime.syncPlayerKinematics(kin, now);
        if (invAmmo.valid) {
            gMod->runtime.syncInventoryAmmo(invAmmo);
        }
        gMod->anchors.setInventoryAmmoQuery(gMod->runtime.desiredInventoryAmmoId());
        gMod->anchors.setCrawlState(
            gMod->runtime.isCrawlOverrideActive(),
            gMod->runtime.isGunActiveForPitchClamp(),
            gMod->runtime.isCrawling()
        );
    } else {
        gMod->runtime.syncPlayerKinematics(tacz::android::PlayerKinematics{}, now);
        gMod->anchors.setInventoryAmmoQuery({});
        gMod->anchors.setCrawlState(false, false, false);
    }
    using tacz::android::InputDomain;
    const auto cfg = gMod->runtime.config();
    gMod->localHudEditor.store(cfg.hudEditMode, std::memory_order_relaxed);
    const bool inputAllowed = heldValid && !inMenu && !cfg.hudEditMode &&
        !gMod->launcherHudEditor.load(std::memory_order_relaxed) &&
        !gMod->launcherModMenu.load(std::memory_order_relaxed);
    auto context = [&]() {
        if (!inputAllowed) return 0;
        if (gMod->runtime.isWorkbenchOpen()) return 3;
        if (gMod->runtime.isRefitOpen()) return 2;
        return 1;
    };
    auto domain = [](int ctx) { return ctx==3 ? InputDomain::Workbench :
                                      ctx==2 ? InputDomain::Refit : InputDomain::Gameplay; };
    const std::string gunKey = held.gunId;
    auto refreshSession = [&]() {
        const int ctx=context();
        if (ctx!=gMod->lastInputContext || gunKey!=gMod->lastInputGun) {
            gMod->acceptLook.store(false, std::memory_order_release);
            gMod->lastInputContext=ctx; gMod->lastInputGun=gunKey;
            gMod->inputs.invalidate(); resetHeldInput(); gMod->dirty.store(true);
        }
        return ctx;
    };
    int ctx=refreshSession();
    if (gMod->resetInputRequested.exchange(false)) {
        gMod->inputs.invalidate(); resetHeldInput();
        gMod->dirty.store(true);
    }
    gMod->acceptLook.store(ctx==1, std::memory_order_release);
    const auto fire=gMod->fireInput.take();
    const auto aim=gMod->aimInput.take();
    const auto crawl=gMod->crawlInput.take();
    if (ctx==1) {
        if (cfg.holdToAim) gMod->runtime.onAimInput(aim.down || aim.taps>0);
        else if (aim.taps) {
            for (unsigned i=0;i<aim.taps;++i) {
                gMod->runtime.onAimInput(false); gMod->runtime.onAimInput(true);
            }
            gMod->runtime.onAimInput(false);
        }
        if (cfg.holdToCrawl) gMod->runtime.setCrawl(crawl.down || crawl.taps>0);
        else if(crawl.taps & 1u) gMod->runtime.setCrawl(!gMod->runtime.isCrawling());
        gMod->runtime.setFireHeld(fire.down || fire.taps>0);
    } else {
        gMod->runtime.setFireHeld(false); gMod->runtime.onAimInput(false);
    }

    const auto actionStart=std::chrono::steady_clock::now();
    for (int count=0;count<4;++count) {
        auto action=gMod->inputs.pop(domain(ctx),inputAllowed);
        if(!action) break;
        try { action->run(); }
        catch (const std::exception& ex) {
            __android_log_print(ANDROID_LOG_WARN, kTag, "Game action failed: %s", ex.what());
            gMod->inputs.invalidate(); resetHeldInput();
        }
        gMod->dirty.store(true);
        if (action->domain==InputDomain::Refit || action->domain==InputDomain::Workbench)
            gMod->inputs.invalidate();
        ctx=refreshSession();
        if (std::chrono::steady_clock::now()-actionStart>=std::chrono::milliseconds(2)) break;
    }
    gMod->acceptLook.store(ctx==1, std::memory_order_release);

    gMod->runtime.tick(now);

    gMod->controls.flushPendingSave();

    if (heldValid && !inMenu) {
        if (gMod->anchors.consumeClientReady()) {
            gMod->anchors.queueServerCommand("/tacz:ready " + std::to_string(tacz::android::clientSignalChannel()));
        }
        const std::string pendingWb = gMod->anchors.consumePendingWorkbench();
        if (!pendingWb.empty()) {
            gMod->acceptLook.store(false);
            gMod->inputs.invalidate(); resetHeldInput();
            gMod->runtime.openNativeWorkbench(pendingWb);
            gMod->dirty.store(true, std::memory_order_relaxed);
        }

        const auto hf = gMod->anchors.consumeHitFeedback();
        if (hf.any()) {
            for (uint32_t i = 0; i < hf.hits; ++i) gMod->runtime.recordHitFeedback(false, false, now);
            for (uint32_t i = 0; i < hf.headshots; ++i) gMod->runtime.recordHitFeedback(false, true, now);
            for (uint32_t i = 0; i < hf.kills; ++i) gMod->runtime.recordHitFeedback(true, false, now);
            for (uint32_t i = 0; i < hf.headshotKills; ++i) gMod->runtime.recordHitFeedback(true, true, now);
            for (uint32_t i = 0; i < hf.countedKills; ++i) gMod->runtime.recordHitFeedback(true, false, now, false);
            gMod->dirty.store(true, std::memory_order_relaxed);
        }
    } else if (gMod->runtime.isWorkbenchOpen()) {
        gMod->runtime.closeNativeWorkbench();
        gMod->dirty.store(true, std::memory_order_relaxed);
    }
    gMod->anchors.setTurnSensitivityScale(heldValid && !inMenu ? gMod->runtime.aimSensitivityScale() : 1.0f);

    const bool force = gMod->dirty.exchange(false, std::memory_order_relaxed);
    if (!force && gMod->lastHudRenderTime >= 0.0 && (now - gMod->lastHudRenderTime) < kHudStepSeconds) {
        return;
    }
    gMod->lastHudRenderTime = now;
    const auto snap = buildTelemetrySnapshot(*gMod);

    const bool allowDraw = heldValid && !inMenu;
    gMod->hud.render(snap, force, allowDraw);
}

}

extern "C" {

__attribute__((visibility("default")))
bool PLMod_Load(JavaVM* vm, const PLModInfo* info) {
    if (!info || info->size < sizeof(PLModInfo)) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Invalid PLModInfo passed to PLMod_Load");
        return false;
    }

    gJavaVm = vm;
    if (gJavaVm) {
        JNIEnv* env = nullptr;
        if (gJavaVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK && env) {
            (void)gOverlayJni.ensureInit(env, true);
        }
    }

    gMod = std::make_unique<ModState>();
    if (info->mod_id && info->mod_id[0] != '\0') gMod->modId = info->mod_id;
    if (info->mod_root_path) gMod->modRoot = info->mod_root_path;

    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "TaCZ Bedrock Android id='%s' root='%s'",
        gMod->modId.c_str(), gMod->modRoot.c_str()
    );

    gMod->runtime.setLogger(
        [](const std::string& m) { __android_log_print(ANDROID_LOG_INFO, kTag, "%s", m.c_str()); },
        [](const std::string& m) { __android_log_print(ANDROID_LOG_WARN, kTag, "%s", m.c_str()); }
    );
    gMod->runtime.setImageSink([](const tacz::android::DecodedImage& img) {
        pl::modmenu::registerImage(
            img.id,
            std::span<const unsigned char>(img.rgba.data(), img.rgba.size()),
            img.width,
            img.height
        );
    });
    gMod->runtime.setFontSink([](const std::string& fontId, const unsigned char* data, size_t size) {
        if (data && size > 0) {
            pl::modmenu::registerFont(fontId, std::span<const unsigned char>(data, size));
        }
    });
    gMod->runtime.setSoundSink([](const std::string& assetPath, float volume, float pitch) {
        if (gMod) gMod->audio.playAsset(assetPath, volume, pitch);
    });
    gMod->runtime.setSoundStopSink([]() {
        if (gMod) gMod->audio.stopAll();
    });
    gMod->runtime.setRecoilSink([](float pitchDeg, float yawDeg) {
        if (gMod) gMod->anchors.addPendingRecoil(pitchDeg, yawDeg);
    });
    gMod->runtime.setCommandSink([](std::string cmd) {
        if (gMod) gMod->anchors.queueServerCommand(std::move(cmd));
    });

    const auto report = gMod->anchors.probe();
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "Engine probe: found=%d buildId=%d anchors=%d/%d",
        report.engineFound ? 1 : 0,
        report.buildIdMatched ? 1 : 0,
        report.verifiedPrologues,
        report.totalPrologues
    );

    if (!gMod->modRoot.empty()) {
        gMod->runtime.setLoadoutStoragePath(std::filesystem::path(gMod->modRoot) / "tacz_loadouts.json");
        gMod->controls.setConfigPath(std::filesystem::path(gMod->modRoot) / "tacz_config.json");
    }

    reloadAllPacks(*gMod);
    return true;
}

__attribute__((visibility("default")))
bool PLMod_Enable() {
    if (!gMod) return false;
    if (!gMod->anchors.probe().buildIdMatched) return false;

    gMod->audio.start([](const std::string& assetPath) -> std::optional<std::string> {
        return gMod ? gMod->runtime.readAssetFile(assetPath) : std::nullopt;
    });

    tacz::android::TouchControls::Callbacks cbs;
    cbs.onDirty = []() {
        if (!gMod) return;
        gMod->dirty.store(true, std::memory_order_relaxed);
        const bool refitOpen = gMod->runtime.isRefitOpen();
        const bool multiZoom = gMod->runtime.hasMultiZoomScope();
        gMod->controls.setContextualButtons(refitOpen, multiZoom);
        if (!gMod->anchors.report().screenViewRenderHooked) {
            gMod->runtime.tick(monotonicNow());
            gMod->hud.render(buildTelemetrySnapshot(*gMod), true);
        }
    };
    cbs.onReloadPacks = []() {
        if (!gMod) return;
        queueGameAction([] {
            if (!gMod) return;
            gMod->inputs.invalidate(); resetHeldInput();
            gMod->audio.clearCache(); reloadAllPacks(*gMod);
        }, tacz::android::InputDomain::System, 100, true);
    };
    cbs.onResetLoadouts = []() {
        if (!gMod) return;
        queueGameAction([] { if(gMod) gMod->runtime.resetAllLoadouts(); },
                        tacz::android::InputDomain::System, 101, true);
    };
    cbs.onCustomIconsChanged = [](bool enabled) {
        if (gMod) gMod->anchors.setCustomIconsEnabled(enabled);
    };
    cbs.onRender3DChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setEnabled(enabled);
    };
    cbs.onArmsChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setArmsEnabled(enabled);
    };
    cbs.onSyncArmSkinChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setSyncArmSkinEnabled(enabled);
    };
    cbs.onDynamicLightingChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setDynamicLightingEnabled(enabled);
    };
    cbs.onScopeThermalChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setScopeThermalEnabled(enabled);
    };
    cbs.onThermalModeChanged = [](int mode) {
        if (gMod) gMod->renderer3d.setThermalModeOverride(mode);
    };
    cbs.onExpScopeLensChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setExperimentalScopeLensEnabled(enabled);
    };
    cbs.onShellsChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setShellsEnabled(enabled);
    };
    cbs.onTurnInertiaChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setTurnInertiaEnabled(enabled);
    };
    cbs.onLaserChanged = [](bool enabled) {
        if (gMod) gMod->renderer3d.setLaserEnabled(enabled);
    };
    cbs.onLaserColorChanged = [](int rgb24) {
        if (gMod) gMod->renderer3d.setLaserColorOverride(rgb24);
    };
    cbs.onAudioChanged = [](bool enabled) {
        if (gMod) gMod->audio.setEnabled(enabled);
    };
    cbs.onAudioVolumeChanged = [](float vol) {
        if (gMod) gMod->audio.setMasterVolume(vol);
    };
    cbs.onCreativeTabsChanged = [](bool enabled) {
        if (gMod) gMod->creativeTabs.setEnabled(enabled);
    };
    cbs.onHudEditorDrag = []() {
        if (gMod) {
            gMod->hud.notifyExternalEditorDrag();
            gMod->dirty.store(true, std::memory_order_relaxed);
        }
    };
    cbs.onHudEditorReset = []() {
        if (gMod) {
            gMod->hud.unfreezeEditorBoxes();
            gMod->dirty.store(true, std::memory_order_relaxed);
        }
    };
    gMod->hud.setLayoutCallback([](const tacz::android::HudLayoutPatch& patch, bool commit) {
        if (gMod) gMod->controls.applyHudLayoutPatch(patch, commit);
    });

    gMod->hud.setLookCallback([](float pitch, float yaw) {
        if (gMod && gMod->active.load() && gMod->acceptLook.load(std::memory_order_acquire) &&
            gMod->hud.inputEpoch()==gMod->inputs.epoch())
            gMod->anchors.addPendingLook(pitch, yaw);
    });
    gMod->hud.setButtonCallback([](int idx, bool pressed, uint64_t epoch) {
        if (!gMod || !gMod->active.load(std::memory_order_acquire)) return;

        if (!pressed) {
            if(idx==0) gMod->fireInput.set(false);
            if(idx==1) gMod->aimInput.set(false);
            if(idx==7) gMod->crawlInput.set(false);
            return;
        }
        if (epoch!=gMod->inputs.epoch()) return;
        if (idx == 0) { gMod->fireInput.set(pressed); return; }
        if (idx == 1) { gMod->aimInput.set(pressed); return; }
        if (idx == 7) { gMod->crawlInput.set(pressed); return; }
        if (!pressed) return;
        queueGameAction([idx, pressed]() {
            if (!gMod) return;
        auto& rt = gMod->runtime;
        switch (idx) {
            case 0:
                rt.setFireHeld(pressed);
                break;
            case 1:
                rt.onAimInput(pressed);
                break;
            case 2:
                if (pressed) rt.triggerReload();
                break;
            case 3:
                if (pressed) {
                    if (rt.isAiming() && rt.hasMultiZoomScope()) rt.cycleScopeZoom();
                    else rt.triggerFireMode();
                }
                break;
            case 4:
                if (pressed) rt.triggerInspect();
                break;
            case 5:
                if (pressed) rt.triggerRefitToggle();
                break;
            case 6:
                if (pressed) rt.triggerMelee();
                break;
            case 7:
                if (pressed) {
                    if (rt.config().holdToCrawl) rt.setCrawl(true);
                    else rt.setCrawl(!rt.isCrawling());
                } else if (rt.config().holdToCrawl) {
                    rt.setCrawl(false);
                }
                break;
            default:
                break;
        }
        gMod->dirty.store(true, std::memory_order_relaxed);
        }, idx==5 ? tacz::android::InputDomain::Weapon : tacz::android::InputDomain::Gameplay, idx, false, epoch);
    });
    gMod->controls.registerAll(gMod->modId, gMod->runtime, std::move(cbs));
    gMod->creativeTabs.setEnabled(gMod->controls.creativeTabsEnabled());
    (void)gMod->creativeTabs.trySync();

    gMod->active.store(true, std::memory_order_release);
    const bool hooked = gMod->anchors.installHooks(
        &onGameRenderFrame,
        [](const tacz::android::CarrierNbt& item) -> std::string {
            return gMod ? gMod->runtime.resolveSlotTexturePath(item) : std::string{};
        },
        [](float origFov, bool variableFov) -> float {
            if (!gMod || !gMod->active.load(std::memory_order_acquire)) return origFov;
            if (variableFov) {
                gMod->renderer3d.setFirstPerson(gMod->anchors.viewPerspective() == 0);
            }
            return gMod->runtime.computeWorldFov(origFov, variableFov, monotonicNow());
        },
        []() -> glm::quat {
            if (!gMod || !gMod->active.load(std::memory_order_acquire)) {
                return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
            }
            if (gMod->inMenu.load(std::memory_order_relaxed) || !gMod->inWorld.load(std::memory_order_relaxed)) {
                return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
            }
            return gMod->runtime.activeCameraBoneRotation();
        },
        []() -> tacz::android::ThirdPersonPoseState {
            if (!gMod || !gMod->active.load(std::memory_order_acquire)) return {};
            if (!gMod->inWorld.load(std::memory_order_relaxed)) return {};
            return gMod->runtime.thirdPersonPoseState();
        },
        [](int width, int height, std::vector<uint8_t> rgba) {
            if (!gMod) return;
            gMod->renderer3d.setPlayerSkin(width, height, std::move(rgba));
        },
        [](const tacz::android::EngineAnchors::ThirdPersonItemView& view) -> bool {
            if (!gMod || !gMod->active.load(std::memory_order_acquire)) return false;
            return gMod->runtime.prepareThirdPersonView(view.gunId, view.world, view.projection, view.handBone);
        }
    );

    static std::atomic<bool> gTouchCbRegistered{false};
    if (!gTouchCbRegistered.exchange(true, std::memory_order_acq_rel)) {
        pl::input::registerTouchCallback([](const pl::input::TouchEvent& ev) -> bool {
            if (!gMod || !gMod->active.load(std::memory_order_acquire)) return false;

            const int masked=ev.action & 0xff;
            if (masked==0 || masked==5) pollLauncherOverlayIfAttached(true);
            if (masked==3) { gMod->hud.releaseAllButtons(); gMod->resetInputRequested.store(true); }
            if (gMod->launcherHudEditor.load(std::memory_order_relaxed) ||
                gMod->launcherModMenu.load(std::memory_order_relaxed)) {
                gMod->hud.releaseAllButtons();
                return false;
            }
            const bool editing = gMod->localHudEditor.load(std::memory_order_relaxed);
            if (!editing && (gMod->inMenu.load(std::memory_order_relaxed) || !gMod->inWorld.load(std::memory_order_relaxed))) {
                return false;
            }
            tacz::android::RefitTouchAction act{};
            const bool consumed = gMod->hud.handleTouch(ev.action, ev.pointerId, ev.x, ev.y, act);
            if (act.kind != tacz::android::RefitTouchActionKind::None && act.inputEpoch!=0) {
                queueGameAction([act]() {
                    if (!gMod) return;
                switch (act.kind) {
                    case tacz::android::RefitTouchActionKind::Close:
                        gMod->runtime.closeRefit();
                        break;
                    case tacz::android::RefitTouchActionKind::UnloadGun:
                        gMod->runtime.triggerUnload();
                        break;
                    case tacz::android::RefitTouchActionKind::ToggleStats:
                        gMod->runtime.toggleRefitStats();
                        break;
                    case tacz::android::RefitTouchActionKind::SelectSlot:
                        gMod->runtime.selectRefitSlot(act.slot);
                        break;
                    case tacz::android::RefitTouchActionKind::UnloadSlot:
                        gMod->runtime.clearRefitAttachment();
                        break;
                    case tacz::android::RefitTouchActionKind::EquipEntry:
                        gMod->runtime.equipRefitAttachment(act.slot, act.attId);
                        break;
                    case tacz::android::RefitTouchActionKind::PageUp:
                        gMod->runtime.stepRefitPage(-1, act.perPage);
                        break;
                    case tacz::android::RefitTouchActionKind::PageDown:
                        gMod->runtime.stepRefitPage(+1, act.perPage);
                        break;
                    case tacz::android::RefitTouchActionKind::WbClose:
                        gMod->runtime.closeNativeWorkbench();
                        break;
                    case tacz::android::RefitTouchActionKind::WbSelectTab:
                        gMod->runtime.workbenchSelectTab(act.slot);
                        break;
                    case tacz::android::RefitTouchActionKind::WbTabPrev:
                        gMod->runtime.workbenchStepTabPage(-1);
                        break;
                    case tacz::android::RefitTouchActionKind::WbTabNext:
                        gMod->runtime.workbenchStepTabPage(+1);
                        break;
                    case tacz::android::RefitTouchActionKind::WbSelectRecipe:
                        gMod->runtime.workbenchSelectRecipe(act.slot);
                        break;
                    case tacz::android::RefitTouchActionKind::WbScrollUp:
                        gMod->runtime.workbenchScrollRows(-1);
                        break;
                    case tacz::android::RefitTouchActionKind::WbScrollDown:
                        gMod->runtime.workbenchScrollRows(+1);
                        break;
                    case tacz::android::RefitTouchActionKind::WbBatchMinus:
                        gMod->runtime.workbenchStepBatch(-1);
                        break;
                    case tacz::android::RefitTouchActionKind::WbBatchPlus:
                        gMod->runtime.workbenchStepBatch(+1);
                        break;
                    case tacz::android::RefitTouchActionKind::WbToggleCraftable:
                        gMod->runtime.workbenchToggleCraftableOnly();
                        break;
                    case tacz::android::RefitTouchActionKind::WbToggleInfo:
                        gMod->runtime.workbenchToggleInfo();
                        break;
                    case tacz::android::RefitTouchActionKind::WbZoomIn:
                        gMod->runtime.workbenchStepPreviewZoom(+20);
                        break;
                    case tacz::android::RefitTouchActionKind::WbZoomOut:
                        gMod->runtime.workbenchStepPreviewZoom(-20);
                        break;
                    case tacz::android::RefitTouchActionKind::WbZoomReset:
                        gMod->runtime.workbenchStepPreviewZoom(0);
                        break;
                    case tacz::android::RefitTouchActionKind::WbCraft:
                        gMod->runtime.workbenchCraftSelected();
                        break;
                    case tacz::android::RefitTouchActionKind::None:
                        break;
                }
                }, act.kind >= tacz::android::RefitTouchActionKind::WbClose ?
                    tacz::android::InputDomain::Workbench : tacz::android::InputDomain::Refit,
                    200+int(act.kind),
                    act.kind==tacz::android::RefitTouchActionKind::SelectSlot ||
                    act.kind==tacz::android::RefitTouchActionKind::EquipEntry ||
                    act.kind==tacz::android::RefitTouchActionKind::WbSelectTab ||
                    act.kind==tacz::android::RefitTouchActionKind::WbSelectRecipe, act.inputEpoch);
                gMod->dirty.store(true, std::memory_order_relaxed);
            }
            return consumed;
        });
        __android_log_print(ANDROID_LOG_INFO, kTag, "Registered native touchscreen callback for Refit UI");
    }
    gMod->runtime.setBridgeActive(gMod->anchors.report().heldItemBridgeReady);
    gMod->runtime.setWorldCameraAnimAvailable(gMod->anchors.report().turnDeltaHooked);
    gMod->runtime.setWorldCameraBonesHooked(gMod->anchors.report().cameraBonesHooked);
    if (!hooked) {
        __android_log_print(
            ANDROID_LOG_WARN, kTag,
            "Running without ScreenView::render hook (HUD updates on button actions only)."
        );
    }

    const bool glHooked = gMod->renderer3d.installHook([]() -> tacz::android::RenderFrame3D {
        if (!gMod || !gMod->active.load(std::memory_order_acquire)) return {};
        return gMod->runtime.renderSnapshot3D(monotonicNow());
    });

    if (gJavaVm && !gMod->overlayPollerThread.joinable()) {
        gMod->overlayPollerStop.store(false, std::memory_order_release);
        gMod->overlayPollerThread = std::thread([]() {
            JNIEnv* env = nullptr;
            JavaVMAttachArgs args{JNI_VERSION_1_6, "TaCZOverlayPoll", nullptr};
            const bool attached = (gJavaVm && gJavaVm->AttachCurrentThreadAsDaemon(&env, &args) == JNI_OK && env != nullptr);
            while (gMod && !gMod->overlayPollerStop.load(std::memory_order_acquire)) {
                if (attached && env && gMod->active.load(std::memory_order_acquire)) {
                    bool hudEd = false, modMenu = false;

                    if (gOverlayJni.poll(env, false, hudEd, modMenu)) {
                        const bool prevEd = gMod->launcherHudEditor.exchange(hudEd, std::memory_order_relaxed);

                        if (prevEd != hudEd) {
                            gMod->dirty.store(true, std::memory_order_relaxed);
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
            }
            if (attached && gJavaVm) {
                gJavaVm->DetachCurrentThread();
            }
        });
    }

    gMod->hud.render(buildTelemetrySnapshot(*gMod), true);
    const auto& r = gMod->anchors.report();
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "PLMod_Enable complete (held=%d icons=%d fov=%d recoil=%d cam3d=%d crawl=%d gm=%d net=%d gl3d=%d).",
        r.heldItemBridgeReady ? 1 : 0,
        r.itemRendererHooked ? 1 : 0,
        r.fovHooked ? 1 : 0,
        r.turnDeltaHooked ? 1 : 0,
        r.cameraBonesHooked ? 1 : 0,
        r.crawlBboxHooked ? 1 : 0,
        r.gameTypeReady ? 1 : 0,
        r.packetBridgeReady ? 1 : 0,
        glHooked ? 1 : 0
    );
    return true;
}

__attribute__((visibility("default")))
bool PLMod_Disable() {
    if (!gMod) return true;
    gMod->active.store(false, std::memory_order_release);
    gMod->acceptLook.store(false);
    gMod->fireInput.reset(); gMod->aimInput.reset(); gMod->crawlInput.reset();
    gMod->inputs.clear();
    gMod->overlayPollerStop.store(true, std::memory_order_release);
    if (gMod->overlayPollerThread.joinable()) {
        gMod->overlayPollerThread.join();
    }
    gMod->creativeTabs.shutdown();
    gMod->renderer3d.removeHook();
    gMod->anchors.removeHooks();
    gMod->audio.stop();
    gMod->runtime.setBridgeActive(false);
    gMod->hud.clear();
    gMod->controls.unregisterAll();
    __android_log_print(ANDROID_LOG_INFO, kTag, "PLMod_Disable complete.");
    return true;
}

__attribute__((visibility("default")))
bool PLMod_Unload() {
    PLMod_Disable();
    if (gJavaVm) {
        JNIEnv* env = nullptr;
        if (gJavaVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK && env) {
            gOverlayJni.release(env);
        }
    }
    gMod.reset();
    __android_log_print(ANDROID_LOG_INFO, kTag, "PLMod_Unload complete.");
    return true;
}

}
