#include "HudOverlay.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <android/log.h>

#include <pl/ModMenu.hpp>

#include "model/GunHud.h"
#include "model/GunHudLayout.h"
#include "model/HeatHud.h"
#include "model/RefitScreenModel.h"

namespace tacz::android {
namespace {

constexpr float rightAnchor(float offsetFromRight) { return -10000.0f - offsetFromRight; }
constexpr float bottomAnchor(float offsetFromBottom) { return -10000.0f - offsetFromBottom; }
constexpr float centerAnchor(float offset) { return -20000.0f + offset; }

constexpr uint32_t withAlpha(uint32_t rgb, uint8_t alpha) {
    return (static_cast<uint32_t>(alpha) << 24) | (rgb & 0x00FFFFFFu);
}

pl::modmenu::DrawCommand makeRectFilled(float x, float y, float w, float h, uint32_t argb, float radius = 0.0f) {
    pl::modmenu::DrawCommand c{};
    c.type = pl::modmenu::DrawCommandType::RectFilled;
    c.x = x;
    c.y = y;
    c.w = w;
    c.h = h;
    c.x3 = radius;
    c.color = argb;
    return c;
}

pl::modmenu::DrawCommand makeRectStroke(float x, float y, float w, float h, uint32_t argb, float thickness, float radius = 0.0f) {
    pl::modmenu::DrawCommand c{};
    c.type = pl::modmenu::DrawCommandType::Rect;
    c.x = x;
    c.y = y;
    c.w = w;
    c.h = h;
    c.size = thickness;
    c.x3 = radius;
    c.color = argb;
    return c;
}

std::string sanitizeModifiedUtf8(const std::string& input) {
    bool fastClean = true;
    for (unsigned char c : input) {
        if (c == 0x00 || c >= 0x80) {
            fastClean = false;
            break;
        }
    }
    if (fastClean) return input;
    return GunRuntime::stripFormattingCodes(input);
}

size_t utf8ByteLenForCodepoints(const std::string& s, size_t maxCodepoints) {
    const size_t n = s.size();
    size_t i = 0;
    size_t cp = 0;
    while (i < n && cp < maxCodepoints) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        size_t adv = 1;
        if (b < 0x80u) adv = 1;
        else if ((b & 0xE0u) == 0xC0u) adv = 2;
        else if ((b & 0xF0u) == 0xE0u) adv = 3;
        else if ((b & 0xF8u) == 0xF0u) adv = 4;
        if (i + adv > n) break;
        i += adv;
        ++cp;
    }
    return i;
}

size_t utf8CodepointCount(const std::string& s) {
    const size_t n = s.size();
    size_t i = 0, cp = 0;
    while (i < n) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        size_t adv = 1;
        if (b < 0x80u) adv = 1;
        else if ((b & 0xE0u) == 0xC0u) adv = 2;
        else if ((b & 0xF0u) == 0xE0u) adv = 3;
        else if ((b & 0xF8u) == 0xF0u) adv = 4;
        if (i + adv > n) break;
        i += adv;
        ++cp;
    }
    return cp;
}

pl::modmenu::DrawCommand makeText(float x, float y, const std::string& text, float size, uint32_t argb, float align = 0.0f) {
    pl::modmenu::DrawCommand c{};
    c.type = pl::modmenu::DrawCommandType::Text;
    c.x = x;
    c.y = y;
    c.w = align;
    c.size = size;
    c.color = argb;
    c.text = sanitizeModifiedUtf8(text);
    c.fontId = "tacz.mojangles";
    return c;
}

pl::modmenu::DrawCommand makeImage(float x, float y, float w, float h, const std::string& imageId, uint32_t tint = 0xFFFFFFFFu) {
    pl::modmenu::DrawCommand c{};
    c.type = pl::modmenu::DrawCommandType::Image;
    c.x = x;
    c.y = y;
    c.w = w;
    c.h = h;
    c.color = tint;
    c.imageId = imageId;
    return c;
}

void pushShadowText(
    std::vector<pl::modmenu::DrawCommand>& cmds,
    float x,
    float y,
    const std::string& text,
    float size,
    uint32_t argb,
    float align = 0.0f,
    float shadowOffset = 1.6f
) {
    const uint8_t a = static_cast<uint8_t>((argb >> 24) & 0xFFu);
    const uint8_t sa = static_cast<uint8_t>((static_cast<uint32_t>(a) * 185u) / 255u);
    cmds.push_back(makeText(x + shadowOffset, y + shadowOffset, text, size, withAlpha(0x000000u, sa), align));
    cmds.push_back(makeText(x, y, text, size, argb, align));
}

std::string slotDisplayTitle(int slot) {
    switch (slot) {
        case 0: return "SCOPE";
        case 1: return "MUZZLE";
        case 2: return "STOCK";
        case 3: return "GRIP";
        case 4: return "LASER";
        case 5: return "EXTENDED MAG";
        default: return "OVERVIEW";
    }
}

std::string fireModeIconId(const std::string& mode) {
    if (mode == "AUTO") return "tacz.ui.mode.auto";
    if (mode == "BURST") return "tacz.ui.mode.burst";
    return "tacz.ui.mode.semi";
}

void scaleCmdAlpha(std::vector<pl::modmenu::DrawCommand>& cmds, size_t startIdx, float opacity) {
    const float op = std::clamp(opacity, 0.05f, 1.0f);
    if (op >= 0.995f) return;
    for (size_t i = startIdx; i < cmds.size(); ++i) {
        const uint32_t c = cmds[i].color;
        const uint32_t a = (c >> 24) & 0xFFu;
        const uint32_t na = static_cast<uint32_t>(std::clamp(std::round(static_cast<float>(a) * op), 0.0f, 255.0f));
        cmds[i].color = (na << 24) | (c & 0x00FFFFFFu);
    }
}

void computeAmmoBoxRect(float sw, float sh, float scaleMul, float normX, float normY,
                        float& outGs, UiRect& outBox) {
    const float baseGs = std::clamp(std::min(sw / 460.0f, sh / 260.0f), 2.15f, 3.85f);
    outGs = baseGs * std::clamp(scaleMul, 0.50f, 1.80f);
    constexpr float hudGuiW = 148.0f;
    constexpr float hudGuiH = 56.0f;
    const float bw = hudGuiW * outGs;
    const float bh = hudGuiH * outGs;
    const float rightPad = std::clamp(sw * 0.016f, 12.0f, 26.0f);
    const float bottomPad = std::clamp(sh * 0.018f, 10.0f, 24.0f);
    float bx = sw - bw - rightPad;
    float by = sh - bh - bottomPad;
    if (normX >= 0.0f) {
        const float maxX = std::max(0.0f, sw - bw);
        bx = (normX > 1.5f) ? std::clamp(normX, 0.0f, maxX)
                            : (std::clamp(normX, 0.0f, 1.0f) * maxX);
    }
    if (normY >= 0.0f) {
        const float maxY = std::max(0.0f, sh - bh);
        by = (normY > 1.5f) ? std::clamp(normY, 0.0f, maxY)
                            : (std::clamp(normY, 0.0f, 1.0f) * maxY);
    }
    outBox = {std::clamp(bx, 0.0f, std::max(0.0f, sw - bw)),
              std::clamp(by, 0.0f, std::max(0.0f, sh - bh)),
              bw, bh};
}

struct RefitPixelLayout {
    float slotSize = 56.0f;
    float gap = 3.0f;
    float unloadSize = 26.0f;
    float pagerH = 22.0f;
    int perPage = model::refit::PerPage;
    UiRect closeBtn{};
    UiRect panelBounds{};
    std::array<UiRect, 6> slots{};
    std::array<UiRect, 6> unloadBtns{};
    std::vector<UiRect> entries;
    UiRect pageUp{};
    UiRect pageDown{};
    UiRect listBounds{};
};

RefitPixelLayout buildRefitPixelLayout(float surfW, float surfH,
                                       float scaleMul = 1.0f,
                                       float normX = -1.0f,
                                       float normY = -1.0f) {
    RefitPixelLayout l;
    const float w = (surfW > 64.0f) ? surfW : 1280.0f;
    const float h = (surfH > 64.0f) ? surfH : 720.0f;
    const float sc = std::clamp(scaleMul, 0.60f, 1.50f);

    const float marginRight = std::clamp(w * 0.022f, 16.0f, 38.0f);
    const float marginTop = std::clamp(h * 0.028f, 14.0f, 32.0f);
    const float baseSlot = std::clamp(std::min(w * 0.056f, h * 0.095f), 42.0f, 68.0f);
    l.slotSize = std::floor(std::clamp(baseSlot * sc, 28.0f, std::min(104.0f, w * 0.145f)));
    l.gap = std::max(2.0f, std::floor(l.slotSize * 0.06f));
    const float step = l.slotSize + l.gap;
    l.unloadSize = std::floor(std::clamp(l.slotSize * 0.46f, 18.0f, 44.0f));
    l.pagerH = std::floor(std::clamp(l.slotSize * 0.40f, 16.0f, 38.0f));

    const float rowW = step * 5.0f + l.slotSize;
    const float headerH = l.slotSize + l.unloadSize + 28.0f;
    const float panelH = std::min(h - 12.0f, std::max(l.slotSize + l.unloadSize + 36.0f, headerH + step * 3.0f + l.pagerH));
    const float defaultLeftX = std::max(12.0f, w - marginRight - rowW);
    const float defaultTopY = marginTop;

    const float maxRefitX = std::max(0.0f, w - rowW);
    const float maxRefitY = std::max(0.0f, h - panelH);
    float leftX = defaultLeftX;
    float topY = defaultTopY;
    if (normX >= 0.0f) {
        leftX = (normX > 1.5f) ? std::clamp(normX, 0.0f, maxRefitX)
                               : (std::clamp(normX, 0.0f, 1.0f) * maxRefitX);
    }
    if (normY >= 0.0f) {
        topY = (normY > 1.5f) ? std::clamp(normY, 0.0f, maxRefitY)
                              : (std::clamp(normY, 0.0f, 1.0f) * maxRefitY);
    }
    leftX = std::clamp(leftX, 0.0f, maxRefitX);
    topY = std::clamp(topY, 0.0f, maxRefitY);

    const float colX = leftX + step * 5.0f;

    for (int i = 0; i < 6; ++i) {
        const float sx = colX - step * static_cast<float>(i);
        l.slots[static_cast<size_t>(i)] = {sx, topY, l.slotSize, l.slotSize};
        l.unloadBtns[static_cast<size_t>(i)] = {
            sx + (l.slotSize - l.unloadSize) * 0.5f,
            topY + l.slotSize + 5.0f,
            l.unloadSize,
            l.unloadSize
        };
    }

    const float listHeaderY = topY + l.slotSize + l.unloadSize + 28.0f;
    const float availH = std::max(l.slotSize * 2.5f, h - listHeaderY - l.pagerH - 18.0f);
    const int fitRows = static_cast<int>(std::floor((availH - l.pagerH - 8.0f) / step));
    l.perPage = std::clamp(fitRows, 3, model::refit::PerPage);

    l.pageUp = {colX, listHeaderY, l.slotSize, l.pagerH};
    const float listTop = listHeaderY + l.pagerH + 4.0f;
    l.entries.resize(static_cast<size_t>(l.perPage));
    for (int r = 0; r < l.perPage; ++r) {
        l.entries[static_cast<size_t>(r)] = {colX, listTop + step * static_cast<float>(r), l.slotSize, l.slotSize};
    }
    l.pageDown = {colX, listTop + step * static_cast<float>(l.perPage) + 2.0f, l.slotSize, l.pagerH};
    l.listBounds = {
        colX - 8.0f,
        listHeaderY - 4.0f,
        l.slotSize + 16.0f,
        (l.pageDown.y + l.pageDown.h) - listHeaderY + 8.0f
    };

    l.panelBounds = {leftX, topY, rowW, panelH};

    const float closeH = std::clamp(baseSlot * 0.62f, 30.0f, 42.0f);
    const float closeW = std::clamp(baseSlot * 1.95f, 84.0f, 126.0f);
    l.closeBtn = {std::clamp(w * 0.020f, 14.0f, 30.0f), marginTop, closeW, closeH};
    return l;
}

struct TouchBtnSpec {
    const char* id;
    const char* displayName;
    const char* keyBase;
    const char* imgNormal;
    const char* imgPressed;
    float sizeFactor;
    float defNormX;
    float defNormY;
};

int64_t hudNowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string resolveCrosshairImageId(const std::string& raw) {
    if (raw == "none" || raw == "empty") return {};
    if (raw == "dot") return "tacz.xh.cross_1";
    if (raw == "cross") return "tacz.xh.cross_2";
    if (raw == "circle") return "tacz.xh.circle_1";
    if (raw == "square") return "tacz.xh.square_1";
    if (raw == "dot_only") return "tacz.xh.dot_1";
    const std::string norm = model::hud::crosshairType(raw);
    if (norm == "empty") return {};
    return "tacz.xh." + norm;
}

constexpr std::array<TouchBtnSpec, HudOverlay::kTouchBtnCount> kTouchBtnSpecs{{

    {"tacz.btn.fire",    "TaCZ Fire",    "btn_fire",    "tacz.btn.fire_normal",        "tacz.btn.fire_pressed",        0.155f, 0.87f, 0.56f},
    {"tacz.btn.aim",     "TaCZ ADS",     "btn_aim",     "tacz.btn.aim_normal",         "tacz.btn.aim_pressed",         0.132f, 0.74f, 0.62f},
    {"tacz.btn.reload",  "TaCZ Reload",  "btn_reload",  "tacz.btn.reload_normal",      "tacz.btn.reload_pressed",      0.112f, 0.89f, 0.34f},
    {"tacz.btn.mode",    "TaCZ Mode",    "btn_mode",    "tacz.btn.switch_normal",      "tacz.btn.switch_pressed",      0.102f, 0.77f, 0.38f},
    {"tacz.btn.inspect", "TaCZ Inspect", "btn_inspect", "tacz.btn.inspect_normal",     "tacz.btn.inspect_pressed",     0.102f, 0.03f, 0.44f},
    {"tacz.btn.refit",   "TaCZ Refit",   "btn_refit",   "tacz.btn.attachments_normal", "tacz.btn.attachments_pressed", 0.108f, 0.03f, 0.26f},
    {"tacz.btn.melee",   "TaCZ Melee",   "btn_melee",   "tacz.btn.melee_normal",       "tacz.btn.melee_pressed",       0.106f, 0.63f, 0.65f},
    {"tacz.btn.prone",   "TaCZ Prone",   "btn_prone",   "tacz.btn.prone_normal",       "tacz.btn.prone_pressed",       0.102f, 0.64f, 0.44f},
}};

float computeTouchBtnSize(float sw, float sh, int idx, float buttonScale) {
    const float sc = std::clamp(buttonScale, 0.60f, 1.60f);
    const float ref = std::min(sw, sh);
    const float base = std::clamp(ref * kTouchBtnSpecs[static_cast<size_t>(idx)].sizeFactor, 48.0f, 152.0f);
    return std::floor(std::clamp(base * sc, 36.0f, std::min(sw, sh) * 0.30f));
}

std::array<UiRect, HudOverlay::kTouchBtnCount> computeTouchBtnRects(
    float sw, float sh,
    const std::array<float, HudOverlay::kTouchBtnCount>& buttonScale,
    const std::array<float, HudOverlay::kTouchBtnCount>& normX,
    const std::array<float, HudOverlay::kTouchBtnCount>& normY
) {
    std::array<UiRect, HudOverlay::kTouchBtnCount> out{};
    for (int i = 0; i < HudOverlay::kTouchBtnCount; ++i) {
        const float s = computeTouchBtnSize(sw, sh, i, buttonScale[static_cast<size_t>(i)]);
        const float maxX = std::max(0.0f, sw - s);
        const float maxY = std::max(0.0f, sh - s);
        const float nx = normX[static_cast<size_t>(i)];
        const float ny = normY[static_cast<size_t>(i)];
        const float x = (nx < 0.0f)
            ? (kTouchBtnSpecs[static_cast<size_t>(i)].defNormX * maxX)
            : ((nx > 1.5f) ? std::clamp(nx, 0.0f, maxX) : (std::clamp(nx, 0.0f, 1.0f) * maxX));
        const float y = (ny < 0.0f)
            ? (kTouchBtnSpecs[static_cast<size_t>(i)].defNormY * maxY)
            : ((ny > 1.5f) ? std::clamp(ny, 0.0f, maxY) : (std::clamp(ny, 0.0f, 1.0f) * maxY));
        out[static_cast<size_t>(i)] = {std::floor(x), std::floor(y), s, s};
    }
    return out;
}

}

void HudOverlay::computeSharedBoxSize(const std::string& keyBase,
                                      float sw, float sh,
                                      const AndroidTaczConfig& cfg,
                                      float& outW, float& outH) {
    const float w = (sw > 64.0f) ? sw : 1280.0f;
    const float h = (sh > 64.0f) ? sh : 720.0f;
    if (keyBase == "ammo_hud") {
        float gs = 2.5f;
        UiRect box{};
        computeAmmoBoxRect(w, h, cfg.ammoHudScale, -1.0f, -1.0f, gs, box);
        outW = box.w;
        outH = box.h;
        return;
    }
    if (keyBase == "refit_hud") {
        const auto lay = buildRefitPixelLayout(w, h, cfg.refitHudScale, -1.0f, -1.0f);
        outW = lay.panelBounds.w;
        outH = lay.panelBounds.h;
        return;
    }
    for (int i = 0; i < kTouchBtnCount; ++i) {
        if (keyBase == kTouchBtnSpecs[static_cast<size_t>(i)].keyBase) {
            const float s = computeTouchBtnSize(w, h, i, cfg.btnScale[static_cast<size_t>(i)]);
            outW = s;
            outH = s;
            return;
        }
    }
    outW = 0.0f;
    outH = 0.0f;
}

