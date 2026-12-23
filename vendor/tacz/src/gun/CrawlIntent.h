#pragma once
#include <cstdint>
#include <string>
#include <unordered_set>
#include <nlohmann/json.hpp>
#include "gun/UnloadKey.h"

namespace tacz::gun::crawlintent {

inline constexpr uint64_t entityKey(uint32_t registryId, uint32_t entityId) noexcept {
    return (uint64_t{registryId} << 32) | uint64_t{entityId};
}

// Only tighten standing/sneaking clearance to false. Never touch unblockedToCrawl
// and never turn false into true, preserving native low-ceiling safety automatically.
inline constexpr void tightenBoundingBoxRequest(bool& unblockedToStand, bool& unblockedToSneak) noexcept {
    if (unblockedToStand) unblockedToStand = false;
    if (unblockedToSneak) unblockedToSneak = false;
}

inline constexpr bool hasClientJumpInput(bool moveJumping, bool rawJumpDown, bool currentJumpDown) noexcept {
    return moveJumping || rawJumpDown || currentJumpDown;
}

inline constexpr bool hasServerJumpInput(bool jumping, bool startJumping, bool jumpDown) noexcept {
    return jumping || startJumping || jumpDown;
}

enum class OverrideMatch : uint8_t { None, Server, Client, ClientRewind };

struct OverrideMatchResult {
    OverrideMatch kind = OverrideMatch::None;
    uint32_t clientRegistryId = 0;
    bool hasServerRegistry = false;
    uint32_t serverRegistryId = 0;
    bool matched() const noexcept { return kind != OverrideMatch::None; }
};

struct OverrideRegistry {
    std::unordered_set<uint64_t> serverOverrides;
    bool hasServerRegistry = false;
    uint32_t serverRegistryId = 0;
    bool clientActive = false;
    uint32_t clientRegistryId = 0;
    uint32_t clientEntityId = 0;

    void setServerRegistry(uint32_t registryId) noexcept {
        hasServerRegistry = true;
        serverRegistryId = registryId;
    }
    void setServerOverride(uint64_t key, bool active) {
        if (active) serverOverrides.insert(key);
        else serverOverrides.erase(key);
    }
    void removeServerOverride(uint64_t key) {
        serverOverrides.erase(key);
    }
    void clearServer() {
        serverOverrides.clear();
        hasServerRegistry = false;
        serverRegistryId = 0;
    }
    void setClientOverride(uint32_t registryId, uint32_t entityId, bool active) noexcept {
        clientActive = active;
        clientRegistryId = active ? registryId : 0;
        clientEntityId = active ? entityId : 0;
    }
    void clearAll() {
        clearServer();
        setClientOverride(0, 0, false);
    }
    bool anyActive() const noexcept {
        return clientActive || !serverOverrides.empty();
    }
    OverrideMatchResult match(uint32_t registryId, uint32_t entityId, bool allowClient) const {
        if (serverOverrides.contains(entityKey(registryId, entityId))) {
            return {OverrideMatch::Server, clientRegistryId, hasServerRegistry, serverRegistryId};
        }
        if (allowClient && clientActive) {
            if (registryId == clientRegistryId && entityId == clientEntityId) {
                return {OverrideMatch::Client, clientRegistryId, hasServerRegistry, serverRegistryId};
            }
            if (registryId != clientRegistryId && (!hasServerRegistry || registryId != serverRegistryId)) {
                return {OverrideMatch::ClientRewind, clientRegistryId, hasServerRegistry, serverRegistryId};
            }
        }
        return {OverrideMatch::None, clientRegistryId, hasServerRegistry, serverRegistryId};
    }
};

struct Config {
    bool enableCrawl = true;
    bool enableCrawlWithoutGun = false;
    bool holdToCrawl = true;
    bool keyEnabled = true;
    unload::KeyBinding crawlKey{'C', 0};
    int configVersion = 2;