HudOverlay::HudOverlay(const char* moduleId) : mModuleId(moduleId) {}

void HudOverlay::setLayoutCallback(LayoutCallback cb) {
    std::lock_guard lock(mHitMutex);
    mLayoutCb = std::move(cb);
}

void HudOverlay::setButtonCallback(ButtonCallback cb) {
    std::lock_guard lock(mHitMutex);
    mButtonCb = std::move(cb);
}

void HudOverlay::setLookCallback(LookCallback cb) {
    std::lock_guard lock(mHitMutex);
    mLookCb = std::move(cb);
}

void HudOverlay::queueButtonEventLocked(int index, bool pressed) {
    if (mButtonEvents.size() >= kButtonEventCap) {

        mButtonEvents.clear();
        for (int i = 0; i < kTouchBtnCount; ++i) {
            mBtnPressed[static_cast<size_t>(i)] = false;
            mBtnPointer[static_cast<size_t>(i)] = -1;
            mButtonEvents.push_back({i, false, mInputEpoch.load(std::memory_order_relaxed)});
        }
        return;
    }
    mButtonEvents.push_back({index, pressed, mInputEpoch.load(std::memory_order_relaxed)});
}

void HudOverlay::drainButtonEvents() {
    {
        std::lock_guard lock(mHitMutex);
        if (mButtonDispatching) return;
        mButtonDispatching = true;
    }
    for (;;) {
        ButtonCallback cb;
        ButtonEvent event;
        {
            std::lock_guard lock(mHitMutex);
            if (mButtonEvents.empty()) { mButtonDispatching = false; return; }
            event = mButtonEvents.front();
            mButtonEvents.pop_front();
            cb = mButtonCb;
        }

        try { if (cb) cb(event.index, event.pressed, event.epoch); }
        catch (...) {
            std::lock_guard lock(mHitMutex);
            mButtonDispatching = false;
            throw;
        }
    }
}

void HudOverlay::releaseAllButtons() {
    {
        std::lock_guard lock(mHitMutex);
        for (int i = 0; i < kTouchBtnCount; ++i) {
            if (mBtnPressed[static_cast<size_t>(i)] || mBtnPointer[static_cast<size_t>(i)] >= 0) {
                mBtnPressed[static_cast<size_t>(i)] = false;
                mBtnPointer[static_cast<size_t>(i)] = -1;
                queueButtonEventLocked(i, false);
            }
        }
        mWorldPointers.clear();
        mActivePointer=-1; mDownConsumed=false; mDownInList=false;
        mWbPointer=-1; mWbDownInList=false; mWbDragged=false;
        mEditPointer=-1; mEditTarget=EditDragTarget::None; mEditBtnIdx=-1;
    }
    drainButtonEvents();
}

void HudOverlay::notifyExternalEditorDrag() {
    mEditorFreezeUntilMs.store(hudNowMs() + 1600, std::memory_order_relaxed);
}

void HudOverlay::unfreezeEditorBoxes() {
    std::lock_guard renderLock(mRenderMutex);
    mEditorFreezeUntilMs.store(0, std::memory_order_relaxed);
    mHasSubmittedEditor = false;
}

void HudOverlay::submitNativeEditorBoxes(float sw, float sh,
                                         const UiRect& ammoBox,
                                         const UiRect& refitBox,
                                         const std::array<UiRect, kTouchBtnCount>& btnBoxes) {

    const int64_t nowMs = hudNowMs();
    const int64_t freezeUntil = mEditorFreezeUntilMs.load(std::memory_order_relaxed);
    if (mHasSubmittedEditor && freezeUntil > 0 && nowMs < freezeUntil && (nowMs - mLastEditorSubmitMs) < 33) {
        return;
    }

    auto finiteRect = [](const UiRect& r) {
        return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.w) && std::isfinite(r.h) &&
               r.w >= 1.0f && r.h >= 1.0f;
    };
    if (!std::isfinite(sw) || !std::isfinite(sh) || sw < 64.0f || sh < 64.0f) return;
    if (!finiteRect(ammoBox) || !finiteRect(refitBox)) return;
    for (int i = 0; i < kTouchBtnCount; ++i) {
        if (!finiteRect(btnBoxes[static_cast<size_t>(i)])) return;
    }

    auto nearRect = [](const UiRect& a, const UiRect& b) {
        return std::fabs(a.x - b.x) < 1.0f && std::fabs(a.y - b.y) < 1.0f &&
               std::fabs(a.w - b.w) < 1.0f && std::fabs(a.h - b.h) < 1.0f;
    };
    bool same = mHasSubmittedEditor && nearRect(mLastEditorAmmo, ammoBox) && nearRect(mLastEditorRefit, refitBox);
    if (same) {
        for (int i = 0; i < kTouchBtnCount; ++i) {
            if (!nearRect(mLastEditorBtns[static_cast<size_t>(i)], btnBoxes[static_cast<size_t>(i)])) {
                same = false;
                break;
            }
        }
    }
    if (same) return;

    std::array<pl::modmenu::HudEditorElement, 2 + kTouchBtnCount> elems{};
    elems[0].elementId = "tacz.hud.ammo";
    elems[0].displayName = "TaCZ Ammo Reserve";
    elems[0].positionKeyX = "ammo_hud_x";
    elems[0].positionKeyY = "ammo_hud_y";
    elems[0].snapGroup = "tacz.sg.ammo";
    elems[0].x = ammoBox.x;
    elems[0].y = ammoBox.y;
    elems[0].width = ammoBox.w;
    elems[0].height = ammoBox.h;
    elems[0].gridSize = 1.0f;
    elems[0].snapThreshold = 0.0f;
    elems[0].gridGap = 0.0f;
    elems[0].snapFlags = pl::modmenu::HudSnapNone;

    elems[1].elementId = "tacz.hud.refit";
    elems[1].displayName = "TaCZ Attachment Menu";
    elems[1].positionKeyX = "refit_hud_x";
    elems[1].positionKeyY = "refit_hud_y";
    elems[1].snapGroup = "tacz.sg.refit";
    elems[1].x = refitBox.x;
    elems[1].y = refitBox.y;
    elems[1].width = refitBox.w;
    elems[1].height = refitBox.h;
    elems[1].gridSize = 1.0f;
    elems[1].snapThreshold = 0.0f;
    elems[1].gridGap = 0.0f;
    elems[1].snapFlags = pl::modmenu::HudSnapNone;

    for (int i = 0; i < kTouchBtnCount; ++i) {
        auto& e = elems[static_cast<size_t>(2 + i)];
        const auto& sp = kTouchBtnSpecs[static_cast<size_t>(i)];
        const auto& r = btnBoxes[static_cast<size_t>(i)];
        e.elementId = sp.id;
        e.displayName = sp.displayName;
        e.positionKeyX = std::string(sp.keyBase) + "_x";
        e.positionKeyY = std::string(sp.keyBase) + "_y";
        e.snapGroup = std::string("tacz.sg.") + sp.keyBase;
        e.x = r.x;
        e.y = r.y;
        e.width = r.w;
        e.height = r.h;
        e.gridSize = 1.0f;
        e.snapThreshold = 0.0f;
        e.gridGap = 0.0f;
        e.snapFlags = pl::modmenu::HudSnapNone;
    }

    pl::modmenu::submitHudEditorElements(mModuleId, elems);
    mLastEditorAmmo = ammoBox;
    mLastEditorRefit = refitBox;
    mLastEditorBtns = btnBoxes;
    mLastEditorSubmitMs = nowMs;
    mHasSubmittedEditor = true;
}

void HudOverlay::clear() {
    std::lock_guard renderLock(mRenderMutex);
    releaseAllButtons();
    {
        std::lock_guard lock(mHitMutex);
        mHitMap.open = false;
        mEditMap.active = false;
        mWbMap.open = false;
        mBtnMap.visible.fill(false);
        mActivePointer = -1;
        mDownConsumed = false;
        mEditPointer = -1;
        mEditTarget = EditDragTarget::None;
        mWbPointer = -1;
        mWbDownInList = false;
    }
    if (!mHadCommands) return;
    pl::modmenu::submitDrawCommands(mModuleId, {});
    mHadCommands = false;
    mLastRevision = 0;
}

bool HudOverlay::handleTouch(int action, int pointerId, float x, float y, RefitTouchAction& outAction) {
    outAction = {};

    const int masked = action & 0xFF;

    if(masked==3) {
        bool owned=false;
        {std::lock_guard lock(mHitMutex);
         owned=mWbMap.open || mHitMap.open || mEditMap.active ||
               std::any_of(mBtnPointer.begin(),mBtnPointer.end(),[](int p){return p>=0;});}
        releaseAllButtons(); return owned;
    }
    if(pointerId<0 || !std::isfinite(x) || !std::isfinite(y)) return false;
    if(masked==0) releaseAllButtons();
    struct Stamp {RefitTouchAction& action; uint64_t epoch; ~Stamp(){action.inputEpoch=epoch;}};
    Stamp stamp{outAction,mInputEpoch.load(std::memory_order_acquire)};

    LayoutCallback pendingCb;
    HudLayoutPatch pendingPatch{};
    bool fireCb = false;
    bool commitCb = false;
    bool consumedEdit = false;

    {
        std::lock_guard lock(mHitMutex);
        if (mEditMap.active) {
            if (masked == 0 || masked == 5) {
                if (mEditPointer < 0) {
                    const float pad = 10.0f;
                    EditDragTarget tgt = EditDragTarget::None;
                    int hitBtn = -1;
                    if (mEditMap.doneBtn.contains(x, y, pad)) tgt = EditDragTarget::DoneBtn;
                    else if (mEditMap.resetBtn.contains(x, y, pad)) tgt = EditDragTarget::ResetBtn;
                    else if (mEditMap.btnScaleMinus.contains(x, y, pad)) tgt = EditDragTarget::BtnScaleMinus;
                    else if (mEditMap.btnScalePlus.contains(x, y, pad)) tgt = EditDragTarget::BtnScalePlus;
                    else if (mEditMap.btnAlphaMinus.contains(x, y, pad)) tgt = EditDragTarget::BtnAlphaMinus;
                    else if (mEditMap.btnAlphaPlus.contains(x, y, pad)) tgt = EditDragTarget::BtnAlphaPlus;
                    else if (mEditMap.ammoAlphaMinus.contains(x, y, pad)) tgt = EditDragTarget::AmmoAlphaMinus;
                    else if (mEditMap.ammoAlphaPlus.contains(x, y, pad)) tgt = EditDragTarget::AmmoAlphaPlus;
                    else if (mEditMap.refitAlphaMinus.contains(x, y, pad)) tgt = EditDragTarget::RefitAlphaMinus;
                    else if (mEditMap.refitAlphaPlus.contains(x, y, pad)) tgt = EditDragTarget::RefitAlphaPlus;
                    else if (mEditMap.ammoResize.contains(x, y, pad + 6.0f)) tgt = EditDragTarget::AmmoResize;
                    else if (mEditMap.refitResize.contains(x, y, pad + 6.0f)) tgt = EditDragTarget::RefitResize;
                    else {
                        for (int bi = kTouchBtnCount - 1; bi >= 0; --bi) {
                            if (mEditMap.btnBoxes[static_cast<size_t>(bi)].contains(x, y, 6.0f)) {
                                tgt = EditDragTarget::BtnMove;
                                hitBtn = bi;
                                break;
                            }
                        }
                        if (tgt == EditDragTarget::None) {
                            if (mEditMap.ammoBox.contains(x, y, 6.0f)) tgt = EditDragTarget::AmmoMove;
                            else if (mEditMap.refitBox.contains(x, y, 6.0f)) tgt = EditDragTarget::RefitMove;
                        }
                    }

                    if (tgt != EditDragTarget::None) {
                        mEditPointer = pointerId;
                        mEditTarget = tgt;
                        mEditBtnIdx = hitBtn;
                        mEditStartX = x;
                        mEditStartY = y;
                        mEditPending = mEditMap.cur;
                        if (tgt == EditDragTarget::AmmoMove || tgt == EditDragTarget::AmmoResize) {
                            mEditOrigBoxX = mEditMap.ammoBox.x;
                            mEditOrigBoxY = mEditMap.ammoBox.y;
                            mEditOrigScale = mEditMap.cur.ammoScale;
                        } else if (tgt == EditDragTarget::RefitMove || tgt == EditDragTarget::RefitResize) {
                            mEditOrigBoxX = mEditMap.refitBox.x;
                            mEditOrigBoxY = mEditMap.refitBox.y;
                            mEditOrigScale = mEditMap.cur.refitScale;
                        } else if (tgt == EditDragTarget::BtnMove && hitBtn >= 0 && hitBtn < kTouchBtnCount) {
                            mEditOrigBoxX = mEditMap.btnBoxes[static_cast<size_t>(hitBtn)].x;
                            mEditOrigBoxY = mEditMap.btnBoxes[static_cast<size_t>(hitBtn)].y;
                        }
                        consumedEdit = true;
                    }
                }
            } else if (pointerId == mEditPointer && mEditTarget != EditDragTarget::None) {
                consumedEdit = true;
                const float sw = std::max(64.0f, mEditMap.surfW);
                const float sh = std::max(64.0f, mEditMap.surfH);
                const float dx = x - mEditStartX;
                const float dy = y - mEditStartY;

                if (masked == 2  ) {
                    if (mEditTarget == EditDragTarget::AmmoMove) {
                        const float availW = std::max(1.0f, sw - mEditMap.ammoBox.w);
                        const float availH = std::max(1.0f, sh - mEditMap.ammoBox.h);
                        mEditPending.ammoX = std::clamp((mEditOrigBoxX + dx) / availW, 0.0f, 1.0f);
                        mEditPending.ammoY = std::clamp((mEditOrigBoxY + dy) / availH, 0.0f, 1.0f);
                        fireCb = true;
                        pendingPatch = mEditPending;
                        pendingCb = mLayoutCb;
                    } else if (mEditTarget == EditDragTarget::AmmoResize) {
                        const float delta = (dx + dy) * 0.0032f;
                        mEditPending.ammoScale = std::clamp(mEditOrigScale + delta, 0.50f, 1.80f);
                        fireCb = true;
                        pendingPatch = mEditPending;
                        pendingCb = mLayoutCb;
                    } else if (mEditTarget == EditDragTarget::RefitMove) {
                        const float availW = std::max(1.0f, sw - mEditMap.refitBox.w);
                        const float availH = std::max(1.0f, sh - mEditMap.refitBox.h);
                        mEditPending.refitX = std::clamp((mEditOrigBoxX + dx) / availW, 0.0f, 1.0f);
                        mEditPending.refitY = std::clamp((mEditOrigBoxY + dy) / availH, 0.0f, 1.0f);
                        fireCb = true;
                        pendingPatch = mEditPending;
                        pendingCb = mLayoutCb;
                    } else if (mEditTarget == EditDragTarget::RefitResize) {
                        const float delta = (dx + dy) * 0.0026f;
                        mEditPending.refitScale = std::clamp(mEditOrigScale + delta, 0.60f, 1.50f);
                        fireCb = true;
                        pendingPatch = mEditPending;
                        pendingCb = mLayoutCb;
                    } else if (mEditTarget == EditDragTarget::BtnMove && mEditBtnIdx >= 0 && mEditBtnIdx < kTouchBtnCount) {
                        const auto& br = mEditMap.btnBoxes[static_cast<size_t>(mEditBtnIdx)];
                        const float availW = std::max(1.0f, sw - br.w);
                        const float availH = std::max(1.0f, sh - br.h);
                        mEditPending.btnX[static_cast<size_t>(mEditBtnIdx)] = std::clamp((mEditOrigBoxX + dx) / availW, 0.0f, 1.0f);
                        mEditPending.btnY[static_cast<size_t>(mEditBtnIdx)] = std::clamp((mEditOrigBoxY + dy) / availH, 0.0f, 1.0f);
                        fireCb = true;
                        pendingPatch = mEditPending;
                        pendingCb = mLayoutCb;
                    }
                } else if (masked == 1 || masked == 6 || masked == 3) {
                    const bool isTap = (masked != 3) && std::hypot(dx, dy) <= 44.0f;
                    if (mEditTarget == EditDragTarget::DoneBtn && isTap) {
                        mEditPending.exitEditMode = true;
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::ResetBtn && isTap) {
                        mEditPending.resetAll = true;
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::BtnScaleMinus && isTap) {
                        mEditPending.buttonScale = std::clamp(mEditPending.buttonScale - 0.10f, 0.60f, 1.60f);
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::BtnScalePlus && isTap) {
                        mEditPending.buttonScale = std::clamp(mEditPending.buttonScale + 0.10f, 0.60f, 1.60f);
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::BtnAlphaMinus && isTap) {
                        mEditPending.buttonOpacity = std::clamp(mEditPending.buttonOpacity - 0.10f, 0.15f, 1.00f);
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::BtnAlphaPlus && isTap) {
                        mEditPending.buttonOpacity = std::clamp(mEditPending.buttonOpacity + 0.10f, 0.15f, 1.00f);
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::AmmoAlphaMinus && isTap) {
                        mEditPending.ammoOpacity = std::clamp(mEditPending.ammoOpacity - 0.10f, 0.15f, 1.00f);
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::AmmoAlphaPlus && isTap) {
                        mEditPending.ammoOpacity = std::clamp(mEditPending.ammoOpacity + 0.10f, 0.15f, 1.00f);
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::RefitAlphaMinus && isTap) {
                        mEditPending.refitOpacity = std::clamp(mEditPending.refitOpacity - 0.10f, 0.20f, 1.00f);
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::RefitAlphaPlus && isTap) {
                        mEditPending.refitOpacity = std::clamp(mEditPending.refitOpacity + 0.10f, 0.20f, 1.00f);
                        fireCb = true; commitCb = true;
                    } else if (mEditTarget == EditDragTarget::AmmoMove || mEditTarget == EditDragTarget::AmmoResize ||
                               mEditTarget == EditDragTarget::RefitMove || mEditTarget == EditDragTarget::RefitResize ||
                               mEditTarget == EditDragTarget::BtnMove) {
                        fireCb = true; commitCb = true;
                    }
                    pendingPatch = mEditPending;
                    pendingCb = mLayoutCb;
                    mEditPointer = -1;
                    mEditTarget = EditDragTarget::None;
                    mEditBtnIdx = -1;
                }
            }
            if (consumedEdit) {

            } else {
                return false;
            }
        }
    }

    if (consumedEdit) {
        if (fireCb && pendingCb) pendingCb(pendingPatch, commitCb);
        return true;
    }

    LookCallback pendingLookCb;
    float lookPitch = 0.0f, lookYaw = 0.0f;
    bool btnConsumed = false;
    bool handledByModal = false;

    {
        std::lock_guard lock(mHitMutex);

        if (mWbMap.open) {
            handledByModal = true;
            auto wbHit = [&](float px, float py) -> RefitTouchAction {
                const float pad = 5.0f;
                if (mWbMap.closeBtn.contains(px, py, pad + 4.0f)) {
                    return {RefitTouchActionKind::WbClose, -1, 0, {}};
                }
                if (mWbMap.craftBtn.contains(px, py, pad)) {
                    return {RefitTouchActionKind::WbCraft, -1, 0, {}};
                }
                if (mWbMap.zoomInBtn.contains(px, py, pad + 3.0f)) {
                    return {RefitTouchActionKind::WbZoomIn, -1, 0, {}};
                }
                if (mWbMap.zoomOutBtn.contains(px, py, pad + 3.0f)) {
                    return {RefitTouchActionKind::WbZoomOut, -1, 0, {}};
                }
                if (mWbMap.zoomResetBtn.contains(px, py, pad + 3.0f)) {
                    return {RefitTouchActionKind::WbZoomReset, -1, 0, {}};
                }
                if (mWbMap.hasBatch && mWbMap.batchMinusBtn.contains(px, py, pad + 2.0f)) {
                    return {RefitTouchActionKind::WbBatchMinus, -1, 0, {}};
                }
                if (mWbMap.hasBatch && mWbMap.batchPlusBtn.contains(px, py, pad + 2.0f)) {
                    return {RefitTouchActionKind::WbBatchPlus, -1, 0, {}};
                }
                if (mWbMap.infoBtn.contains(px, py, pad + 3.0f)) {
                    return {RefitTouchActionKind::WbToggleInfo, -1, 0, {}};
                }
                if (mWbMap.tabPrevBtn.contains(px, py, pad)) {
                    return {RefitTouchActionKind::WbTabPrev, -1, 0, {}};
                }
                if (mWbMap.tabNextBtn.contains(px, py, pad)) {
                    return {RefitTouchActionKind::WbTabNext, -1, 0, {}};
                }
                for (const auto& t : mWbMap.tabs) {
                    if (t.rect.contains(px, py, 3.0f)) {
                        return {RefitTouchActionKind::WbSelectTab, t.tabIdx, 0, {}};
                    }
                }
                if (mWbMap.scrollUpBtn.contains(px, py, pad + 4.0f)) {
                    return {RefitTouchActionKind::WbScrollUp, -1, 0, {}};
                }
                if (mWbMap.scrollDownBtn.contains(px, py, pad + 4.0f)) {
                    return {RefitTouchActionKind::WbScrollDown, -1, 0, {}};
                }
                for (const auto& r : mWbMap.rows) {
                    if (r.rect.contains(px, py, 2.0f)) {
                        return {RefitTouchActionKind::WbSelectRecipe, r.filteredIdx, 0, {}};
                    }
                }
                if (!mWbMap.frameBounds.contains(px, py, 14.0f)) {
                    return {RefitTouchActionKind::WbClose, -1, 0, {}};
                }
                return {};
            };

            if (masked == 0 || masked == 5) {
                if (mWbPointer < 0) {
                    mWbPointer = pointerId;
                    mWbDragged = false;
                    mWbDownX = x;
                    mWbDownY = y;
                    mWbDownInList = mWbMap.listBounds.contains(x, y, 8.0f);
                }
                btnConsumed = true;
            } else if (pointerId == mWbPointer) {
                if (masked == 2) {
                    if (mWbDownInList && std::fabs(y - mWbDownY) >= 34.0f) {
                        mWbDragged = true;
                        if (y < mWbDownY) outAction = {RefitTouchActionKind::WbScrollDown, 1, 0, {}};
                        else outAction = {RefitTouchActionKind::WbScrollUp, 1, 0, {}};
                        mWbDownY = y;
                    }
                } else if (masked == 1 || masked == 6) {
                    const float dist = std::hypot(x - mWbDownX, y - mWbDownY);
                    if (!mWbDragged && dist <= 40.0f) {
                        outAction = wbHit(x, y);
                        if (outAction.kind == RefitTouchActionKind::None) {
                            outAction = wbHit(mWbDownX, mWbDownY);
                        }
                    }
                    mWbPointer = -1;
                    mWbDownInList = false;
                } else if (masked == 3) {
                    mWbPointer = -1;
                    mWbDownInList = false;
                }
                btnConsumed = true;
            } else {
                btnConsumed = true;
            }
        } else {

            auto eraseWorldPtr = [&](int pid) {
                mWorldPointers.erase(std::remove(mWorldPointers.begin(), mWorldPointers.end(), pid), mWorldPointers.end());
                if (pid == mCamPointer) mCamPointer = -1;
            };
            auto anyBtnHeld = [&]() {
                for (int p : mBtnPointer) if (p >= 0) return true;
                return false;
            };

            if (masked == 0 || masked == 5) {
                int hitBtn = -1;
                for (int i = 0; i < kTouchBtnCount; ++i) {
                    if (!mBtnMap.visible[static_cast<size_t>(i)]) continue;
                    if (mBtnPointer[static_cast<size_t>(i)] >= 0) continue;
                    if (mBtnMap.rects[static_cast<size_t>(i)].contains(x, y, 4.0f)) {
                        hitBtn = i;
                        break;
                    }
                }
                if (hitBtn >= 0) {
                    bool otherHeld = false;
                    for (int j = 0; j < kTouchBtnCount; ++j) {
                        if (j != hitBtn && mBtnPointer[static_cast<size_t>(j)] >= 0) { otherHeld = true; break; }
                    }
                    if (otherHeld) {
                        __android_log_print(ANDROID_LOG_INFO, "TACZ",
                            "[MT] down grabbed tacz btn=%d @%.0f,%.0f while another tacz btn held "
                            "(if this was a vanilla button spot, the layout overlaps a tacz rect)",
                            hitBtn, x, y);
                    }
                    mBtnPointer[static_cast<size_t>(hitBtn)] = pointerId;
                    mBtnPressed[static_cast<size_t>(hitBtn)] = true;
                    queueButtonEventLocked(hitBtn, true);
                    if (hitBtn == 0) { mFireLastX = x; mFireLastY = y; }
                    mBtnDragLastX[static_cast<size_t>(hitBtn)] = x;
                    mBtnDragLastY[static_cast<size_t>(hitBtn)] = y;
                    mBtnLastX = x;
                    mBtnLastY = y;
                    btnConsumed = true;
                    handledByModal = true;
                }
            } else if (masked == 1 || masked == 6) {
                for (int i = 0; i < kTouchBtnCount; ++i) {
                    if (mBtnPointer[static_cast<size_t>(i)] == pointerId) {
                        mBtnPointer[static_cast<size_t>(i)] = -1;
                        mBtnPressed[static_cast<size_t>(i)] = false;
                        queueButtonEventLocked(i, false);
                        btnConsumed = true;
                        handledByModal = true;
                        break;
                    }
                }
                if (!handledByModal) eraseWorldPtr(pointerId);
            } else if (masked == 3) {
                for (int i = 0; i < kTouchBtnCount; ++i) {
                    if (mBtnPointer[static_cast<size_t>(i)] >= 0 || mBtnPressed[static_cast<size_t>(i)]) {
                        mBtnPointer[static_cast<size_t>(i)] = -1;
                        mBtnPressed[static_cast<size_t>(i)] = false;
                        queueButtonEventLocked(i, false);
                    }
                }
                mWorldPointers.clear();
                mCamPointer = -1;
            } else if (masked == 2) {

                if (pointerId == mBtnPointer[0] && mBtnDrag[0] && !mHitMap.open) {
                    const float dx = x - mFireLastX, dy = y - mFireLastY;
                    mFireLastX = x; mFireLastY = y;
                    if (std::isfinite(dx) && std::isfinite(dy)) {
                        const float scale = 180.0f / std::max(320.0f, mFireSurfaceW) * mBtnDragSens[0];
                        lookPitch = std::clamp(-dy * scale, -25.0f, 25.0f);
                        lookYaw = std::clamp(dx * scale, -25.0f, 25.0f);
                        pendingLookCb = mLookCb;
                    }

                    btnConsumed = false;
                    handledByModal = true;
                }

                else if (mBtnPointer[0] >= 0 && pointerId == mBtnPointer[0]) {
                    btnConsumed = false;
                    handledByModal = true;
                } else {
                    int bi = -1;
                    for (int i = 0; i < kTouchBtnCount; ++i) {
                        if (mBtnPointer[static_cast<size_t>(i)] == pointerId) { bi = i; break; }
                    }
                    if (bi >= 0 && mBtnDrag[static_cast<size_t>(bi)] && !mHitMap.open &&
                        (mCamPointer < 0 || mCamPointer == pointerId)) {

                        const size_t ui = static_cast<size_t>(bi);
                        const float dx = x - mBtnDragLastX[ui], dy = y - mBtnDragLastY[ui];
                        mBtnDragLastX[ui] = x;
                        mBtnDragLastY[ui] = y;
                        mBtnLastX = x;
                        mBtnLastY = y;
                        if (std::isfinite(dx) && std::isfinite(dy)) {
                            const float scale = 180.0f / std::max(320.0f, mFireSurfaceW) * mBtnDragSens[ui];
                            lookPitch = std::clamp(-dy * scale, -25.0f, 25.0f);
                            lookYaw = std::clamp(dx * scale, -25.0f, 25.0f);
                            pendingLookCb = mLookCb;
                        }
                        btnConsumed = false;
                        handledByModal = true;
                    } else if (bi >= 0 && !mBtnDrag[static_cast<size_t>(bi)]) {

                        mBtnLastX = x;
                        mBtnLastY = y;
                        btnConsumed = false;
                        handledByModal = true;
                    } else if (anyBtnHeld() && !mDownConsumed) {

                        btnConsumed = false;
                        handledByModal = true;
                        if (bi >= 0 && mCamPointer < 0 &&
                                   !mBtnMap.rects[static_cast<size_t>(bi)].contains(x, y, 6.0f)) {

                            const float dx = x - mBtnLastX, dy = y - mBtnLastY;
                            if (std::isfinite(dx) && std::isfinite(dy)) {
                                const float scale = 180.0f / std::max(320.0f, mFireSurfaceW) * mFireDragSensitivity;
                                lookPitch = std::clamp(-dy * scale, -25.0f, 25.0f);
                                lookYaw = std::clamp(dx * scale, -25.0f, 25.0f);
                                pendingLookCb = mLookCb;
                            }
                        }
                        if (bi >= 0) { mBtnLastX = x; mBtnLastY = y; }
                    }
                }
            }

            if (!handledByModal) {
                if (!mHitMap.open) {
                    mActivePointer = -1;
                    mDownConsumed = false;
                    if (masked == 0 || masked == 5) {
                        if (std::find(mWorldPointers.begin(), mWorldPointers.end(), pointerId) == mWorldPointers.end()) {
                            mWorldPointers.push_back(pointerId);
                        }

                        if (x > mFireSurfaceW * 0.45f) {
                            mCamPointer = pointerId;
                            mWorldLastX = x;
                            mWorldLastY = y;
                        }
                        if (anyBtnHeld()) {
                            __android_log_print(ANDROID_LOG_INFO, "TACZ",
                                "[MT] vanilla down pid=%d @%.0f,%.0f passed while tacz held (cam=%d)",
                                pointerId, x, y, (x > mFireSurfaceW * 0.45f) ? 1 : 0);
                        }
                    }
                    handledByModal = true;
                    btnConsumed = false;
                }
            }
        }
    }

    if (pendingLookCb) pendingLookCb(lookPitch, lookYaw);
    drainButtonEvents();

    {
        int heldMask = 0;
        for (int i = 0; i < kTouchBtnCount; ++i) {
            if (mBtnPointer[static_cast<size_t>(i)] >= 0) heldMask |= (1 << i);
        }
        static int kTouchLogBase = 20;
        static int kTouchLogHeld = 60;
        const bool downUp = (masked == 0 || masked == 5 || masked == 1 || masked == 6);
        bool doLog = false;
        if (downUp && heldMask != 0 && kTouchLogHeld > 0) {
            --kTouchLogHeld;
            doLog = true;
        } else if (kTouchLogBase > 0) {
            --kTouchLogBase;
            doLog = true;
        }
        if (doLog) {
            __android_log_print(ANDROID_LOG_INFO, "TaczTouch",
                                "dispatch masked=%d pid=%d pos=(%.0f,%.0f) held=%#x cam=%d consumed=%d modal=%d",
                                masked, pointerId, x, y, heldMask, mCamPointer,
                                btnConsumed ? 1 : 0, handledByModal ? 1 : 0);
        }
    }
    if (handledByModal) {
        return btnConsumed;
    }

    std::lock_guard lock(mHitMutex);
    auto hitTest = [&](float px, float py) -> RefitTouchAction {
        const float pad = 6.0f;
        if (mHitMap.closeBtn.contains(px, py, pad)) {
            return {RefitTouchActionKind::Close, -1, mHitMap.perPage, {}};
        }
        if (mHitMap.hasUnloadGun && mHitMap.unloadGunBtn.contains(px, py, pad)) {
            return {RefitTouchActionKind::UnloadGun, -1, mHitMap.perPage, {}};
        }
        if (mHitMap.hasStatsBtn && mHitMap.statsBtn.contains(px, py, pad)) {
            return {RefitTouchActionKind::ToggleStats, -1, mHitMap.perPage, {}};
        }
        if (mHitMap.hasUnload && mHitMap.unloadBtn.contains(px, py, pad + 4.0f)) {
            return {RefitTouchActionKind::UnloadSlot, mHitMap.selectedSlot, mHitMap.perPage, {}};
        }
        for (int i = 0; i < 6; ++i) {
            if (mHitMap.slots[static_cast<size_t>(i)].contains(px, py, 2.0f)) {
                return {RefitTouchActionKind::SelectSlot, i, mHitMap.perPage, {}};
            }
        }
        if (mHitMap.hasPageUp && mHitMap.pageUpBtn.contains(px, py, pad)) {
            return {RefitTouchActionKind::PageUp, mHitMap.selectedSlot, mHitMap.perPage, {}};
        }
        if (mHitMap.hasPageDown && mHitMap.pageDownBtn.contains(px, py, pad)) {
            return {RefitTouchActionKind::PageDown, mHitMap.selectedSlot, mHitMap.perPage, {}};
        }
        for (const auto& e : mHitMap.entries) {
            if (e.rect.contains(px, py, 2.0f)) {
                return {RefitTouchActionKind::EquipEntry, mHitMap.selectedSlot, mHitMap.perPage, e.attId};
            }
        }
        return {};
    };

    if (masked == 0   || masked == 5  ) {
        const auto h = hitTest(x, y);
        const bool inList = (mHitMap.selectedSlot >= 0 && mHitMap.listBounds.contains(x, y, 8.0f));
        if (h.kind != RefitTouchActionKind::None || inList) {
            mActivePointer = pointerId;
            mDownX = x;
            mDownY = y;
            mDownConsumed = true;
            mDownInList = inList;
            return true;
        }
        return false;
    }

    if (mDownConsumed && pointerId == mActivePointer) {
        if (masked == 2  ) {
            return true;
        }
        if (masked == 1   || masked == 6  ) {
            const float dx = x - mDownX;
            const float dy = y - mDownY;
            const float dist = std::hypot(dx, dy);
            if (mDownInList && std::fabs(dy) > 48.0f && std::fabs(dy) > std::fabs(dx) * 1.4f) {

                if (dy < 0.0f && mHitMap.hasPageDown) {
                    outAction = {RefitTouchActionKind::PageDown, mHitMap.selectedSlot, mHitMap.perPage, {}};
                } else if (dy > 0.0f && mHitMap.hasPageUp) {
                    outAction = {RefitTouchActionKind::PageUp, mHitMap.selectedSlot, mHitMap.perPage, {}};
                }
            } else if (dist <= 40.0f) {

                outAction = hitTest(x, y);
                if (outAction.kind == RefitTouchActionKind::None) {
                    outAction = hitTest(mDownX, mDownY);
                }
            }
            mActivePointer = -1;
            mDownConsumed = false;
            mDownInList = false;
            return true;
        }
        if (masked == 3  ) {
            mActivePointer = -1;
            mDownConsumed = false;
            mDownInList = false;
            return true;
        }
    }

    return false;
}