    std::string keyText() const { return keyEnabled ? crawlKey.text() : "Disabled"; }
};

inline constexpr bool matchesCrawlKey(unload::KeyBinding const& binding, int code, unsigned heldModifiers) noexcept {
    return code == binding.key && (heldModifiers & binding.modifiers) == binding.modifiers;
}

inline Config parseConfig(nlohmann::json const& raw) {
    Config out;
    if (!raw.is_object()) return out;
    int rawVersion = 0;
    if (auto it = raw.find("configVersion"); it != raw.end() && it->is_number_integer()) {
        rawVersion = it->get<int>();
    }
    if (auto it = raw.find("enableCrawl"); it != raw.end() && it->is_boolean()) {
        out.enableCrawl = it->get<bool>();
    }
    if (auto it = raw.find("enableCrawlWithoutGun"); it != raw.end() && it->is_boolean()) {
        out.enableCrawlWithoutGun = it->get<bool>();
    }
    if (auto it = raw.find("holdToCrawl"); it != raw.end() && it->is_boolean()) {
        out.holdToCrawl = it->get<bool>();
    }
    if (auto it = raw.find("crawlKey"); it != raw.end() && it->is_string()) {
        auto const text = it->get<std::string>();
        if (text == "Disabled") {
            out.keyEnabled = false;
            out.crawlKey = {'C', 0};
        } else if (auto parsed = unload::parseKey(text)) {
            out.keyEnabled = true;
            out.crawlKey = *parsed;
        }
    }
    bool const exactV1Defaults =
        rawVersion < 2 && out.enableCrawl && out.enableCrawlWithoutGun && !out.holdToCrawl;
    if (exactV1Defaults) {
        out.enableCrawlWithoutGun = false;
        out.holdToCrawl = true;
    }
    out.configVersion = rawVersion > 2 ? rawVersion : 2;
    return out;
}

inline void applyConfigToJson(nlohmann::json& json, Config const& cfg) {
    if (!json.is_object()) json = nlohmann::json::object();
    json["configVersion"] = cfg.configVersion;
    json["enableCrawl"] = cfg.enableCrawl;
    json["enableCrawlWithoutGun"] = cfg.enableCrawlWithoutGun;
    json["holdToCrawl"] = cfg.holdToCrawl;
    json["crawlKey"] = cfg.keyText();
}

struct Checks {
    bool enabled=true, online=true, sameScope=true, alive=true, spectator=false;
    bool riding=false, swimming=false, inWater=false, flying=false, grounded=true, sleeping=false, gliding=false, jumping=false;
    bool gunAllowed=true;
    char const* reason() const {
        if (!enabled) return "disabled";
        if (!online) return "offline";
        if (!sameScope) return "scope-changed";
        if (!alive) return "dead";
        if (spectator) return "spectator";
        if (riding) return "riding";
        if (swimming) return "swimming";
        if (inWater) return "in-water";
        if (flying) return "flying";
        if (!grounded) return "airborne";
        if (sleeping) return "sleeping";
        if (gliding) return "gliding";
        if (jumping) return "jumping";
        if (!gunAllowed) return "gun-policy";
        return "none";
    }
    bool allowed() const { return reason()[0]=='n'; }
};
struct Input {
    bool hold=false,desired=false,down=false,hasEnter=false;
    uint64_t lastEnter=0;
    void clear() { desired=down=false; }
    void resetCooldown() noexcept { hasEnter=false; lastEnter=0; }
    void resetSession() noexcept { clear(); resetCooldown(); }
    bool key(bool pressed,bool eligible,uint64_t tick) {
        bool previous=desired,edge=pressed&&!down;
        down=pressed;
        if (!eligible) desired=false;
        else if (hold ? pressed : edge) {
            bool next=hold ? pressed : !desired;
            if (!next) desired=false;
            else if (!desired && (!hasEnter || (tick>=lastEnter && tick-lastEnter>=10))) {
                desired=true; hasEnter=true; lastEnter=tick;
            }
        } else if (hold && !pressed) desired=false;
        return previous!=desired;
    }
};
struct State {
    bool desired=false, ownedIntent=false, hasEnter=false;
    uint64_t sequence=0, lastEnter=0;
    char const* accept(bool value,uint64_t seq,uint64_t tick) {
        if (!seq || seq<=sequence) return "sequence";
        sequence=seq; // Consume rejected requests as well; a retry needs a fresh sequence.
        if (value && hasEnter && (tick<lastEnter || tick-lastEnter<10)) return "cooldown";
        desired=value;
        if (value) { hasEnter=true; lastEnter=tick; }
        return "none";
    }
    bool step(Checks const& checks) noexcept {
        if (!checks.allowed()) desired=false;
        ownedIntent=desired;
        return ownedIntent;
    }
};
} // namespace tacz::gun::crawlintent