void HudOverlay::render(const HudSnapshot& snap, bool force, bool allowDraw) {
    std::lock_guard renderLock(mRenderMutex);
    if(mInputEpoch.load(std::memory_order_relaxed)!=snap.inputEpoch) {
        releaseAllButtons();
        mInputEpoch.store(0,std::memory_order_release);
        force=true;
    }
    const auto surf = pl::modmenu::getHudSurfaceSize();
    const bool hasSurf = (surf.width > 64.0f && surf.height > 64.0f);
    const float sw = hasSurf ? surf.width : 1280.0f;
    const float sh = hasSurf ? surf.height : 720.0f;

    float gsPreview = 2.5f;
    UiRect ammoBoxPreview{};
    computeAmmoBoxRect(sw, sh, snap.ammoHudScale, snap.ammoHudX, snap.ammoHudY, gsPreview, ammoBoxPreview);
    const auto refitLayPreview = buildRefitPixelLayout(sw, sh, snap.refitHudScale, snap.refitHudX, snap.refitHudY);
    const auto btnBoxesPreview = computeTouchBtnRects(sw, sh, snap.btnScale, snap.btnX, snap.btnY);
    if (hasSurf) {
        submitNativeEditorBoxes(sw, sh, ammoBoxPreview, refitLayPreview.panelBounds, btnBoxesPreview);
    }

    const bool inLauncherEditor = snap.launcherHudEditor && hasSurf;

    if (!allowDraw && !snap.hudEditMode && !inLauncherEditor) {
        clear();
        return;
    }

    const bool allowBtnsForState = snap.showButtons && hasSurf &&
                                   (inLauncherEditor || !snap.autoHideButtons || !snap.bridgeActive || snap.holdingGun);
    const bool hasFeedbackAnim = snap.killVisible || (snap.hitMarkerAlpha > 0.005f);

    if (!snap.shouldRenderHud() && !allowBtnsForState && !hasFeedbackAnim && !inLauncherEditor) {
        clear();
        return;
    }

    uint8_t pressedMask = 0;
    {
        std::lock_guard lock(mHitMutex);
        for (int i = 0; i < kTouchBtnCount; ++i) {
            if (mBtnPressed[static_cast<size_t>(i)]) pressedMask |= static_cast<uint8_t>(1u << i);
        }
    }

    const bool sizeChanged = hasSurf && (std::fabs(surf.width - mLastSurfW) > 1.0f || std::fabs(surf.height - mLastSurfH) > 1.0f);
    const bool editorChanged = (inLauncherEditor != mLastLauncherHudEditor);

    if (!force && !sizeChanged && !editorChanged && !hasFeedbackAnim && mHadCommands &&
        snap.revision == mLastRevision && pressedMask == mLastPressedMask) {
        return;
    }
    mLastRevision = snap.revision;
    mLastPressedMask = pressedMask;
    mLastLauncherHudEditor = inLauncherEditor;
    if (hasSurf) {
        mLastSurfW = surf.width;
        mLastSurfH = surf.height;
    }

    std::vector<pl::modmenu::DrawCommand> cmds;
    cmds.reserve(160);

    auto emitKillAndHitFeedback = [&]() {
        const float cx = hasSurf ? (sw * 0.5f) : centerAnchor(0.0f);
        const float cy = hasSurf ? (sh * 0.5f) : centerAnchor(0.0f);
        if (snap.hitMarkerEnable && snap.hitMarkerAlpha > 0.005f) {
            const uint8_t ha = static_cast<uint8_t>(std::clamp(snap.hitMarkerAlpha, 0.0f, 1.0f) * 245.0f);

            const float sz = std::clamp(sh * 0.044f, 22.0f, 38.0f) + (snap.hitMarkerOffset - 4.0f) * 2.4f;
            const char* hmId = snap.hitMarkerRed ? "tacz.ui.hit_marker_red" : "tacz.ui.hit_marker";
            cmds.push_back(makeImage(cx - sz * 0.5f + 1.0f, cy - sz * 0.5f + 1.0f, sz, sz, hmId, withAlpha(0x000000u, static_cast<uint8_t>(ha * 0.45f))));
            cmds.push_back(makeImage(cx - sz * 0.5f, cy - sz * 0.5f, sz, sz, hmId, withAlpha(0xFFFFFFu, ha)));
        }
        if (snap.killVisible && !snap.killText.empty() && snap.killAlpha > 0.01f) {
            const uint8_t ka = static_cast<uint8_t>(std::clamp(snap.killAlpha, 0.0f, 1.0f) * 255.0f);
            const float basePx = std::clamp(sh * 0.032f, 16.0f, 26.0f);
            const float fontPx = basePx * std::clamp(snap.killPopScale, 1.0f, 1.30f);

            const float ky = hasSurf ? (sh * 0.775f) : bottomAnchor(sh * 0.225f);
            const float shdOff = std::max(1.4f, fontPx * 0.085f);
            cmds.push_back(makeText(cx + shdOff, ky + shdOff, snap.killText, fontPx,
                                    withAlpha(0x000000u, static_cast<uint8_t>(ka * 0.78f)), -2.0f));
            cmds.push_back(makeText(cx, ky, snap.killText, fontPx, withAlpha(snap.killRgb24, ka), -2.0f));
        }
    };

    auto emitTouchButtons = [&](uint8_t visibleMask) {
        CachedTouchBtnHitMap bm{};
        bm.rects = btnBoxesPreview;
        if (allowBtnsForState && visibleMask != 0u) {
            for (int i = 0; i < kTouchBtnCount; ++i) {
                if ((visibleMask & (1u << i)) == 0u) continue;
                bm.visible[static_cast<size_t>(i)] = true;
                const bool held = ((pressedMask & (1u << i)) != 0u) ||
                                  (i == 0 && snap.firing) ||
                                  (i == 1 && snap.aiming) ||
                                  (i == 4 && snap.inspecting) ||
                                  (i == 5 && snap.refitOpen) ||
                                  (i == 7 && snap.crawling);
                const auto& sp = kTouchBtnSpecs[static_cast<size_t>(i)];
                const auto& r = btnBoxesPreview[static_cast<size_t>(i)];

                const uint8_t alpha = static_cast<uint8_t>(std::clamp(
                    std::round(snap.btnOpacity[static_cast<size_t>(i)] * 255.0f), 25.0f, 255.0f));
                const uint32_t tint = withAlpha(0xFFFFFFu, alpha);
                cmds.push_back(makeImage(r.x, r.y, r.w, r.h, held ? sp.imgPressed : sp.imgNormal, tint));
            }
        }
        {
            std::lock_guard lock(mHitMutex);
            mBtnMap = bm;
            mFireDragLook = snap.fireDragLook;
            mFireDragSensitivity = std::isfinite(snap.fireDragSensitivity) ? std::clamp(snap.fireDragSensitivity, 0.25f, 2.0f) : 1.0f;
            mBtnDrag = snap.btnDrag;
            for (size_t i = 0; i < kTouchBtnCount; ++i) {
                mBtnDragSens[i] = std::isfinite(snap.btnDragSens[i])
                    ? std::clamp(snap.btnDragSens[i], 0.25f, 2.0f) : 1.0f;
            }
            mFireSurfaceW = sw;

            for (int i = 0; i < kTouchBtnCount; ++i) {
                if (!bm.visible[static_cast<size_t>(i)] &&
                    (mBtnPointer[static_cast<size_t>(i)] >= 0 || mBtnPressed[static_cast<size_t>(i)])) {
                    mBtnPointer[static_cast<size_t>(i)] = -1;
                    mBtnPressed[static_cast<size_t>(i)] = false;
                    queueButtonEventLocked(i, false);
                }
            }
        }
        drainButtonEvents();
    };

    if (inLauncherEditor && !snap.hudEditMode) {

        {
            const size_t refStart = cmds.size();
            for (int i = 0; i < 6; ++i) {
                const auto& r = refitLayPreview.slots[static_cast<size_t>(i)];
                cmds.push_back(makeRectFilled(r.x, r.y, r.w, r.h, (i == 0) ? 0xC8202936u : 0xA8181D24u, 0.0f));
                cmds.push_back(makeRectStroke(r.x, r.y, r.w, r.h, (i == 0) ? 0xEEFFFFFFu : 0xAAD8DEE4u, 1.3f, 0.0f));
                const int cell = model::refit::iconCell(i, true);
                const float pad = std::max(4.0f, r.w * 0.14f);
                cmds.push_back(makeImage(r.x + pad, r.y + pad, r.w - pad * 2.0f, r.h - pad * 2.0f,
                                         "tacz.ui.slot_icon." + std::to_string(cell), 0xE0FFFFFFu));
            }
            const int showRows = std::min(3, static_cast<int>(refitLayPreview.entries.size()));
            for (int r = 0; r < showRows; ++r) {
                const auto& er = refitLayPreview.entries[static_cast<size_t>(r)];
                cmds.push_back(makeRectFilled(er.x, er.y, er.w, er.h, 0x9C181D24u, 0.0f));
                cmds.push_back(makeRectStroke(er.x, er.y, er.w, er.h, 0x88B0BEC5u, 1.0f, 0.0f));
            }
            pushShadowText(cmds, refitLayPreview.panelBounds.x + 6.0f, refitLayPreview.panelBounds.y + refitLayPreview.panelBounds.h - 6.0f,
                           "ATTACHMENTS", 10.5f, 0xCC4FC3F7u, 0.0f, 1.0f);
            scaleCmdAlpha(cmds, refStart, snap.refitHudOpacity);
        }

        {
            const size_t ammoStart = cmds.size();
            const float gs = gsPreview;
            const auto gl = model::hud::layout(148.0f, 56.0f, 18.0f);
            auto ax = [&](float gx) { return ammoBoxPreview.x + gx * gs; };
            auto ay = [&](float gy) { return ammoBoxPreview.y + gy * gs; };
            if (snap.hasGun && !snap.hudImageId.empty() && snap.hudImageW > 0 && snap.hudImageH > 0) {
                const float boxW = model::hud::Layout::GunSize.x * gs;
                const float boxH = model::hud::Layout::GunSize.y * gs;
                const float asp = static_cast<float>(snap.hudImageW) / static_cast<float>(snap.hudImageH);
                float dw = boxW, dh = dw / std::max(0.25f, asp);
                if (dh > boxH) { dh = boxH; dw = dh * asp; }
                cmds.push_back(makeImage(ax(gl.gunIcon.x) + (boxW - dw), ay(gl.gunIcon.y) + (boxH - dh) * 0.5f, dw, dh, snap.hudImageId, 0xFFFFFFFFu));
            } else {
                cmds.push_back(makeRectFilled(ax(gl.gunIcon.x), ay(gl.gunIcon.y + 3.0f),
                                              model::hud::Layout::GunSize.x * gs, 7.0f * gs, 0xDDFFFFFFu, 2.0f));
            }
            cmds.push_back(makeRectFilled(ax(gl.line.x), ay(gl.line.y),
                                          std::max(1.8f, (gl.line.z - gl.line.x) * gs),
                                          (gl.line.w - gl.line.y) * gs, 0xFFFFFFFFu, 0.0f));
            const float curFontPx = 8.4f * model::hud::Layout::CurrentScale * gs;
            pushShadowText(cmds, ax(gl.current.x), ay(gl.current.y) + curFontPx * 0.84f,
                           "030", curFontPx, 0xFFFFFFFFu, 0.0f, std::max(1.4f, gs * 0.6f));
            const float resFontPx = 8.0f * model::hud::Layout::ReserveScale * gs;
            pushShadowText(cmds, ax(gl.reserve.x), ay(gl.reserve.y) + resFontPx * 0.90f,
                           "0120", resFontPx, 0xFFAAAAAAu, 0.0f, std::max(1.1f, gs * 0.45f));
            pushShadowText(cmds, ammoBoxPreview.x + 6.0f, ammoBoxPreview.y + 13.0f,
                           "AMMO HUD", 10.5f, 0xCCFFD54Fu, 0.0f, 1.0f);
            scaleCmdAlpha(cmds, ammoStart, snap.ammoHudOpacity);
        }

        for (int i = 0; i < kTouchBtnCount; ++i) {
            const auto& r = btnBoxesPreview[static_cast<size_t>(i)];
            const auto& sp = kTouchBtnSpecs[static_cast<size_t>(i)];
            const uint8_t btnA = static_cast<uint8_t>(std::clamp(
                std::round(snap.btnOpacity[static_cast<size_t>(i)] * 255.0f), 38.0f, 255.0f));
            const uint32_t btnTint = (static_cast<uint32_t>(btnA) << 24) | 0x00FFFFFFu;
            cmds.push_back(makeImage(r.x, r.y, r.w, r.h, sp.imgNormal, btnTint));
        }

        releaseAllButtons();
        {
            std::lock_guard lock(mHitMutex);
            mBtnMap.visible.fill(false);
            mHitMap.open = false;
            mEditMap.active = false;
            mWbMap.open = false;
        }
        mInputEpoch.store(snap.inputEpoch,std::memory_order_release);
        pl::modmenu::submitDrawCommands(mModuleId, cmds);
        mHadCommands = true;
        return;
    }

    if (snap.hudEditMode) {

        cmds.push_back(makeRectFilled(0.0f, 0.0f, sw, sh, 0x44000000u, 0.0f));

        const float barH = std::clamp(sh * 0.058f, 32.0f, 44.0f);
        const float barY = std::clamp(sh * 0.018f, 8.0f, 18.0f);
        const float pillW = 46.0f;
        const float doneW = 92.0f;
        const float resetW = 92.0f;
        const float gap = 8.0f;
        const float totalW = pillW * 4.0f + resetW + doneW + gap * 5.0f;
        const float cx = sw * 0.5f;
        float bx = cx - totalW * 0.5f;
        const UiRect btnScMinus{bx, barY, pillW, barH}; bx += pillW + gap;
        const UiRect btnScPlus{bx, barY, pillW, barH};  bx += pillW + gap;
        const UiRect btnAlMinus{bx, barY, pillW, barH}; bx += pillW + gap;
        const UiRect btnAlPlus{bx, barY, pillW, barH};  bx += pillW + gap;
        const UiRect resetBtn{bx, barY, resetW, barH};  bx += resetW + gap;
        const UiRect doneBtn{bx, barY, doneW, barH};

        auto drawToolPill = [&](const UiRect& r, const char* lbl, uint32_t bg, uint32_t bd, uint32_t fg) {
            cmds.push_back(makeRectFilled(r.x, r.y, r.w, r.h, bg, 6.0f));
            cmds.push_back(makeRectStroke(r.x, r.y, r.w, r.h, bd, 1.5f, 6.0f));
            pushShadowText(cmds, r.x + r.w * 0.5f, r.y + r.h * 0.66f, lbl, 11.8f, fg, -2.0f, 1.1f);
        };
        drawToolPill(btnScMinus, "BTN-", 0xDC16202Cu, 0xDD64B5F6u, 0xFFBBDEFBu);
        drawToolPill(btnScPlus,  "BTN+", 0xDC16202Cu, 0xDD64B5F6u, 0xFFBBDEFBu);
        drawToolPill(btnAlMinus, "a-",   0xDC16202Cu, 0xDD80CBC4u, 0xFFB2DFDBu);
        drawToolPill(btnAlPlus,  "a+",   0xDC16202Cu, 0xDD80CBC4u, 0xFFB2DFDBu);
        drawToolPill(resetBtn,   "RESET", 0xDC2A1F18u, 0xEEFFCC80u, 0xFFFFE0B2u);
        drawToolPill(doneBtn,    "DONE",  0xDC11301Fu, 0xEE69F0AEu, 0xFFB9F6CAu);

        char hintBuf[128];
        std::snprintf(hintBuf, sizeof(hintBuf),
                      "DRAG ANY BUTTON OR PANEL  |  BTNS %.2fx %d%%  |  TAP CORNER <> TO RESIZE",
                      snap.buttonScale, static_cast<int>(std::round(snap.buttonOpacity * 100.0f)));
        pushShadowText(cmds, cx, barY + barH + 16.0f, hintBuf,
                       std::clamp(sh * 0.016f, 9.5f, 12.0f), 0xE6FFFFFFu, -2.0f, 1.1f);

        auto drawEditControls = [&](const UiRect& box, const char* name, float sc, float op,
                                    uint32_t borderCol, uint32_t fillCol,
                                    UiRect& outResize, UiRect& outMinus, UiRect& outPlus) {
            cmds.push_back(makeRectFilled(box.x, box.y, box.w, box.h, fillCol, 4.0f));
            cmds.push_back(makeRectStroke(box.x, box.y, box.w, box.h, borderCol, 2.2f, 4.0f));

            const float pillH = 26.0f;
            const float pillW = 30.0f;
            const float topBarY = (box.y >= pillH + 6.0f) ? (box.y - pillH - 4.0f) : (box.y + 4.0f);
            outMinus = {box.x, topBarY, pillW, pillH};
            outPlus = {box.x + pillW + 4.0f, topBarY, pillW, pillH};

            cmds.push_back(makeRectFilled(outMinus.x, outMinus.y, outMinus.w, outMinus.h, 0xDC161B22u, 4.0f));
            cmds.push_back(makeRectStroke(outMinus.x, outMinus.y, outMinus.w, outMinus.h, borderCol, 1.3f, 4.0f));
            pushShadowText(cmds, outMinus.x + pillW * 0.5f, outMinus.y + pillH * 0.70f, "-a", 11.5f, 0xFFFFFFFFu, -2.0f, 1.0f);

            cmds.push_back(makeRectFilled(outPlus.x, outPlus.y, outPlus.w, outPlus.h, 0xDC161B22u, 4.0f));
            cmds.push_back(makeRectStroke(outPlus.x, outPlus.y, outPlus.w, outPlus.h, borderCol, 1.3f, 4.0f));
            pushShadowText(cmds, outPlus.x + pillW * 0.5f, outPlus.y + pillH * 0.70f, "+a", 11.5f, 0xFFFFFFFFu, -2.0f, 1.0f);

            char lbl[64];
            std::snprintf(lbl, sizeof(lbl), "%s  %.2fx · %d%%", name, sc, static_cast<int>(std::round(op * 100.0f)));
            pushShadowText(cmds, outPlus.x + pillW + 8.0f, topBarY + pillH * 0.70f, lbl, 11.5f, borderCol, 0.0f, 1.1f);

            const float grip = 28.0f;
            outResize = {box.x + box.w - grip, box.y + box.h - grip, grip, grip};
            cmds.push_back(makeRectFilled(outResize.x, outResize.y, grip, grip, borderCol, 3.0f));
            cmds.push_back(makeRectStroke(outResize.x, outResize.y, grip, grip, 0xFF0B0E12u, 1.4f, 3.0f));
            pushShadowText(cmds, outResize.x + grip * 0.5f, outResize.y + grip * 0.70f, "<>", 11.0f, 0xFF0B0E12u, -2.0f, 0.0f);
        };

        {
            const size_t refStart = cmds.size();
            for (int i = 0; i < 6; ++i) {
                const auto& r = refitLayPreview.slots[static_cast<size_t>(i)];
                cmds.push_back(makeRectFilled(r.x, r.y, r.w, r.h, (i == 0) ? 0xD8202936u : 0xB8181D24u, 0.0f));
                cmds.push_back(makeRectStroke(r.x, r.y, r.w, r.h, (i == 0) ? 0xFFFFFFFFu : 0xB8D8DEE4u, (i == 0) ? 2.0f : 1.2f, 0.0f));
                const int cell = model::refit::iconCell(i, true);
                const float pad = std::max(4.0f, r.w * 0.14f);
                cmds.push_back(makeImage(r.x + pad, r.y + pad, r.w - pad * 2.0f, r.h - pad * 2.0f,
                                         "tacz.ui.slot_icon." + std::to_string(cell), 0xE6FFFFFFu));
            }
            const int showRows = std::min(3, static_cast<int>(refitLayPreview.entries.size()));
            for (int r = 0; r < showRows; ++r) {
                const auto& er = refitLayPreview.entries[static_cast<size_t>(r)];
                cmds.push_back(makeRectFilled(er.x, er.y, er.w, er.h, 0xB8181D24u, 0.0f));
                cmds.push_back(makeRectStroke(er.x, er.y, er.w, er.h, 0x99B0BEC5u, 1.1f, 0.0f));
            }
            scaleCmdAlpha(cmds, refStart, snap.refitHudOpacity);
        }

        {
            const size_t ammoStart = cmds.size();
            const float gs = gsPreview;
            const auto gl = model::hud::layout(148.0f, 56.0f, 18.0f);
            auto ax = [&](float gx) { return ammoBoxPreview.x + gx * gs; };
            auto ay = [&](float gy) { return ammoBoxPreview.y + gy * gs; };
            if (snap.hasGun && !snap.hudImageId.empty() && snap.hudImageW > 0 && snap.hudImageH > 0) {
                const float boxW = model::hud::Layout::GunSize.x * gs;
                const float boxH = model::hud::Layout::GunSize.y * gs;
                const float asp = static_cast<float>(snap.hudImageW) / static_cast<float>(snap.hudImageH);
                float dw = boxW, dh = dw / std::max(0.25f, asp);
                if (dh > boxH) { dh = boxH; dw = dh * asp; }
                cmds.push_back(makeImage(ax(gl.gunIcon.x) + (boxW - dw), ay(gl.gunIcon.y) + (boxH - dh) * 0.5f, dw, dh, snap.hudImageId, 0xFFFFFFFFu));
            } else {
                cmds.push_back(makeRectFilled(ax(gl.gunIcon.x), ay(gl.gunIcon.y + 3.0f),
                                              model::hud::Layout::GunSize.x * gs, 7.0f * gs, 0xDDFFFFFFu, 2.0f));
            }
            cmds.push_back(makeRectFilled(ax(gl.line.x), ay(gl.line.y),
                                          std::max(1.8f, (gl.line.z - gl.line.x) * gs),
                                          (gl.line.w - gl.line.y) * gs, 0xFFFFFFFFu, 0.0f));
            const float curFontPx = 8.4f * model::hud::Layout::CurrentScale * gs;
            pushShadowText(cmds, ax(gl.current.x), ay(gl.current.y) + curFontPx * 0.84f,
                           "030", curFontPx, 0xFFFFFFFFu, 0.0f, std::max(1.4f, gs * 0.6f));
            const float resFontPx = 8.0f * model::hud::Layout::ReserveScale * gs;
            pushShadowText(cmds, ax(gl.reserve.x), ay(gl.reserve.y) + resFontPx * 0.90f,
                           "0120", resFontPx, 0xFFAAAAAAu, 0.0f, std::max(1.1f, gs * 0.45f));
            scaleCmdAlpha(cmds, ammoStart, snap.ammoHudOpacity);
        }

        static constexpr const char* kShortBtnLabels[kTouchBtnCount] = {
            "FIRE", "ADS", "RLD", "MODE", "INSP", "REFIT", "MELEE", "PRONE"
        };
        for (int i = 0; i < kTouchBtnCount; ++i) {
            const auto& br = btnBoxesPreview[static_cast<size_t>(i)];
            const auto& sp = kTouchBtnSpecs[static_cast<size_t>(i)];
            const uint8_t perA = static_cast<uint8_t>(std::clamp(
                std::round(snap.btnOpacity[static_cast<size_t>(i)] * 255.0f), 38.0f, 255.0f));
            const uint32_t perTint = (static_cast<uint32_t>(perA) << 24) | 0x00FFFFFFu;
            cmds.push_back(makeImage(br.x, br.y, br.w, br.h, sp.imgNormal, perTint));
            cmds.push_back(makeRectStroke(br.x - 1.5f, br.y - 1.5f, br.w + 3.0f, br.h + 3.0f, 0xEE4AE0A0u, 2.0f, 4.0f));
            pushShadowText(cmds, br.x + br.w * 0.5f, br.y - 4.0f,
                           kShortBtnLabels[i], 9.5f, 0xFF69F0AEu, -2.0f, 0.9f);
        }

        CachedEditHitMap em{};
        em.active = true;
        em.surfW = sw;
        em.surfH = sh;
        em.ammoBox = ammoBoxPreview;
        em.refitBox = refitLayPreview.panelBounds;
        em.btnBoxes = btnBoxesPreview;
        em.btnScaleMinus = btnScMinus;
        em.btnScalePlus = btnScPlus;
        em.btnAlphaMinus = btnAlMinus;
        em.btnAlphaPlus = btnAlPlus;
        em.doneBtn = doneBtn;
        em.resetBtn = resetBtn;
        em.cur.ammoX = snap.ammoHudX;
        em.cur.ammoY = snap.ammoHudY;
        em.cur.ammoScale = snap.ammoHudScale;
        em.cur.ammoOpacity = snap.ammoHudOpacity;
        em.cur.refitX = snap.refitHudX;
        em.cur.refitY = snap.refitHudY;
        em.cur.refitScale = snap.refitHudScale;
        em.cur.refitOpacity = snap.refitHudOpacity;
        em.cur.buttonScale = snap.buttonScale;
        em.cur.buttonOpacity = snap.buttonOpacity;
        em.cur.btnX = snap.btnX;
        em.cur.btnY = snap.btnY;

        drawEditControls(em.refitBox, "REFIT", snap.refitHudScale, snap.refitHudOpacity,
                         0xFF4FC3F7u, 0x1F4FC3F7u, em.refitResize, em.refitAlphaMinus, em.refitAlphaPlus);
        drawEditControls(em.ammoBox, "AMMO", snap.ammoHudScale, snap.ammoHudOpacity,
                         0xFFFFD54Fu, 0x1FFFD54Fu, em.ammoResize, em.ammoAlphaMinus, em.ammoAlphaPlus);

        {
            std::lock_guard lock(mHitMutex);
            mEditMap = em;
            mHitMap.open = false;
            mBtnMap.visible.fill(false);
        }
        mInputEpoch.store(snap.inputEpoch,std::memory_order_release);
        pl::modmenu::submitDrawCommands(mModuleId, cmds);
        mHadCommands = true;
        return;
    }

    {
        std::lock_guard lock(mHitMutex);
        mEditMap.active = false;
        if (!snap.workbenchOpen) {
            mWbMap.open = false;
            mWbPointer = -1;
            mWbDownInList = false;
        }
    }

    if (snap.workbenchOpen) {

        const float topSafe = std::clamp(sh * 0.085f, 44.0f, 68.0f);
        const float botSafe = std::clamp(sh * 0.125f, 60.0f, 96.0f);
        const float availW = sw * 0.94f;
        const float availH = std::max(180.0f, sh - topSafe - botSafe);

        constexpr float kTotalW = 345.0f;
        constexpr float kTotalH = 187.0f;
        const float u = std::clamp(std::min(availW / kTotalW, availH / kTotalH), 1.35f, 4.5f);

        const float fw = kTotalW * u;
        const float fh = kTotalH * u;
        const float fx = std::floor((sw - fw) * 0.5f);
        const float fy = std::floor(topSafe + (availH - fh) * 0.5f);

        auto gx = [&](float x) { return std::floor(fx + x * u); };
        auto gy = [&](float y) { return std::floor(fy + y * u); };
        auto gs = [&](float v) { return std::ceil(v * u); };

        cmds.push_back(makeRectFilled(0.0f, 0.0f, sw, sh, 0x44000000u, 0.0f));

        CachedWorkbenchHitMap wm{};
        wm.open = true;
        wm.frameBounds = {fx, fy, fw, fh};

        auto truncStr = [](const std::string& raw, size_t maxChars) -> std::string {
            const std::string str = sanitizeModifiedUtf8(raw);
            if (utf8CodepointCount(str) <= maxChars) return str;
            if (maxChars <= 2) return str.substr(0, utf8ByteLenForCodepoints(str, maxChars));
            return str.substr(0, utf8ByteLenForCodepoints(str, maxChars - 2)) + "..";
        };

        auto drawWrappedDark = [&](float x, float y, const std::string& text, size_t cols, int maxLines, float fontSize, float lineStep, uint32_t col) {
            std::string rem = sanitizeModifiedUtf8(text);
            for (int ln = 0; ln < maxLines && !rem.empty(); ++ln) {
                while (!rem.empty() && rem.front() == ' ') rem.erase(rem.begin());
                if (rem.empty()) break;
                size_t takeBytes = utf8ByteLenForCodepoints(rem, cols);
                if (takeBytes == 0) break;
                if (takeBytes < rem.size()) {
                    size_t sp = rem.rfind(' ', takeBytes);
                    if (sp != std::string::npos && sp > 3) takeBytes = sp;
                }
                std::string chunk = rem.substr(0, takeBytes);
                if (ln == maxLines - 1 && takeBytes < rem.size()) {
                    const size_t cpLen = utf8CodepointCount(chunk);
                    if (cpLen > 2) {
                        chunk = chunk.substr(0, utf8ByteLenForCodepoints(chunk, cpLen - 2)) + "..";
                    }
                }
                cmds.push_back(makeText(x, y + ln * lineStep, chunk, fontSize, col, 0.0f));
                rem.erase(0, takeBytes);
            }
        };

        const HudSnapshot::WbRecipeInfo* selRec = nullptr;
        if (!snap.workbenchRecipes.empty()) {
            const int si = std::clamp(snap.workbenchRecipeIdx, 0, static_cast<int>(snap.workbenchRecipes.size()) - 1);
            selRec = &snap.workbenchRecipes[static_cast<size_t>(si)];
        }

        cmds.push_back(makeImage(gx(0.0f), gy(0.0f), gs(134.0f), gs(187.0f), "tacz.ui.wb_side", 0xFFFFFFFFu));

        wm.zoomInBtn = {gx(5.0f), gy(5.0f), gs(10.0f), gs(10.0f)};
        wm.zoomOutBtn = {gx(17.0f), gy(5.0f), gs(10.0f), gs(10.0f)};
        wm.zoomResetBtn = {gx(29.0f), gy(5.0f), gs(10.0f), gs(10.0f)};
        cmds.push_back(makeImage(wm.zoomInBtn.x, wm.zoomInBtn.y, wm.zoomInBtn.w, wm.zoomInBtn.h, "tacz.ui.wb_zoom_plus", 0xFFFFFFFFu));
        cmds.push_back(makeImage(wm.zoomOutBtn.x, wm.zoomOutBtn.y, wm.zoomOutBtn.w, wm.zoomOutBtn.h, "tacz.ui.wb_zoom_minus", 0xFFFFFFFFu));
        cmds.push_back(makeImage(wm.zoomResetBtn.x, wm.zoomResetBtn.y, wm.zoomResetBtn.w, wm.zoomResetBtn.h, "tacz.ui.wb_zoom_reset", 0xFFFFFFFFu));

        cmds.push_back(makeText(gx(130.0f), gy(12.2f), "Preview", std::max(8.5f, 5.4f * u), 0xFF555555u, -1.0f));

        const float pvX = gx(5.0f), pvY = gy(18.0f), pvW = gs(124.0f), pvH = gs(95.0f);
        cmds.push_back(makeRectFilled(pvX, pvY, pvW, pvH, 0xFF23252Au, 0.0f));
        if (selRec && !selRec->iconImageId.empty()) {
            const float zMul = std::clamp(static_cast<float>(snap.workbenchPreviewScale) / 70.0f, 0.45f, 1.38f);
            const float pad = 6.0f * u;
            const float maxIw = pvW - pad * 2.0f;
            const float maxIh = pvH - pad * 2.0f;
            float baseW = (snap.workbenchKind == "gun") ? (maxIw * 0.84f) : (std::min(maxIw, maxIh) * 0.68f);
            float baseH = (snap.workbenchKind == "gun") ? (baseW * 0.50f) : baseW;
            const float drawW = std::min(maxIw, baseW * zMul);
            const float drawH = std::min(maxIh, baseH * zMul);
            cmds.push_back(makeImage(
                pvX + (pvW - drawW) * 0.5f,
                pvY + (pvH - drawH) * 0.5f,
                drawW, drawH,
                selRec->iconImageId,
                0xFFFFFFFFu
            ));
        }

        if (selRec) {
            pushShadowText(cmds, pvX + 4.0f * u, pvY + pvH - 3.5f * u,
                           truncStr(selRec->name, 20), std::max(8.0f, 4.9f * u), 0xFFFFFFFFu, 0.0f, 0.9f);
            if (snap.isCreative) {
                pushShadowText(cmds, pvX + pvW - 3.5f * u, pvY + 8.5f * u,
                               "CREATIVE", std::max(7.0f, 3.8f * u), 0xAA80DEEAu, -1.0f, 0.7f);
            }
        }

        const float infoFont = std::max(7.6f, 4.35f * u);
        const float infoTitleFont = std::max(8.5f, 5.2f * u);
        const float infoStep = std::max(8.2f, 6.4f * u);
        if (snap.workbenchShowInfo && selRec) {
            cmds.push_back(makeText(gx(6.0f), gy(129.0f), truncStr(selRec->name, 19), infoTitleFont, 0xFF333333u, 0.0f));
            cmds.push_back(makeText(gx(6.0f), gy(137.0f), truncStr(selRec->subtitle, 24), infoFont, 0xFF555555u, 0.0f));
            if (snap.workbenchKind == "gun" && selRec->damage > 0.0f) {
                char st1[48], st2[48];
                std::snprintf(st1, sizeof(st1), "DMG: %.1f   RPM: %d", selRec->damage, selRec->rpm);
                std::snprintf(st2, sizeof(st2), "MAG: %d   ADS: %.2fs", selRec->mag, selRec->adsSec);
                cmds.push_back(makeText(gx(6.0f), gy(147.0f), st1, infoFont, 0xFF444444u, 0.0f));
                cmds.push_back(makeText(gx(6.0f), gy(155.0f), st2, infoFont, 0xFF444444u, 0.0f));
            }
            if (!selRec->desc.empty()) {
                drawWrappedDark(gx(6.0f), gy(164.0f), selRec->desc, 22, 2, infoFont * 0.92f, infoStep, 0xFF555555u);
            }
        } else {
            const std::string pName = snap.workbenchPackName.empty() ? "TaCZ Default Pack" : snap.workbenchPackName;
            cmds.push_back(makeText(gx(6.0f), gy(129.5f), truncStr(pName, 19), infoTitleFont, 0xFF3A3A3Au, 0.0f));
            if (!snap.workbenchPackVersion.empty()) {
                cmds.push_back(makeText(gx(128.0f), gy(129.5f), "v" + snap.workbenchPackVersion, infoFont * 0.92f, 0xFF666666u, -1.0f));
            }
            const std::string pDesc = snap.workbenchPackDesc.empty() ? "Default official TaCZ gun pack." : snap.workbenchPackDesc;
            drawWrappedDark(gx(6.0f), gy(139.0f), pDesc, 26, 2, infoFont * 0.92f, infoStep * 0.95f, 0xFF555555u);
            if (!snap.workbenchPackLicense.empty()) {
                cmds.push_back(makeText(gx(6.0f), gy(157.0f), truncStr("License: " + snap.workbenchPackLicense, 24), infoFont * 0.88f, 0xFF555555u, 0.0f));
            }
            if (!snap.workbenchPackAuthors.empty()) {
                cmds.push_back(makeText(gx(6.0f), gy(165.5f), truncStr("Author: " + snap.workbenchPackAuthors, 22), infoFont * 0.88f, 0xFF555555u, 0.0f));
            }
            if (!snap.workbenchPackDate.empty()) {
                cmds.push_back(makeText(gx(6.0f), gy(174.0f), truncStr("Date: " + snap.workbenchPackDate, 20), infoFont * 0.88f, 0xFF555555u, 0.0f));
            }
        }

        wm.infoBtn = {gx(112.0f), gy(164.0f), gs(18.0f), gs(18.0f)};
        cmds.push_back(makeImage(wm.infoBtn.x, wm.infoBtn.y, wm.infoBtn.w, wm.infoBtn.h,
                                 snap.workbenchShowInfo ? "tacz.ui.wb_info_on" : "tacz.ui.wb_info", 0xFFFFFFFFu));

        constexpr int kTabsPerPage = 7;
        const int tabCount = static_cast<int>(snap.workbenchTabs.size());
        const int maxTabPage = std::max(0, (tabCount - 1) / kTabsPerPage);
        const int curTabPage = std::clamp(snap.workbenchTabPage, 0, maxTabPage);
        const int firstTab = curTabPage * kTabsPerPage;
        const int safeSelTab = tabCount > 0 ? std::clamp(snap.workbenchTabIdx, 0, tabCount - 1) : 0;

        wm.tabPrevBtn = {gx(136.0f), gy(4.0f), gs(18.0f), gs(20.0f)};
        wm.tabNextBtn = {gx(327.0f), gy(4.0f), gs(18.0f), gs(20.0f)};
        if (tabCount > kTabsPerPage) {
            cmds.push_back(makeImage(wm.tabPrevBtn.x, wm.tabPrevBtn.y, wm.tabPrevBtn.w, wm.tabPrevBtn.h,
                                     curTabPage > 0 ? "tacz.ui.wb_arr_l_on" : "tacz.ui.wb_arr_l",
                                     curTabPage > 0 ? 0xFFFFFFFFu : 0xAA999999u));
            cmds.push_back(makeImage(wm.tabNextBtn.x, wm.tabNextBtn.y, wm.tabNextBtn.w, wm.tabNextBtn.h,
                                     curTabPage < maxTabPage ? "tacz.ui.wb_arr_r_on" : "tacz.ui.wb_arr_r",
                                     curTabPage < maxTabPage ? 0xFFFFFFFFu : 0xAA999999u));
        } else {
            cmds.push_back(makeImage(wm.tabPrevBtn.x, wm.tabPrevBtn.y, wm.tabPrevBtn.w, wm.tabPrevBtn.h, "tacz.ui.wb_arr_l", 0x88999999u));
            cmds.push_back(makeImage(wm.tabNextBtn.x, wm.tabNextBtn.y, wm.tabNextBtn.w, wm.tabNextBtn.h, "tacz.ui.wb_arr_r", 0x88999999u));
        }

        auto drawTab = [&](int slotI, int tabIdx, bool selected) {
            const float tx = gx(157.0f + 24.0f * static_cast<float>(slotI));
            const float ty = gy(selected ? 2.0f : 3.0f);
            const float tw = gs(24.0f);
            const float th = gs(25.0f);
            cmds.push_back(makeImage(tx, ty, tw, th,
                                     selected ? "tacz.ui.wb_tab_sel" : "tacz.ui.wb_tab",
                                     0xFFFFFFFFu));
            const auto& ti = snap.workbenchTabs[static_cast<size_t>(tabIdx)];
            if (!ti.iconImageId.empty()) {
                if (snap.workbenchKind == "gun") {
                    const float iw = gs(18.0f);
                    const float ih = gs(9.5f);
                    cmds.push_back(makeImage(tx + (tw - iw) * 0.5f, ty + (th - ih) * 0.5f + 0.5f * u,
                                             iw, ih, ti.iconImageId, 0xFFFFFFFFu));
                } else {
                    const float isz = gs(15.0f);
                    cmds.push_back(makeImage(tx + (tw - isz) * 0.5f, ty + gs(4.5f),
                                             isz, isz, ti.iconImageId, 0xFFFFFFFFu));
                }
            } else {
                cmds.push_back(makeText(tx + tw * 0.5f, ty + th * 0.62f,
                                        ti.label, std::max(7.0f, 3.8f * u), 0xFF333333u, -2.0f));
            }
        };

        for (int i = 0; i < kTabsPerPage; ++i) {
            const int ti = firstTab + i;
            if (ti >= tabCount) break;
            const float tx = gx(157.0f + 24.0f * static_cast<float>(i));
            wm.tabs.push_back({{tx, gy(2.0f), gs(24.0f), gs(25.0f)}, ti});
            if (ti != safeSelTab) drawTab(i, ti, false);
        }

        cmds.push_back(makeImage(gx(136.0f), gy(27.0f), gs(208.0f), gs(160.0f), "tacz.ui.wb_main", 0xFFFFFFFFu));

        if (safeSelTab >= firstTab && safeSelTab < firstTab + kTabsPerPage && safeSelTab < tabCount) {
            drawTab(safeSelTab - firstTab, safeSelTab, true);
        }

        std::string tabTitle = snap.workbenchTitle;
        if (tabCount > 0) {
            tabTitle = snap.workbenchTabs[static_cast<size_t>(safeSelTab)].fullName;
        }
        cmds.push_back(makeText(gx(150.0f), gy(39.2f), truncStr(tabTitle, 24),
                                std::max(9.0f, 5.8f * u), 0xFF555555u, 0.0f));

        wm.closeBtn = {gx(330.0f), gy(30.5f), gs(10.5f), gs(10.5f)};
        cmds.push_back(makeRectFilled(wm.closeBtn.x, wm.closeBtn.y, wm.closeBtn.w, wm.closeBtn.h, 0x33000000u, 1.5f));
        cmds.push_back(makeText(wm.closeBtn.x + wm.closeBtn.w * 0.5f, wm.closeBtn.y + wm.closeBtn.h * 0.77f,
                                "x", std::max(8.5f, 5.4f * u), 0xFF444444u, -2.0f));

        constexpr int kRowsVisible = 6;
        const int totalRecs = static_cast<int>(snap.workbenchRecipes.size());
        const int firstRow = std::clamp(snap.workbenchScroll, 0, std::max(0, totalRecs - kRowsVisible));
        const bool canUp = (firstRow > 0);
        const bool canDn = (firstRow + kRowsVisible < totalRecs);

        wm.scrollUpBtn = {gx(143.0f), gy(56.0f), gs(96.0f), gs(6.0f)};
        wm.scrollDownBtn = {gx(143.0f), gy(171.0f), gs(96.0f), gs(6.0f)};
        wm.listBounds = {gx(142.0f), gy(64.0f), gs(98.0f), gs(104.0f)};

        cmds.push_back(makeImage(wm.scrollUpBtn.x, wm.scrollUpBtn.y, wm.scrollUpBtn.w, wm.scrollUpBtn.h,
                                 canUp ? "tacz.ui.wb_up_on" : "tacz.ui.wb_up",
                                 canUp ? 0xFFFFFFFFu : 0xAA999999u));
        cmds.push_back(makeImage(wm.scrollDownBtn.x, wm.scrollDownBtn.y, wm.scrollDownBtn.w, wm.scrollDownBtn.h,
                                 canDn ? "tacz.ui.wb_dn_on" : "tacz.ui.wb_dn",
                                 canDn ? 0xFFFFFFFFu : 0xAA999999u));

        for (int i = 0; i < kRowsVisible; ++i) {
            const int ri = firstRow + i;
            if (ri >= totalRecs) break;
            const auto& rec = snap.workbenchRecipes[static_cast<size_t>(ri)];
            const bool isSel = (ri == snap.workbenchRecipeIdx);
            const float rowY = 66.0f + 17.0f * static_cast<float>(i);
            const UiRect hitR{gx(144.0f), gy(rowY), gs(94.0f), gs(16.0f)};
            wm.rows.push_back({hitR, ri});

            if (isSel) {
                cmds.push_back(makeImage(gx(143.0f), gy(rowY - 1.0f), gs(96.0f), gs(18.0f),
                                         "tacz.ui.wb_row_sel", 0xFFFFFFFFu));
            } else {
                cmds.push_back(makeImage(hitR.x, hitR.y, hitR.w, hitR.h,
                                         "tacz.ui.wb_row", 0xFFFFFFFFu));
            }

            if (!rec.iconImageId.empty()) {
                if (snap.workbenchKind == "gun") {
                    const float iw = gs(16.0f);
                    const float ih = gs(8.5f);
                    cmds.push_back(makeImage(gx(145.5f), gy(rowY) + (hitR.h - ih) * 0.5f,
                                             iw, ih, rec.iconImageId, 0xFFFFFFFFu));
                } else {
                    const float isz = gs(13.5f);
                    cmds.push_back(makeImage(gx(146.0f), gy(rowY) + (hitR.h - isz) * 0.5f,
                                             isz, isz, rec.iconImageId, 0xFFFFFFFFu));
                }
            }
            pushShadowText(cmds, gx(164.0f), gy(rowY + 11.2f),
                           truncStr(rec.name, 14), std::max(8.0f, 4.9f * u),
                           rec.craftable ? 0xFFFFFFFFu : 0xFFFFB4B4u, 0.0f, 0.85f);
        }

        cmds.push_back(makeText(gx(254.0f), gy(57.2f), "Ingredient",
                                std::max(8.5f, 5.2f * u), 0xFF555555u, 0.0f));

        if (selRec) {
            const int maxMats = std::min<int>(12, static_cast<int>(selRec->ingredients.size()));
            for (int mi = 0; mi < maxMats; ++mi) {
                const auto& ing = selRec->ingredients[static_cast<size_t>(mi)];
                const int col = mi / 6;
                const int row = mi % 6;
                const float cx = 254.0f + 45.0f * static_cast<float>(col);
                const float cy = 62.0f + 17.0f * static_cast<float>(row);

                if (!ing.iconImageId.empty()) {
                    cmds.push_back(makeImage(gx(cx), gy(cy), gs(15.0f), gs(15.0f),
                                             ing.iconImageId, 0xFFFFFFFFu));
                }
                char qBuf[24];
                if (snap.isCreative) {
                    std::snprintf(qBuf, sizeof(qBuf), "%d/\xE2\x88\x9E", ing.need);
                } else {
                    std::snprintf(qBuf, sizeof(qBuf), "%d/%d", ing.need, ing.have);
                }
                const uint32_t qCol = (snap.isCreative || ing.enough) ? 0xFFFFFFFFu : 0xFFFF3333u;
                pushShadowText(cmds, gx(cx + 16.5f), gy(cy + 12.2f),
                               qBuf, std::max(7.6f, 4.5f * u), qCol, 0.0f, 0.85f);
            }

            char cBuf[28];
            std::snprintf(cBuf, sizeof(cBuf), "Count: %d", selRec->count * snap.workbenchBatch);
            cmds.push_back(makeText(gx(254.0f), gy(150.0f), cBuf,
                                    std::max(8.2f, 4.9f * u), 0xFF555555u, 0.0f));
        }

        wm.hasBatch = (snap.workbenchBatchMax > 1);
        if (wm.hasBatch) {
            wm.batchMinusBtn = {gx(314.0f), gy(141.5f), gs(10.0f), gs(10.0f)};
            wm.batchPlusBtn = {gx(326.0f), gy(141.5f), gs(10.0f), gs(10.0f)};
            cmds.push_back(makeImage(wm.batchMinusBtn.x, wm.batchMinusBtn.y, wm.batchMinusBtn.w, wm.batchMinusBtn.h,
                                     "tacz.ui.wb_zoom_minus", snap.workbenchBatch > 1 ? 0xFFFFFFFFu : 0x88999999u));
            cmds.push_back(makeImage(wm.batchPlusBtn.x, wm.batchPlusBtn.y, wm.batchPlusBtn.w, wm.batchPlusBtn.h,
                                     "tacz.ui.wb_zoom_plus", snap.workbenchBatch < snap.workbenchBatchMax ? 0xFFFFFFFFu : 0x88999999u));
        }

        const bool canCraft = (selRec != nullptr && selRec->craftable);
        wm.craftBtn = {gx(289.0f), gy(162.0f), gs(48.0f), gs(18.0f)};
        cmds.push_back(makeImage(wm.craftBtn.x, wm.craftBtn.y, wm.craftBtn.w, wm.craftBtn.h,
                                 canCraft ? "tacz.ui.wb_craft" : "tacz.ui.wb_craft_on",
                                 canCraft ? 0xFFFFFFFFu : 0xAA888888u));
        pushShadowText(cmds, wm.craftBtn.x + wm.craftBtn.w * 0.5f, wm.craftBtn.y + wm.craftBtn.h * 0.68f,
                       "Craft", std::max(8.8f, 5.2f * u),
                       canCraft ? 0xFFFFFFFFu : 0xFFAAAAAAu, -2.0f, 0.9f);

        if (!snap.workbenchNotice.empty()) {
            const float tw = std::min(sw * 0.60f, gs(176.0f));
            const float th = std::max(22.0f, gs(14.0f));
            const float tx = fx + (fw - tw) * 0.5f;
            const float ty = std::min(sh - th - 6.0f, fy + fh + 6.0f);
            cmds.push_back(makeRectFilled(tx, ty, tw, th,
                                          snap.workbenchNoticeOk ? 0xDD112B18u : 0xDD381214u, 4.0f));
            cmds.push_back(makeRectStroke(tx, ty, tw, th,
                                          snap.workbenchNoticeOk ? 0xFF55FF55u : 0xFFFF5555u, 1.4f, 4.0f));
            pushShadowText(cmds, tx + tw * 0.5f, ty + th * 0.68f,
                           truncStr(snap.workbenchNotice, 34), std::max(9.0f, 5.0f * u),
                           snap.workbenchNoticeOk ? 0xFFB9F6CAu : 0xFFFFCDD2u, -2.0f, 0.9f);
        }

        emitTouchButtons(0u);

        {
            std::lock_guard lock(mHitMutex);
            mWbMap = std::move(wm);
            mHitMap.open = false;
        }
        mInputEpoch.store(snap.inputEpoch,std::memory_order_release);
        pl::modmenu::submitDrawCommands(mModuleId, cmds);
        mHadCommands = true;
        return;
    }

    if (!snap.hasGun || !snap.shouldRenderHud()) {
        if (allowBtnsForState || hasFeedbackAnim) {
            emitKillAndHitFeedback();
            if (allowBtnsForState) {
                emitTouchButtons(0xFFu);
            } else {
                releaseAllButtons();
                std::lock_guard lock(mHitMutex);
                mBtnMap.visible.fill(false);
            }
            {
                std::lock_guard lock(mHitMutex);
                mHitMap.open = false;
            }
            mInputEpoch.store(snap.inputEpoch,std::memory_order_release);
            pl::modmenu::submitDrawCommands(mModuleId, cmds);
            mHadCommands = true;
            return;
        }
        clear();
        return;
    }

    if (snap.refitOpen) {
        const auto lay = refitLayPreview;
        const size_t refitCmdStart = cmds.size();

        CachedRefitHitMap hm;
        hm.open = true;
        hm.surfW = sw;
        hm.surfH = sh;
        hm.selectedSlot = snap.refitSlot;
        hm.perPage = lay.perPage;
        hm.closeBtn = lay.closeBtn;
        hm.slots = lay.slots;
        hm.listBounds = lay.listBounds;

        cmds.push_back(makeRectFilled(lay.closeBtn.x, lay.closeBtn.y, lay.closeBtn.w, lay.closeBtn.h, 0xAA0D1117u, 6.0f));
        cmds.push_back(makeRectStroke(lay.closeBtn.x, lay.closeBtn.y, lay.closeBtn.w, lay.closeBtn.h, 0xCCFFFFFFu, 1.4f, 6.0f));
        pushShadowText(
            cmds,
            lay.closeBtn.x + lay.closeBtn.w * 0.5f,
            lay.closeBtn.y + lay.closeBtn.h * 0.68f,
            "X  DONE",
            std::clamp(lay.closeBtn.h * 0.40f, 12.0f, 16.5f),
            0xFFFFFFFFu,
            -2.0f,
            1.2f
        );

        if (!snap.inventoryFeed) {
            const int loadedTotal = snap.ammo + (snap.hasBulletInBarrel ? 1 : 0);
            const bool canUnload = loadedTotal > 0 && !snap.reloading;
            const float uw = std::max(lay.closeBtn.w * 0.96f, 84.0f);
            hm.hasUnloadGun = true;
            hm.unloadGunBtn = {lay.closeBtn.x + lay.closeBtn.w + 8.0f, lay.closeBtn.y, uw, lay.closeBtn.h};
            cmds.push_back(makeRectFilled(hm.unloadGunBtn.x, hm.unloadGunBtn.y, hm.unloadGunBtn.w, hm.unloadGunBtn.h,
                                          canUnload ? 0xAA261B0Du : 0x660D1117u, 6.0f));
            cmds.push_back(makeRectStroke(hm.unloadGunBtn.x, hm.unloadGunBtn.y, hm.unloadGunBtn.w, hm.unloadGunBtn.h,
                                          canUnload ? 0xDDFFCC66u : 0x55889098u, 1.3f, 6.0f));
            pushShadowText(
                cmds,
                hm.unloadGunBtn.x + hm.unloadGunBtn.w * 0.5f,
                hm.unloadGunBtn.y + hm.unloadGunBtn.h * 0.68f,
                "UNLOAD",
                std::clamp(lay.closeBtn.h * 0.37f, 11.0f, 15.0f),
                canUnload ? 0xFFFFE082u : 0x8899A2ACu,
                -2.0f,
                1.1f
            );
        }

        if (snap.diagram.valid) {
            const float stX = hm.hasUnloadGun
                ? (hm.unloadGunBtn.x + hm.unloadGunBtn.w + 8.0f)
                : (lay.closeBtn.x + lay.closeBtn.w + 8.0f);
            const float stW = std::max(lay.closeBtn.w * 0.88f, 78.0f);
            hm.hasStatsBtn = true;
            hm.statsBtn = {stX, lay.closeBtn.y, stW, lay.closeBtn.h};
            const bool open = snap.refitShowStats;
            cmds.push_back(makeRectFilled(hm.statsBtn.x, hm.statsBtn.y, hm.statsBtn.w, hm.statsBtn.h,
                                          open ? 0xCC112A38u : 0xAA0D1117u, 6.0f));
            cmds.push_back(makeRectStroke(hm.statsBtn.x, hm.statsBtn.y, hm.statsBtn.w, hm.statsBtn.h,
                                          open ? 0xEE4FC3F7u : 0xAA90A4AEu, 1.3f, 6.0f));
            pushShadowText(
                cmds,
                hm.statsBtn.x + hm.statsBtn.w * 0.5f,
                hm.statsBtn.y + hm.statsBtn.h * 0.68f,
                open ? "STATS ^" : "STATS v",
                std::clamp(lay.closeBtn.h * 0.36f, 10.5f, 14.5f),
                open ? 0xFF81D4FAu : 0xFFE0E6EDu,
                -2.0f,
                1.1f
            );

            if (open) {
                const auto& d = snap.diagram;
                const float px = lay.closeBtn.x;
                const float py = lay.closeBtn.y + lay.closeBtn.h + 8.0f;
                const float maxAllowedW = std::max(190.0f, std::min(sw * 0.40f, 345.0f));
                const float rowH = std::clamp(sh * 0.030f, 17.5f, 23.0f);
                const float fs = std::clamp(rowH * 0.53f, 9.2f, 12.2f);
                const int numRows = 11;
                const float headerH = rowH * 1.15f;
                const float ph = headerH + rowH * static_cast<float>(numRows) + 10.0f;
                const float pw = maxAllowedW;

                cmds.push_back(makeRectFilled(px, py, pw, ph, 0xCC0D1117u, 5.0f));
                cmds.push_back(makeRectStroke(px, py, pw, ph, 0xAA607D8Bu, 1.2f, 5.0f));

                char hdr[96];
                std::snprintf(hdr, sizeof(hdr), "%s  [%s]",
                              snap.gunName.empty() ? "WEAPON" : snap.gunName.c_str(),
                              snap.fireMode.c_str());
                pushShadowText(cmds, px + 8.0f, py + headerH * 0.72f, hdr, fs * 1.04f, 0xFFFFFFFFu, 0.0f, 1.0f);
                if (d.silenced) {
                    pushShadowText(cmds, px + pw - 8.0f, py + headerH * 0.72f,
                                   "SILENCED", fs * 0.90f, 0xFF69F0AEu, -1.0f, 0.9f);
                }
                cmds.push_back(makeRectFilled(px + 6.0f, py + headerH, pw - 12.0f, 1.0f, 0x55FFFFFFu, 0.0f));

                const float lblX = px + 8.0f;
                const float barX = px + pw * 0.31f;
                const float barW = pw * 0.37f;
                const float valX = px + pw - 8.0f;
                const float barH = std::max(5.0f, rowH * 0.34f);

                auto drawStatBar = [&](int rowIdx, const char* label, float baseV, float effV,
                                       float maxRef, bool higherIsBetter, const char* fmtVal,
                                       bool showDeltaPct = false) {
                    const float ry = py + headerH + 4.0f + rowIdx * rowH;
                    const float by = ry + (rowH - barH) * 0.5f;
                    pushShadowText(cmds, lblX, ry + rowH * 0.70f, label, fs * 0.92f, 0xFFCFD8DCu, 0.0f, 0.8f);

                    cmds.push_back(makeRectFilled(barX, by, barW, barH, 0x88242C36u, 1.5f));
                    const float ref = std::max(0.001f, maxRef);
                    const float baseFrac = std::clamp(baseV / ref, 0.0f, 1.0f);
                    const float effFrac = std::clamp(effV / ref, 0.0f, 1.0f);
                    const float minFrac = std::min(baseFrac, effFrac);
                    const float diff = effV - baseV;
                    const bool changed = std::fabs(diff) > (ref * 0.004f + 1e-4f);
                    const bool isBuff = higherIsBetter ? (diff > 0.0f) : (diff < 0.0f);
                    const uint32_t deltaCol = isBuff ? 0xFF55FF55u : 0xFFFF5555u;

                    if (minFrac > 0.005f) {
                        cmds.push_back(makeRectFilled(barX, by, barW * minFrac, barH, 0xFFE6EDF3u, 1.0f));
                    }
                    if (changed) {
                        const float dStart = barX + barW * minFrac;
                        const float dWidth = std::max(2.0f, barW * std::fabs(effFrac - baseFrac));
                        cmds.push_back(makeRectFilled(dStart, by, std::min(dWidth, barX + barW - dStart), barH, deltaCol, 1.0f));
                    }

                    char vbuf[48];
                    if (showDeltaPct) {
                        const int basePct = static_cast<int>(std::round(effV * 100.0f));
                        if (changed) {
                            const int pct = static_cast<int>(std::round((effV - 1.0f) * 100.0f));
                            std::snprintf(vbuf, sizeof(vbuf), "%d%% (%+d%%)", basePct, pct);
                        } else {
                            std::snprintf(vbuf, sizeof(vbuf), "%d%%", basePct);
                        }
                    } else {
                        std::snprintf(vbuf, sizeof(vbuf), fmtVal, effV);
                    }
                    pushShadowText(cmds, valX, ry + rowH * 0.70f, vbuf, fs * 0.90f,
                                   changed ? deltaCol : 0xFFE6EDF3u, -1.0f, 0.8f);
                };

                drawStatBar(0, "DAMAGE",     d.baseDamage, d.effDamage, 60.0f, true, "%.1f");
                drawStatBar(1, "RPM",        static_cast<float>(d.baseRpm), static_cast<float>(d.effRpm), 1200.0f, true, "%.0f");
                drawStatBar(2, "MAGAZINE",   static_cast<float>(d.baseMag), static_cast<float>(d.effMag), 100.0f, true, "%.0f");
                drawStatBar(3, "ADS TIME",   d.baseAds, d.effAds, 0.80f, false, "%.2fs");
                drawStatBar(4, "SPEED",      d.baseSpeed, d.effSpeed, 400.0f, true, "%.0f m/s");
                drawStatBar(5, "HIP SPREAD", d.baseSpreadHip, d.effSpreadHip, 8.0f, false, "%.2f");
                drawStatBar(6, "AIM SPREAD", d.baseSpreadAim, d.effSpreadAim, 2.5f, false, "%.2f");
                drawStatBar(7, "V-RECOIL",   1.0f, d.recoilPitchMul, 1.6f, false, "%.0f%%", true);
                drawStatBar(8, "H-RECOIL",   1.0f, d.recoilYawMul, 1.6f, false, "%.0f%%", true);
                drawStatBar(9, "HEADSHOT",   d.baseHeadshot, d.effHeadshot, 3.0f, true, "%.2fx");
                drawStatBar(10, "ARMOR IGNR", d.baseArmorIgnore * 100.0f, d.effArmorIgnore * 100.0f, 100.0f, true, "%.0f%%");
            }
        }

        for (int i = 0; i < 6; ++i) {
            const auto& sl = snap.refitSlots[static_cast<size_t>(i)];
            const auto& r = lay.slots[static_cast<size_t>(i)];
            const bool selected = (snap.refitSlot == i);
            hm.slotAllowed[static_cast<size_t>(i)] = sl.allowed;

            const float insetPx = selected ? 0.0f : std::max(2.0f, std::floor(r.w / 18.0f));
            const float fx = r.x + insetPx;
            const float fy = r.y + insetPx;
            const float fw = r.w - insetPx * 2.0f;
            const float fh = r.h - insetPx * 2.0f;

            const uint32_t bgCol = selected ? 0xD8202936u : (sl.allowed ? 0xB8181D24u : 0x8C101318u);
            cmds.push_back(makeRectFilled(fx, fy, fw, fh, bgCol, 0.0f));
            cmds.push_back(makeImage(
                fx, fy, fw, fh,
                selected ? "tacz.ui.refit_slot_full" : "tacz.ui.refit_slot_inner",
                selected ? 0xFFFFFFFFu : (sl.allowed ? 0xE6E8ECEFu : 0x709098A0u)
            ));

            const uint32_t borderCol = selected ? 0xFFFFFFFFu : (sl.installed ? 0xE0E8F5E9u : (sl.allowed ? 0xB8D8DEE4u : 0x5578828Cu));
            cmds.push_back(makeRectStroke(fx, fy, fw, fh, borderCol, selected ? 2.2f : 1.25f, 0.0f));

            if (sl.installed && !sl.iconImageId.empty()) {
                const float pad = std::max(3.0f, r.w * 0.09f);
                cmds.push_back(makeImage(r.x + pad, r.y + pad, r.w - pad * 2.0f, r.h - pad * 2.0f, sl.iconImageId, 0xFFFFFFFFu));
                if (sl.builtin) {

                    cmds.push_back(makeRectFilled(r.x + r.w - 8.0f, r.y + r.h - 8.0f, 5.0f, 5.0f, 0xCC80CBC4u, 0.0f));
                }
            } else {
                const int cell = model::refit::iconCell(i, sl.allowed);
                const float pad = std::max(5.0f, r.w * 0.14f);
                const uint32_t iconTint = sl.allowed ? (selected ? 0xFFFFFFFFu : 0xD8E2E8F0u) : 0x88889098u;
                cmds.push_back(makeImage(
                    r.x + pad, r.y + pad, r.w - pad * 2.0f, r.h - pad * 2.0f,
                    "tacz.ui.slot_icon." + std::to_string(cell),
                    iconTint
                ));
            }
        }

        if (snap.refitSlot >= 0 && snap.refitSlot < 6) {
            const auto& sel = snap.refitSlots[static_cast<size_t>(snap.refitSlot)];
            const auto& sr = lay.slots[static_cast<size_t>(snap.refitSlot)];
            const bool canUnload = sel.allowed && sel.installed && !sel.builtin;
            if (canUnload) {
                const auto& ur = lay.unloadBtns[static_cast<size_t>(snap.refitSlot)];
                hm.hasUnload = true;
                hm.unloadBtn = ur;
                cmds.push_back(makeRectFilled(ur.x, ur.y, ur.w, ur.h, 0xCC2A1214u, 2.0f));
                cmds.push_back(makeImage(ur.x, ur.y, ur.w, ur.h, "tacz.ui.refit_unload", 0xFFFFFFFFu));
                cmds.push_back(makeRectStroke(ur.x, ur.y, ur.w, ur.h, 0xCCEF9A9Au, 1.1f, 2.0f));
            }

            const float rowLeft = lay.slots[5].x;
            const float rowRight = lay.slots[0].x + lay.slots[0].w;
            const float labelX = std::clamp(sr.x + sr.w * 0.5f, rowLeft + 70.0f, rowRight - 10.0f);
            const float labelY = sr.y + sr.h + (canUnload ? (lay.unloadSize + 20.0f) : 18.0f);
            std::string title = slotDisplayTitle(snap.refitSlot);
            if (sel.installed && !sel.attName.empty()) {
                title += ": " + sel.attName;
            } else if (!sel.allowed) {
                title += ": N/A";
            } else {
                title += ": Empty";
            }
            pushShadowText(cmds, labelX, labelY, title, std::clamp(lay.slotSize * 0.23f, 11.5f, 14.5f), 0xFFFFFFFFu, -2.0f, 1.2f);

            const int total = static_cast<int>(snap.refitEntries.size());
            if (total > 0) {
                const int perPage = lay.perPage;
                const int pages = std::max(1, (total + perPage - 1) / perPage);
                const int page = std::clamp(snap.refitPage, 0, pages - 1);
                const int begin = page * perPage;
                const int rows = std::clamp(total - begin, 0, perPage);

                if (pages > 1) {
                    const bool canUp = (page > 0);
                    hm.hasPageUp = canUp;
                    hm.pageUpBtn = lay.pageUp;
                    cmds.push_back(makeRectFilled(lay.pageUp.x, lay.pageUp.y, lay.pageUp.w, lay.pageUp.h,
                                                  canUp ? 0xC01A212Au : 0x5510141Au, 2.0f));
                    cmds.push_back(makeImage(lay.pageUp.x + 3.0f, lay.pageUp.y + 1.0f,
                                             lay.pageUp.w - 6.0f, lay.pageUp.h - 2.0f,
                                             "tacz.ui.refit_page_up", canUp ? 0xFFFFFFFFu : 0x489098A0u));
                    cmds.push_back(makeRectStroke(lay.pageUp.x, lay.pageUp.y, lay.pageUp.w, lay.pageUp.h,
                                                  canUp ? 0xCCD0D8E0u : 0x40606870u, 1.0f, 2.0f));
                }

                for (int rIdx = 0; rIdx < rows; ++rIdx) {
                    const auto& e = snap.refitEntries[static_cast<size_t>(begin + rIdx)];
                    const auto& er = lay.entries[static_cast<size_t>(rIdx)];
                    hm.entries.push_back({er, e.attId});

                    const bool active = e.installed || e.builtin;
                    const bool locked = e.locked;
                    const float ip = active ? 0.0f : 2.0f;
                    const uint32_t bgCol = active
                        ? 0xE01A3328u
                        : (locked ? 0x98101216u : 0xC4162028u);
                    const uint32_t frameTint = active
                        ? 0xFFFFFFFFu
                        : (locked ? 0x60606870u : 0xE6E0E6ECu);
                    const uint32_t strokeCol = active
                        ? 0xFF69F0AEu
                        : (locked ? 0x805C6470u : (e.ownedCount > 0 ? 0xD890CAF9u : 0xA8CCD4DCu));

                    cmds.push_back(makeRectFilled(er.x + ip, er.y + ip, er.w - ip * 2.0f, er.h - ip * 2.0f,
                                                  bgCol, 0.0f));
                    cmds.push_back(makeImage(
                        er.x + ip, er.y + ip, er.w - ip * 2.0f, er.h - ip * 2.0f,
                        active ? "tacz.ui.refit_slot_full" : "tacz.ui.refit_slot_inner",
                        frameTint
                    ));
                    cmds.push_back(makeRectStroke(
                        er.x + ip, er.y + ip, er.w - ip * 2.0f, er.h - ip * 2.0f,
                        strokeCol,
                        active ? 2.1f : 1.1f,
                        0.0f
                    ));

                    if (!e.iconImageId.empty()) {
                        const float pad = std::max(3.0f, er.w * 0.09f);
                        cmds.push_back(makeImage(er.x + pad, er.y + pad, er.w - pad * 2.0f, er.h - pad * 2.0f,
                                                 e.iconImageId, locked ? 0x55889098u : 0xFFFFFFFFu));
                    } else {
                        std::string abbr = e.attName.substr(0, utf8ByteLenForCodepoints(e.attName, 4));
                        pushShadowText(cmds, er.x + er.w * 0.5f, er.y + er.h * 0.58f, abbr, 10.5f,
                                       locked ? 0x709098A0u : 0xFFFFFFFFu, -2.0f, 1.0f);
                    }

                    if (locked) {
                        const float bh = std::max(10.0f, er.h * 0.24f);
                        cmds.push_back(makeRectFilled(er.x + ip + 1.0f, er.y + er.h - ip - bh - 1.0f,
                                                      er.w - ip * 2.0f - 2.0f, bh, 0xC82A1414u, 0.0f));
                        pushShadowText(cmds, er.x + er.w * 0.5f, er.y + er.h - ip - bh * 0.22f,
                                       "LOCK", std::clamp(bh * 0.72f, 7.5f, 9.5f), 0xFFFF8A80u, -2.0f, 0.8f);
                    } else if (!snap.isCreative && snap.survivalAttLock && e.ownedCount > 0) {
                        char cBuf[16];
                        std::snprintf(cBuf, sizeof(cBuf), "x%d", std::min(e.ownedCount, 99));
                        pushShadowText(cmds, er.x + er.w - ip - 3.0f, er.y + er.h - ip - 3.0f,
                                       cBuf, std::clamp(er.h * 0.24f, 8.5f, 11.0f), 0xFF81D4FAu, -1.0f, 1.0f);
                    }

                    std::string label = e.attName;
                    if (utf8CodepointCount(label) > 22) label = label.substr(0, utf8ByteLenForCodepoints(label, 20)) + "..";
                    if (active) {
                        const float fontSz = std::clamp(lay.slotSize * 0.215f, 11.0f, 13.5f);
                        const float estW = std::min(220.0f, static_cast<float>(label.size()) * fontSz * 0.58f + 14.0f);
                        const float lx = er.x - estW - 7.0f;
                        const float ly = er.y + (er.h - 22.0f) * 0.5f;
                        cmds.push_back(makeRectFilled(lx, ly, estW, 22.0f, 0xC8101A16u, 3.0f));
                        cmds.push_back(makeRectStroke(lx, ly, estW, 22.0f, 0xCC69F0AEu, 1.0f, 3.0f));
                        pushShadowText(cmds, er.x - 13.0f, er.y + er.h * 0.5f + fontSz * 0.35f, label, fontSz, 0xFF69F0AEu, -1.0f, 1.0f);
                    } else if (locked) {
                        const float fontSz = std::clamp(lay.slotSize * 0.185f, 9.5f, 11.8f);
                        pushShadowText(cmds, er.x - 8.0f, er.y + er.h * 0.5f + fontSz * 0.34f,
                                       label, fontSz, 0x80909AA4u, -1.0f, 0.9f);
                    } else {
                        const float fontSz = std::clamp(lay.slotSize * 0.19f, 10.0f, 12.2f);
                        const uint32_t lblCol = (!snap.isCreative && snap.survivalAttLock && e.ownedCount > 0)
                            ? 0xFFE1F5FEu : 0xDCE6ECF2u;
                        pushShadowText(cmds, er.x - 8.0f, er.y + er.h * 0.5f + fontSz * 0.34f, label, fontSz, lblCol, -1.0f, 1.1f);
                    }
                }

                if (pages > 1) {
                    const bool canDown = (page + 1 < pages);
                    hm.hasPageDown = canDown;
                    hm.pageDownBtn = lay.pageDown;
                    cmds.push_back(makeRectFilled(lay.pageDown.x, lay.pageDown.y, lay.pageDown.w, lay.pageDown.h,
                                                  canDown ? 0xC01A212Au : 0x5510141Au, 2.0f));
                    cmds.push_back(makeImage(lay.pageDown.x + 3.0f, lay.pageDown.y + 1.0f,
                                             lay.pageDown.w - 6.0f, lay.pageDown.h - 2.0f,
                                             "tacz.ui.refit_page_down", canDown ? 0xFFFFFFFFu : 0x489098A0u));
                    cmds.push_back(makeRectStroke(lay.pageDown.x, lay.pageDown.y, lay.pageDown.w, lay.pageDown.h,
                                                  canDown ? 0xCCD0D8E0u : 0x40606870u, 1.0f, 2.0f));
                    char pgBuf[24];
                    std::snprintf(pgBuf, sizeof(pgBuf), "%d/%d", page + 1, pages);
                    pushShadowText(cmds, lay.pageDown.x - 8.0f, lay.pageDown.y + lay.pageDown.h * 0.72f,
                                   pgBuf, 11.0f, 0xFFD0D8E0u, -1.0f, 1.0f);
                }
            }
        }

        const float blX = lay.closeBtn.x;
        const float blY = sh - std::clamp(sh * 0.045f, 22.0f, 38.0f);
        pushShadowText(cmds, blX, blY - 22.0f, snap.gunName, std::clamp(sh * 0.028f, 15.0f, 22.0f), 0xFFFFFFFFu, 0.0f, 1.5f);
        char statLine[144];
        std::snprintf(
            statLine, sizeof(statLine),
            "DMG %.1f   RPM %d   MAG %d   ADS %.2fs   REC %.0f%%   ZOOM %.1fx%s",
            snap.damage, snap.rpm, snap.maxAmmo, snap.adsSeconds,
            snap.recoilPitchMul * 100.0f, snap.activeZoom,
            snap.silenced ? "   SILENCED" : ""
        );
        const uint32_t statCol = (snap.recoilPitchMul < 0.99f || snap.silenced || snap.maxAmmo > snap.baseMaxAmmo)
            ? 0xFFA5D6A7u : 0xFFD8DEE4u;
        pushShadowText(cmds, blX, blY, statLine, std::clamp(sh * 0.0175f, 10.5f, 13.5f), statCol, 0.0f, 1.2f);

        if (!snap.refitNotice.empty()) {
            pushShadowText(
                cmds, blX, blY + 16.0f,
                snap.refitNotice,
                std::clamp(sh * 0.0165f, 10.0f, 13.0f), 0xFFFF8A80u, 0.0f, 1.2f
            );
        } else if (snap.refitSlot < 0) {
            const char* hint = (!snap.isCreative && snap.survivalAttLock)
                ? "SURVIVAL: Tap a slot (only owned attachments can be equipped)"
                : "CREATIVE: Tap any top-right slot to customize attachments";
            const uint32_t hintCol = (!snap.isCreative && snap.survivalAttLock) ? 0xD8FFCC80u : 0xB8B8C4D0u;
            pushShadowText(
                cmds, blX, blY + 16.0f,
                hint,
                std::clamp(sh * 0.0155f, 9.5f, 12.0f), hintCol, 0.0f, 1.0f
            );
        } else if (!snap.isCreative && snap.survivalAttLock) {
            pushShadowText(
                cmds, blX, blY + 16.0f,
                "SURVIVAL  ·  OWNED ATTACHMENTS SHOWN FIRST (UNOWNED LOCKED)",
                std::clamp(sh * 0.0145f, 9.0f, 11.2f), 0xCCFFCC80u, 0.0f, 1.0f
            );
        }

        scaleCmdAlpha(cmds, refitCmdStart, snap.refitHudOpacity);

        emitTouchButtons(static_cast<uint8_t>(1u << 5));

        {
            std::lock_guard lock(mHitMutex);
            mHitMap = std::move(hm);
        }

        mInputEpoch.store(snap.inputEpoch,std::memory_order_release);
        pl::modmenu::submitDrawCommands(mModuleId, cmds);
        mHadCommands = true;
        return;
    }

    {
        std::lock_guard lock(mHitMutex);
        mHitMap.open = false;
        mActivePointer = -1;
        mDownConsumed = false;
    }

    const int curAmmo = snap.inventoryFeed
        ? snap.ammo
        : (snap.ammo + (snap.closedBolt && snap.hasBulletInBarrel ? 1 : 0));
    const int capAmmo = std::max(1, snap.maxAmmo);
    const std::string ammoStr = model::hud::ammoText(curAmmo, capAmmo, snap.ammoPercent && !snap.inventoryFeed);
    const std::string resStr = model::hud::reserveText(
        snap.reserveAmmo,
        snap.isCreative && !snap.creativeConsumeAmmo && !snap.infiniteAmmo,
        snap.infiniteAmmo,
        snap.inventoryFeed
    );
    const bool dummyAmmo = snap.infiniteAmmo || (snap.inventoryFeed && snap.creativeAmmo && !snap.creativeConsumeAmmo);
    const uint32_t curRgb = model::hud::currentColor(
        curAmmo, capAmmo, snap.inventoryFeed, dummyAmmo, snap.overheated
    );
    const uint32_t resRgb = model::hud::reserveColor(snap.inventoryFeed, snap.infiniteAmmo);
    const bool isEmpty = (curAmmo <= 0) || snap.overheated;

    const float gs = gsPreview;
    const UiRect& ammoBox = ammoBoxPreview;
    const size_t ammoCmdStart = cmds.size();

    const float unscaledCurW = static_cast<float>(ammoStr.size()) * 6.0f;
    const float hudGuiW = 148.0f;
    const float hudGuiH = 56.0f;
    const auto gl = model::hud::layout(hudGuiW, hudGuiH, unscaledCurW);

    const float rightPad = std::clamp(sw * 0.016f, 12.0f, 26.0f);
    const float bottomPad = std::clamp(sh * 0.018f, 10.0f, 24.0f);
    auto toX = [&](float gx) -> float {
        if (hasSurf) return ammoBox.x + gx * gs;
        const float fromRight = (hudGuiW - gx) * gs + rightPad;
        return rightAnchor(fromRight);
    };
    auto toY = [&](float gy) -> float {
        if (hasSurf) return ammoBox.y + gy * gs;
        const float fromBottom = (hudGuiH - gy) * gs + bottomPad;
        return bottomAnchor(fromBottom);
    };

    if (snap.hasHeat) {
        const float hx = toX(gl.gunIcon.x);
        const float hy = toY(gl.gunIcon.y - 7.5f);
        const float hw = model::hud::Layout::GunSize.x * gs;
        const float hh = 4.2f * gs;
        const int animTick = static_cast<int>(snap.revision & 0x3FFu);
        const float hp = std::clamp(snap.heatProgress, 0.0f, 1.0f);
        const uint32_t fRgb = model::heatHud::frameColor(snap.overheated, animTick);
        const uint32_t hRgb = model::heatHud::color(hp, snap.overheated, animTick);
        cmds.push_back(makeRectFilled(hx, hy, hw, hh, 0x88000000u, 0.0f));
        cmds.push_back(makeImage(hx, hy, hw, hh, "tacz.ui.heat_base", withAlpha(fRgb, 0xE6u)));
        if (hp > 0.01f) {
            cmds.push_back(makeRectFilled(hx + 1.0f, hy + 1.0f, std::max(2.0f, (hw - 2.0f) * hp), hh - 2.0f, withAlpha(hRgb, 0xFFu), 0.0f));
        }
        if (hp > 0.02f || snap.overheated) {
            const std::string hLbl = model::heatHud::label(hp, snap.overheated);
            pushShadowText(cmds, hx + hw * 0.5f, hy - 1.5f * gs, hLbl,
                           std::max(8.0f, 3.6f * gs), withAlpha(hRgb, 0xFFu), -2.0f, 1.0f);
        }
    }

    if (!snap.hudImageId.empty() && snap.hudImageW > 0 && snap.hudImageH > 0) {
        const float boxW = model::hud::Layout::GunSize.x * gs;
        const float boxH = model::hud::Layout::GunSize.y * gs;
        const float imgAspect = static_cast<float>(snap.hudImageW) / static_cast<float>(snap.hudImageH);
        float drawW = boxW;
        float drawH = drawW / std::max(0.25f, imgAspect);
        if (drawH > boxH) {
            drawH = boxH;
            drawW = drawH * imgAspect;
        }
        const float gx = toX(gl.gunIcon.x) + (boxW - drawW);
        const float gy = toY(gl.gunIcon.y) + (boxH - drawH) * 0.5f;
        const uint32_t iconTint = isEmpty ? 0xFFFF5555u : 0xFFFFFFFFu;

        cmds.push_back(makeImage(gx + 1.5f, gy + 1.5f, drawW, drawH, snap.hudImageId, 0x90000000u));
        cmds.push_back(makeImage(gx, gy, drawW, drawH, snap.hudImageId, iconTint));
    }

    if (snap.reloading) {
        const float rx = toX(gl.gunIcon.x);
        const float ry = toY(gl.gunIcon.y + model::hud::Layout::GunSize.y + 2.5f);
        const float rw = model::hud::Layout::GunSize.x * gs;
        const float rh = std::max(2.5f, 1.4f * gs);
        const float rp = std::clamp(snap.reloadProgress, 0.0f, 1.0f);
        cmds.push_back(makeRectFilled(rx, ry, rw, rh, 0x80000000u, 1.0f));
        cmds.push_back(makeRectFilled(rx, ry, rw * rp, rh, 0xFFFFFFFFu, 1.0f));
    }

    const float lx = toX(gl.line.x);
    const float ly = toY(gl.line.y);
    const float lw = std::max(1.8f, (gl.line.z - gl.line.x) * gs);
    const float lh = (gl.line.w - gl.line.y) * gs;
    cmds.push_back(makeRectFilled(lx + 1.4f, ly + 1.4f, lw, lh, 0x90000000u, 0.0f));
    cmds.push_back(makeRectFilled(lx, ly, lw, lh, 0xFFFFFFFFu, 0.0f));

    const float curFontPx = 8.4f * model::hud::Layout::CurrentScale * gs;
    const float curX = toX(gl.current.x);
    const float curBaselineY = toY(gl.current.y) + curFontPx * 0.84f;
    pushShadowText(cmds, curX, curBaselineY, ammoStr, curFontPx, withAlpha(curRgb, 255), 0.0f, std::max(1.5f, gs * 0.65f));

    const float resFontPx = 8.0f * model::hud::Layout::ReserveScale * gs;
    const float resX = toX(gl.reserve.x);
    const float resBaselineY = toY(gl.reserve.y) + resFontPx * 0.90f;
    if (!resStr.empty()) {
        pushShadowText(cmds, resX, resBaselineY, resStr, resFontPx, withAlpha(resRgb, 255), 0.0f, std::max(1.2f, gs * 0.50f));
    }

    const float modeSz = model::hud::Layout::ModeSize.x * gs;
    const float mx = toX(gl.fireMode.x);
    const float my = toY(gl.fireMode.y + 2.2f);
    const std::string modeImg = fireModeIconId(snap.fireMode);
    cmds.push_back(makeImage(mx + 1.2f, my + 1.2f, modeSz, modeSz, modeImg, 0x90000000u));
    cmds.push_back(makeImage(mx, my, modeSz, modeSz, modeImg, 0xFFFFFFFFu));

    if (!snap.ammoName.empty()) {
        std::string caliber = snap.ammoName;
        if (utf8CodepointCount(caliber) > 18) caliber = caliber.substr(0, utf8ByteLenForCodepoints(caliber, 17)) + "…";
        pushShadowText(cmds, toX(hudGuiW - 2.f), toY(hudGuiH - 1.8f), caliber, 6.8f * gs,
                       0xFFE5E9EFu, 1.f, std::max(1.f, gs * 0.45f));
    }

    scaleCmdAlpha(cmds, ammoCmdStart, snap.ammoHudOpacity);

    model::hud::CrosshairState cs{};
    cs.holding = true;
    cs.firstPerson = true;
    cs.reloading = snap.reloading;
    cs.animationHide = snap.hideCrosshair;
    cs.aim = snap.aimProgress;
    const std::string xhImg = resolveCrosshairImageId(snap.crosshairType);
    if (model::hud::crosshairVisible(cs) && snap.aimProgress < 0.45f && !xhImg.empty()) {
        const float cx = hasSurf ? (sw * 0.5f) : centerAnchor(0.0f);
        const float cy = hasSurf ? (sh * 0.5f) : centerAnchor(0.0f);
        const float kickGrow = 1.0f + std::clamp(snap.recoilKick, 0.0f, 1.5f) * 0.35f;
        const float sz = std::clamp(sh * 0.052f, 28.0f, 48.0f) * kickGrow * (1.0f - snap.aimProgress * 0.35f);
        const uint8_t alpha = static_cast<uint8_t>(std::clamp(1.0f - snap.aimProgress * 2.1f, 0.0f, 1.0f) * 230.0f);
        cmds.push_back(makeImage(cx - sz * 0.5f + 1.0f, cy - sz * 0.5f + 1.0f, sz, sz, xhImg,
                                 withAlpha(0x000000u, static_cast<uint8_t>(alpha * 0.45f))));
        cmds.push_back(makeImage(cx - sz * 0.5f, cy - sz * 0.5f, sz, sz, xhImg, withAlpha(0xFFFFFFu, alpha)));
    }

    emitKillAndHitFeedback();

    if (snap.aimProgress > 0.60f && snap.zoomCount > 1 && (snap.hasScope || snap.hasSight)) {
        char zBuf[40];
        std::snprintf(zBuf, sizeof(zBuf), "%.1fx  [%d/%d]", snap.activeZoom, snap.zoomIndex + 1, snap.zoomCount);
        const float zx = hasSurf ? (sw * 0.5f) : centerAnchor(0.0f);
        const float zy = hasSurf ? (sh * 0.80f) : bottomAnchor(sh * 0.20f);
        pushShadowText(cmds, zx, zy, zBuf, 12.5f, 0xD8E0F2FEu, -2.0f, 1.2f);
    }

    emitTouchButtons(snap.inspecting ? static_cast<uint8_t>(1u << 4) : 0xFFu);

    mInputEpoch.store(snap.inputEpoch,std::memory_order_release);
    pl::modmenu::submitDrawCommands(mModuleId, cmds);
    mHadCommands = true;
}

}
