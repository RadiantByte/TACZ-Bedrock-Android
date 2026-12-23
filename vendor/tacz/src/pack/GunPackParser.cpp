#include "pack/GunPackParser.h"

#include <cfloat>
#include <string>
#include <utility>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <charconv>
#include <regex>
#include "pack/LenientJson.h"
#include "gun/AttachmentRules.h"
#include "gun/RecoilPush.h"
#include "gun/Melee.h"

namespace tacz::pack {
namespace {

using json = nlohmann::json;

[[noreturn]] void fail(std::string_view key, std::string_view expected) {
    throw ParseError("field '" + std::string(key) + "' is not " + std::string(expected));
}

// Field readers: a missing or null field keeps the default, a wrong type fails the file
// (Gson behaviour).
void read(json const& obj, std::string_view key, bool& out) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return;
    if (it->is_boolean()) out=it->get<bool>();
    else if (it->is_string()) {
        auto s=it->get<std::string>();
        std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        out=s=="true"; // Gson TypeAdapters.BOOLEAN / Boolean.parseBoolean
    } else fail(key, "a boolean or boolean string");
}

template <class T> T numeric(json const& value,std::string_view key) {
    if (value.is_number()) return value.get<T>();
    if (!value.is_string()) fail(key,"a number or numeric string");
    try {
        auto s=value.get<std::string>();
        if constexpr (std::is_integral_v<T>) {
            // TACZ first builds a JsonElement, then deserializes its POJO. On a
            // string JsonTreeReader.nextInt uses Integer.parseInt, NOT the more
            // permissive streaming nextInt fallback through Double.parseDouble.
            size_t begin=!s.empty() && s[0]=='+' ? 1 : 0;
            if (begin && begin<s.size() && s[begin]=='-') fail(key,"an integer string");
            if (begin<s.size()) {
                T exact{};
                auto result=std::from_chars(s.data()+begin,s.data()+s.size(),exact);
                if (result.ec==std::errc{} && result.ptr==s.data()+s.size()) return exact;
            }
            fail(key,"an integer string");
        }
        // Float/Double.parseDouble accepts Java decimal/hex floating literals,
        // optional suffix and ASCII trim; reject C-only lowercase nan/inf forms.
        static std::regex const floating(R"(^[\x00-\x20]*[+-]?(NaN|Infinity|((([0-9]+(\.[0-9]*)?)|(\.[0-9]+))([eE][+-]?[0-9]+)?|0[xX]([0-9a-fA-F]+(\.[0-9a-fA-F]*)?|\.[0-9a-fA-F]+)[pP][+-]?[0-9]+)[fFdD]?)[\x00-\x20]*$)");
        if (!std::regex_match(s,floating)) fail(key,"a numeric string");
        auto last=s.find_last_not_of(" \t\r\n\f");
        if (last!=std::string::npos && std::string_view("fFdD").find(s[last])!=std::string_view::npos) s.erase(last,1);
        size_t end=0;
        long double v=std::stold(s,&end);
        while (end<s.size() && std::isspace(static_cast<unsigned char>(s[end]))) ++end;
        if (end!=s.size()) fail(key,"a numeric string");
        return static_cast<T>(v);
    } catch (std::exception const&) { fail(key,"a numeric string"); }
}

template <class T>
    requires std::is_arithmetic_v<T>
void read(json const& obj, std::string_view key, T& out) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return;
    out = numeric<T>(*it,key);
}

void read(json const& obj, std::string_view key, std::string& out) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return;
    if (it->is_string()) out=it->get<std::string>();
    else if (it->is_number() || it->is_boolean()) out=it->dump();
    else fail(key,"a primitive string");
}

ResourceId toResourceId(json const& value, std::string_view key) {
    if (!value.is_string()) fail(key, "a resource id string");
    auto id = ResourceId::parse(value.get<std::string>());
    if (!id) throw ParseError("field '" + std::string(key) + "' is not a valid resource id: " + value.get<std::string>());
    return *id;
}

void read(json const& obj, std::string_view key, std::optional<ResourceId>& out) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return;
    out = toResourceId(*it, key);
}

json const* object(json const& obj, std::string_view key) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return nullptr;
    if (!it->is_object()) fail(key, "an object");
    return &*it;
}

json const* array(json const& obj, std::string_view key) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return nullptr;
    if (!it->is_array()) fail(key, "an array");
    return &*it;
}

std::optional<std::array<float, 3>> readVector3(json const& obj, std::string_view key,
    std::optional<std::array<float, 3>> const& defaults = std::nullopt) {
    auto* values = array(obj, key);
    if (!values) return std::nullopt;
    if (values->size() < 3 && !defaults) fail(key, "an array with three numeric components");
    auto out = defaults.value_or(std::array<float, 3>{});
    for (size_t i = 0; i < std::min(out.size(), values->size()); ++i) {
        // Vector3fSerializer uses GsonHelper, which requires NUMBER primitives.
        if (!(*values)[i].is_number()) fail(key, "a numeric vector");
        out[i] = (*values)[i].get<float>();
    }
    return out;
}

json raw(json const& obj, std::string_view key) {
    auto it = obj.find(key);
    return it == obj.end() ? json{} : *it;
}

// Gson maps an unknown enum name to null rather than failing.
std::optional<Bolt> parseBolt(std::string_view s) {
    if (s == "open_bolt") return Bolt::OpenBolt;
    if (s == "closed_bolt") return Bolt::ClosedBolt;
    if (s == "manual_action") return Bolt::ManualAction;
    return std::nullopt;
}

std::optional<FeedType> parseFeedType(std::string_view s) {
    if (s == "magazine") return FeedType::Magazine;
    if (s == "manual") return FeedType::Manual;
    if (s == "fuel") return FeedType::Fuel;
    if (s == "inventory") return FeedType::Inventory;
    return std::nullopt;
}

std::optional<FireMode> parseFireMode(std::string_view s) {
    if (s == "auto") return FireMode::Auto;
    if (s == "semi") return FireMode::Semi;
    if (s == "burst") return FireMode::Burst;
    return std::nullopt; // includes "unknown"
}

std::optional<InaccuracyType> parseInaccuracyType(std::string_view s) {
    if (s == "stand") return InaccuracyType::Stand;
    if (s == "move") return InaccuracyType::Move;
    if (s == "sneak") return InaccuracyType::Sneak;
    if (s == "lie") return InaccuracyType::Lie;
    if (s == "aim") return InaccuracyType::Aim;
    return std::nullopt;
}

template <class E>
void readEnum(json const& obj, std::string_view key, std::optional<E>& out, std::optional<E> (*parse)(std::string_view)) {
    auto it = obj.find(key);
    if (it == obj.end()) return;
    if (it->is_null()) {
        out = std::nullopt;
        return;
    }
    if (!it->is_string()) fail(key, "a string");
    out = parse(it->get<std::string>());
}

// DistanceDamagePairSerializer: distance is a number or the string "infinite".
DistanceDamagePair parseDistanceDamage(json const& j) {
    if (!j.is_object()) throw ParseError("damage_adjust entry is not an object");
    if (!j.contains("distance")) throw ParseError("damage_adjust entry has no distance field");
    if (!j.contains("damage")) throw ParseError("damage_adjust entry has no damage field");
    auto const& distance = j["distance"];
    auto const& damage   = j["damage"];
    DistanceDamagePair pair;
    if (distance.is_number()) {
        pair.distance = distance.get<float>();
    } else if (distance.is_string() && distance.get<std::string>()=="infinite") {
        pair.distance = FLT_MAX;
    } else if (distance.is_boolean()) {
        pair.distance = 0; // literal behavior of TACZ DistanceDamagePairSerializer
    } else {
        throw ParseError("damage_adjust distance is neither a number nor 'infinite'");
    }
    pair.damage = numeric<float>(damage,"damage");
    return pair;
}

ExtraDamage parseExtraDamage(json const& j) {
    ExtraDamage extra;
    read(j, "armor_ignore", extra.armorIgnore);
    read(j, "head_shot_multiplier", extra.headShotMultiplier);
    if (auto* list = array(j, "damage_adjust")) {
        for (auto const& entry : *list) extra.damageAdjust.push_back(parseDistanceDamage(entry));
    }
    return extra;
}

// IgniteSerializer: either a boolean (both flags) or {entity, block}.
Ignite parseIgnite(json const& j) {
    if (j.is_boolean()) return {j.get<bool>(), j.get<bool>()};
    if (j.is_object()) {
        Ignite ignite;
        // This custom serializer uses GsonHelper, not TypeAdapters.BOOLEAN.
        auto strict=[&](char const* key,bool& out) {
            if (auto it=j.find(key); it!=j.end()) {
                if (!it->is_boolean()) fail(key,"a boolean");
                out=it->get<bool>();
            }
        };
        strict("entity",ignite.entity);
        strict("block",ignite.block);
        return ignite;
    }
    throw ParseError("field 'ignite' is neither a boolean nor an object");
}

ExplosionData parseExplosion(json const& j) {
    // TACZ's ExplosionData has no no-arg constructor, so Gson leaves absent fields at zero.
    ExplosionData data;
    read(j, "explode", data.explode);
    read(j, "radius", data.radius);
    read(j, "damage", data.damage);
    read(j, "knockback", data.knockback);
    read(j, "destroy_block", data.destroyBlock);
    read(j, "delay", data.delay);
    return data;
}

BulletData parseBullet(json const& j) {
    BulletData bullet;
    read(j, "life", bullet.life);
    read(j, "bullet_amount", bullet.bulletAmount);
    read(j, "damage", bullet.damage);
    if (auto* extra = object(j, "extra_damage")) {
        bullet.extraDamage = parseExtraDamage(*extra);
        read(*extra, "tracer_size", bullet.tracerSize);
    }
    read(j, "speed", bullet.speed);
    read(j, "gravity", bullet.gravity);
    read(j, "knockback", bullet.knockback);
    read(j, "friction", bullet.friction);
    read(j, "pierce", bullet.pierce);
    if (auto it = j.find("ignite"); it != j.end() && !it->is_null()) bullet.ignite = parseIgnite(*it);
    read(j, "ignite_entity_time", bullet.igniteEntityTime);
    read(j, "tracer_count_interval", bullet.tracerCountInterval);
    read(j, "tracer_size", bullet.tracerSize);
    if (!std::isfinite(bullet.tracerSize)) bullet.tracerSize = 1;
    if (auto* explosion = object(j, "explosion")) bullet.explosion = parseExplosion(*explosion);
    return bullet;
}

GunReloadTime parseReloadTime(json const& j) {
    GunReloadTime time;
    read(j, "empty", time.empty);
    read(j, "tactical", time.tactical);
    return time;
}

GunReloadData parseReload(json const& j) {
    GunReloadData reload;
    readEnum(j, "type", reload.type, parseFeedType);
    read(j, "infinite", reload.infinite);
    if (auto* feed = object(j, "feed")) reload.feed = parseReloadTime(*feed);
    if (auto* cooldown = object(j, "cooldown")) reload.cooldown = parseReloadTime(*cooldown);
    return reload;
}

std::vector<RecoilKeyFrame> parseRecoilFrames(json const& j, std::string_view key) {
    std::vector<RecoilKeyFrame> frames;
    auto* list = array(j, key);
    if (!list) return frames;
    for (auto const& entry : *list) {
        if (!entry.is_object()) throw ParseError("recoil keyframe is not an object");
        RecoilKeyFrame frame;
        read(entry, "time", frame.time);
        if (auto* value = array(entry, "value")) {
            frame.value.clear();
            for (auto const& v : *value) {
                frame.value.push_back(numeric<float>(v,"recoil.value"));
            }
        }
        frames.push_back(std::move(frame));
    }
    return frames;
}

FireModeAdjust parseFireModeAdjust(json const& j) {
    FireModeAdjust adjust;
    read(j, "damage", adjust.damage);
    read(j, "rpm", adjust.rpm);
    read(j, "speed", adjust.speed);
    read(j, "knockback", adjust.knockback);
    read(j, "armor_ignore", adjust.armorIgnore);
    read(j, "head_shot_multiplier", adjust.headShotMultiplier);
    read(j, "aim_inaccuracy", adjust.aimInaccuracy);
    read(j, "other_inaccuracy", adjust.otherInaccuracy);
    return adjust;
}

GunHeatData parseHeat(json const& j) {
    GunHeatData heat;
    read(j, "max", heat.max);
    read(j, "per_shot", heat.perShot);
    read(j, "cooling_multiplier", heat.coolingMultiplier);
    read(j, "inventory_cooling_per_tick", heat.inventoryCoolingPerTick);
    read(j, "cooling_delay", heat.coolingDelay);
    read(j, "over_heat_time", heat.overHeatTime);
    read(j, "min_inaccuracy", heat.minInaccuracy);
    read(j, "max_inaccuracy", heat.maxInaccuracy);
    read(j, "min_rpm_mod", heat.minRpmMod);
    read(j, "max_rpm_mod", heat.maxRpmMod);
    return heat;
}

void requireObject(json const& j, std::string_view what) {
    if (!j.is_object()) throw ParseError(std::string(what) + " is not a JSON object");
}

void readMeleeSource(json const& j, MeleeSourceData& source) {
    requireObject(j, "melee source");
    read(j, "distance", source.distance);
    read(j, "range_angle", source.rangeAngle);
    read(j, "cooldown", source.cooldown);
    read(j, "damage", source.damage);
    read(j, "knockback", source.knockback);
    read(j, "prep", source.prep);
    if (!gun::melee::validSource(source)) fail("melee", "finite bounded melee data");
}

GunMeleeData parseGunMelee(json const& j) {
    requireObject(j, "melee");
    GunMeleeData data;
    read(j, "distance", data.distance);
    read(j, "cooldown", data.cooldown);
    if (!gun::melee::validBase(data)) fail("melee", "finite bounded base melee data");
    if (auto* value = object(j, "default")) {
        GunDefaultMeleeData source;
        readMeleeSource(*value, source);
        if (auto it = value->find("animation_type"); it != value->end()) {
            if (it->is_null()) source.animationType.reset();
            else { std::string animation; read(*value, "animation_type", animation); source.animationType = animation; }
        }
        data.defaultMelee = source;
        if (!gun::melee::resolve(data)) fail("melee.default", "positive bounded total distance/cooldown");
    }
    return data;
}

// The "sounds" map of a gun or attachment display: a string id, or an object with id, volume, pitch and random ranges.
void parseSoundMap(json const& j, std::map<std::string, ResourceId>& sounds, std::map<std::string, SoundData>& soundData,
                   std::set<std::string>* muted = nullptr) {
    auto* entries = object(j, "sounds");
    if (!entries) return;
    for (auto const& [key, value] : entries->items()) {
        // An empty id is a valid (path-less) ResourceLocation in Java and simply plays
        // nothing; several default-pack displays use it to silence a sound.
        if (value.is_null() || (value.is_string() && value.get<std::string>().empty())) {
            if (muted) muted->insert(key);
            continue;
        }
        if (!value.is_object()) {
            sounds.emplace(key, toResourceId(value, "sounds." + key));
            continue;
        }
        auto id = value.find("id");
        if (id == value.end() || !id->is_string()) throw ParseError("sounds." + key + ": string id required");
        auto soundId = toResourceId(*id, "sounds." + key + ".id");
        SoundData sound;
        // SoundData's hand-written Gson deserializer rejects explicit null,
        // unlike the usual POJO readers; numeric strings use getAsFloat too.
        if (value.contains("volume")) sound.volume = numeric<float>(value.at("volume"), "volume");
        if (value.contains("pitch")) sound.pitch = numeric<float>(value.at("pitch"), "pitch");
        if (value.contains("volume_random_range")) sound.volumeRandomRange = numeric<float>(value.at("volume_random_range"), "volume_random_range");
        if (value.contains("pitch_random_range")) sound.pitchRandomRange = numeric<float>(value.at("pitch_random_range"), "pitch_random_range");
        if ((sound.volume && *sound.volume < 0) || (sound.pitch && *sound.pitch <= 0)
            || sound.volumeRandomRange < 0 || sound.pitchRandomRange < 0)
            throw ParseError("sounds." + key + ": invalid volume, pitch or random range");
        sounds.emplace(key, std::move(soundId));
        soundData.emplace(key, sound);
    }
}

} // namespace

AttachmentIndexData parseAttachmentIndex(nlohmann::json const& j) {
    if (!j.is_object()) throw ParseError("attachment index is not an object");
    AttachmentIndexData out; out.raw=j;
    read(j,"name",out.name); read(j,"tooltip",out.tooltip); read(j,"type",out.type);
    read(j,"data",out.data); read(j,"display",out.display); read(j,"sort",out.sort);
    read(j,"hidden",out.hidden); read(j,"builtin_attachment",out.builtinAttachment);
    return out;
}

AttachmentData parseAttachmentData(nlohmann::json const& j) {
    if (!j.is_object()) throw ParseError("attachment data is not an object");
    AttachmentData out; out.raw=j;
    // Java's modifier adapter consumes arbitrary registered root keys, not just
    // a field named modifier. Keep every root entry verbatim for future consumers.
    out.modifier=j;
    read(j,"weight",out.weight); read(j,"extended_mag_level",out.extendedMagLevel);
    auto optionalFloat=[&](char const* key,std::optional<float>& value) {
        auto it=j.find(key); if (it!=j.end() && !it->is_null()) value=numeric<float>(*it,key);
    };
    optionalFloat("flash_hider",out.flashHider); optionalFloat("smoke_hider",out.smokeHider);
    optionalFloat("smoke_speed_scale",out.smokeSpeedScale); optionalFloat("smoke_count_scale",out.smokeCountScale);
    optionalFloat("smoke_spread_angle",out.smokeSpreadAngle); optionalFloat("smoke_spread",out.smokeSpread);
    out.smokeDirection=raw(j,"smoke_direction"); out.smokeDirections=raw(j,"smoke_directions");
    if (auto melee=object(j,"melee")) out.melee=parseAttachmentMeleeData(*melee);
    return out;
}

RangefinderConfig parseRangefinder(nlohmann::json const& j) {
    RangefinderConfig rf;
    read(j, "max_distance", rf.maxDistance);
    if (rf.maxDistance < 0.0f) rf.maxDistance = 512.0f;
    read(j, "refresh_tick", rf.refreshTick);
    if (rf.refreshTick <= 0) rf.refreshTick = 2;
    read(j, "show_impact_prediction", rf.showImpactPrediction);
    std::string colorText = "#FFFFFF";
    read(j, "impact_prediction_color", colorText);
    rf.impactPredictionColor = 0xFF000000u | parseHexColorRgb(colorText, 0xFFFFFFu);
    read(j, "impact_prediction_scale", rf.impactPredictionScale);
    if (rf.impactPredictionScale <= 0.0f) rf.impactPredictionScale = 1.0f;
    return rf;
}

std::map<std::string, TextShowConfig> parseTextShows(nlohmann::json const& j) {
    std::map<std::string, TextShowConfig> result;
    auto* mapObj = object(j, "text_show");
    if (!mapObj) return result;
    for (auto const& [bone, entry] : mapObj->items()) {
        if (entry.is_null()) continue;
        requireObject(entry, "text_show entry");
        TextShowConfig cfg;
        read(entry, "scale", cfg.scale);
        std::string alignStr = "center";
        read(entry, "align", alignStr);
        std::transform(alignStr.begin(), alignStr.end(), alignStr.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (alignStr == "left") cfg.align = TextAlign::Left;
        else if (alignStr == "right") cfg.align = TextAlign::Right;
        else cfg.align = TextAlign::Center;
        read(entry, "shadow", cfg.shadow);
        std::string colorText = "#FFFFFF";
        read(entry, "color", colorText);
        cfg.color = parseHexColorRgb(colorText, 0xFFFFFFu);
        read(entry, "light", cfg.textLight);
        read(entry, "text", cfg.textKey);
        if (auto* rf = object(entry, "rangefinder")) {
            cfg.rangefinder = parseRangefinder(*rf);
        }
        result.emplace(bone, std::move(cfg));
    }
    return result;
}

AttachmentDisplay parseAttachmentDisplay(nlohmann::json const& j) {
    if (!j.is_object()) throw ParseError("attachment display is not an object");
    AttachmentDisplay out; out.raw=j;
    read(j,"slot",out.slot); read(j,"model",out.model); read(j,"texture",out.texture);
    read(j,"scope",out.scope); read(j,"sight",out.sight); read(j,"show_muzzle",out.showMuzzle);
    read(j,"show_mount",out.showMount); read(j,"fov",out.fov);
    read(j,"idle_scope_height_adjust",out.idleScopeHeightAdjust); read(j,"muzzle_flash_offset",out.muzzleFlashOffset);
    auto floats=[&](char const* key,std::optional<std::vector<float>>& values) {
        if (auto a=array(j,key)) { values.emplace(); for (auto const& v:*a) values->push_back(numeric<float>(v,key)); }
    };
    floats("zoom",out.zoom); floats("views_fov",out.viewsFov);
    if (auto a=array(j,"views")) { out.views.emplace(); for (auto const& v:*a) out.views->push_back(numeric<int>(v,"views")); }
    read(j,"mode",out.variantMode);
    std::string adapterNode;
    read(j, "adapter", adapterNode);
    if (!adapterNode.empty()) out.adapter = std::move(adapterNode);
    parseSoundMap(j,out.sounds,out.soundData);
    // Vector3fSerializer: a JSON array whose first three entries are numbers.
    if (auto a=array(j,"mount_offset")) {
        if (a->size()<3) throw ParseError("field 'mount_offset' needs three numbers");
        std::array<float,3> offset{};
        for (size_t i=0;i<3;++i) {
            if (!(*a)[i].is_number()) fail("mount_offset","an array of numbers");
            offset[i]=(*a)[i].get<float>();
        }
        out.mountOffset=offset;
    }
    out.textShows = parseTextShows(j);
    return out;
}

namespace {
std::vector<ResourceId> idList(json const& j,std::string_view key) {
    std::vector<ResourceId> out;
    if (auto a=array(j,key)) for (auto const& value:*a) out.push_back(toResourceId(value,key));
    return out;
}
std::optional<std::string> optionalString(json const& j,std::string_view key) {
    auto it=j.find(key);
    if (it==j.end() || it->is_null()) return std::nullopt;
    std::string value; read(j,key,value); return value;
}
}

// AttachmentVariantIndexPOJO. A null entry in targets / target_tags fails the file (List.copyOf rejects nulls).
VariantIndexData parseVariantIndex(nlohmann::json const& j) {
    if (!j.is_object()) throw ParseError("attachment variant index is not an object");
    VariantIndexData out; out.raw=j;
    read(j,"name",out.name); out.tooltip=optionalString(j,"tooltip");
    read(j,"display",out.display); read(j,"data",out.data); read(j,"sort",out.sort);
    out.targets=idList(j,"targets"); out.targetTags=idList(j,"target_tags");
    return out;
}

// SlotAdapterIndexPOJO. "slot" is the AttachmentType serialized name; a null entry in allowed_attachments fails the file.
SlotAdapterIndexData parseSlotAdapterIndex(nlohmann::json const& j) {
    if (!j.is_object()) throw ParseError("slot adapter index is not an object");
    SlotAdapterIndexData out; out.raw=j;
    read(j,"name",out.name); out.tooltip=optionalString(j,"tooltip");
    read(j,"display",out.display); read(j,"data",out.data); read(j,"sort",out.sort);
    read(j,"slot",out.slot);
    if (auto a=array(j,"allowed_attachments")) for (auto const& value:*a) {
        if (value.is_null()) continue; // Java skips null entries (CommonSlotAdapterIndex.allowsAttachment)
        if (value.is_string()) out.allowedAttachments.push_back(value.get<std::string>());
        else if (value.is_number() || value.is_boolean()) out.allowedAttachments.push_back(value.dump());
        else fail("allowed_attachments","an array of strings");
    }
    return out;
}

AttachmentMeleeData parseAttachmentMeleeData(nlohmann::json const& j) {
    AttachmentMeleeData data;
    readMeleeSource(j, data);
    if (auto it = j.find("effects"); it != j.end()) {
        if (it->is_null()) data.effects.reset();
        else {
            if (!it->is_array()) fail("melee.effects", "an array");
            for (auto const& entry : *it) {
                if (entry.is_null()) { data.effects->push_back(std::nullopt); continue; }
                requireObject(entry, "melee effect");
                MeleeEffectData effect;
                read(entry, "id", effect.id);
                read(entry, "time", effect.time);
                read(entry, "amplifier", effect.amplifier);
                read(entry, "hide_particles", effect.hideParticles);
                data.effects->push_back(effect);
            }
        }
    }
    return data;
}

nlohmann::json parseJsonText(std::string_view text) {
    // Strict/comments fast path, then Gson JsonReader LENIENT syntax. Do not remove
    // trailing array commas: Gson inserts a null entry, not an absent element.
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    try {
        return json::parse(text, nullptr, true, true);
    } catch (json::parse_error const&) {
        return readLenientJson(text);
    }
}

PackMeta parsePackMeta(nlohmann::json const& j) {
    requireObject(j, "gunpack.meta.json");
    PackMeta meta;
    read(j, "namespace", meta.ns);
    if (auto* deps = object(j, "dependencies")) {
        for (auto const& [mod, version] : deps->items()) {
            if (!version.is_string()) fail("dependencies", "a map of strings");
            meta.dependencies[mod] = version.get<std::string>();
        }
    }
    return meta;
}

GunData parseGunData(nlohmann::json const& j) {
    requireObject(j, "gun data");
    GunData data;
    read(j, "ammo", data.ammoId);
    read(j, "ammo_amount", data.ammoAmount);
    if (auto* extended = array(j, "extended_mag_ammo_amount")) {
        std::vector<int> amounts;
        for (auto const& v : *extended) {
            amounts.push_back(numeric<int>(v,"extended_mag_ammo_amount"));
        }
        data.extendedMagAmmoAmount = std::move(amounts);
    }
    read(j, "can_crawl", data.canCrawl);
    read(j, "can_slide", data.canSlide);
    read(j, "allow_ammo_unload", data.allowAmmoUnload);
    read(j, "force_aim_exit_on_reload", data.forceAimExitOnReload);
    read(j, "force_aim_exit_on_bolt", data.forceAimExitOnBolt);
    readEnum(j, "bolt", data.bolt, parseBolt);
    read(j, "rpm", data.rpm);
    if (auto* bullet = object(j, "bullet")) data.bullet = parseBullet(*bullet);
    read(j, "draw_time", data.drawTime);
    read(j, "put_away_time", data.putAwayTime);
    read(j, "sprint_time", data.sprintTime);
    read(j, "aim_time", data.aimTime);
    read(j, "bolt_action_time", data.boltActionTime);
    read(j, "bolt_feed_time", data.boltFeedTime);
    if (auto* sound = object(j, "fire_sound")) {
        read(*sound, "fire_multiplier", data.fireSound.fireMultiplier);
        read(*sound, "silence_multiplier", data.fireSound.silenceMultiplier);
    }
    if (auto* reload = object(j, "reload")) data.reload = parseReload(*reload);
    if (auto* modes = array(j, "fire_mode")) {
        for (auto const& v : *modes) {
            if (v.is_null()) data.fireModes.push_back(std::nullopt);
            else if (v.is_string()) data.fireModes.push_back(parseFireMode(v.get<std::string>()));
            else fail("fire_mode", "an array of strings/null");
        }
    } else {
        data.fireModes.push_back(std::nullopt); // TACZ default: [UNKNOWN]
    }
    if (auto* adjust = object(j, "fire_mode_adjust")) {
        for (auto const& [name, value] : adjust->items()) {
            auto mode = parseFireMode(name);
            if (!mode || value.is_null()) continue;
            requireObject(value, "fire_mode_adjust entry");
            data.fireModeAdjust[*mode] = parseFireModeAdjust(value);
        }
    }
    if (auto* burst = object(j, "burst_data")) {
        read(*burst, "continuous_shoot", data.burst.continuousShoot);
        read(*burst, "count", data.burst.count);
        read(*burst, "bpm", data.burst.bpm);
        read(*burst, "min_interval", data.burst.minInterval);
    }
    read(j, "crawl_recoil_multiplier", data.crawlRecoilMultiplier);
    if (auto* push = object(j, "recoil_push")) {
        GunRecoilPushData value;
        read(*push, "ground_strength", value.groundStrength);
        read(*push, "air_strength", value.airStrength);
        for (auto pair : {std::pair{"sneak_strength", &value.sneakStrength},
                          std::pair{"crawl_strength", &value.crawlStrength}}) {
            auto it = push->find(pair.first);
            if (it != push->end() && !it->is_null()) *pair.second = numeric<double>(*it, pair.first);
        }
        read(*push, "per_projectile", value.perProjectile);
        read(*push, "projectile_multiplier", value.projectileMultiplier);
        // One ParseError/loader diagnostic per data file, never a warning per shot.
        if (!gun::finiteRecoilPush(value)) fail("recoil_push", "finite numeric data");
        data.recoilPush = value;
    }
    if (auto* recoil = object(j, "recoil")) {
        data.recoil.pitch = parseRecoilFrames(*recoil, "pitch");
        data.recoil.yaw   = parseRecoilFrames(*recoil, "yaw");
    }
    read(j, "hurt_bob_tweak_multiplier", data.hurtBobTweakMultiplier);
    if (auto* inaccuracy = object(j, "inaccuracy")) {
        std::map<InaccuracyType, float> values;
        for (auto const& [name, value] : inaccuracy->items()) {
            if (auto type = parseInaccuracyType(name)) values[*type] = numeric<float>(value,"inaccuracy");
        }
        data.inaccuracy = std::move(values);
    }
    if (auto* speed = object(j, "movement_speed")) {
        read(*speed, "base", data.movementSpeed.base);
        read(*speed, "aim", data.movementSpeed.aim);
        read(*speed, "reload", data.movementSpeed.reload);
    }
    if (auto* heat = object(j, "heat")) data.heat = parseHeat(*heat);
    if (auto* types = array(j, "allow_attachment_types")) {
        for (auto const& v : *types) {
            // Gson's enum adapter calls nextString: NUMBER text cannot name an
            // AttachmentType, so it becomes null; BOOLEAN still fails the file.
            if (v.is_null() || v.is_number()) data.allowAttachmentTypes.push_back(std::nullopt);
            else if (v.is_string()) data.allowAttachmentTypes.push_back(v.get<std::string>());
            else fail("allow_attachment_types", "an array of strings/numbers/null");
        }
    }
    read(j, "weight", data.weight);
    read(j, "script", data.script);
    data.scriptParam          = raw(j, "script_param");
    if (auto it = j.find("melee"); it != j.end())
        data.melee = it->is_null() ? std::nullopt : std::optional{parseGunMelee(*it)};
    data.exclusiveAttachments = raw(j, "exclusive_attachments");
    data.builtinAttachments   = raw(j, "builtin_attachments");
    if (auto* builtins = object(j, "builtin_attachments")) {
        auto parseResId = [&](json const& elem, std::string_view field) {
            if (!elem.is_string()) fail(field, "a resource id string");
            auto parsed = ResourceId::parse(elem.get<std::string>());
            if (!parsed) fail(field, "a valid resource id");
            return *parsed;
        };
        auto parseList = [&](json const& arr, std::string_view field) {
            std::vector<ResourceId> out;
            for (auto const& elem : arr) {
                out.push_back(parseResId(elem, field));
            }
            return out;
        };
        for (auto const& [slotName, value] : builtins->items()) {
            if (value.is_null()) continue;
            int slotIdx = -1;
            std::string lower = slotName;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            for (size_t i = 0; i < data.builtInAttachments.size(); ++i) {
                if (lower == gun::AttachmentTypes[i].serialized) {
                    slotIdx = static_cast<int>(i);
                    break;
                }
            }
            if (slotIdx < 0) continue;
            BuiltInAttachmentSpec spec;
            if (value.is_string()) {
                auto id                = parseResId(value, "builtin_attachments");
                spec.displayAttachment = id;
                spec.attachments.push_back(std::move(id));
                spec.showIcon = false;
            } else if (value.is_array()) {
                spec.attachments = parseList(value, "builtin_attachments");
                spec.showIcon    = true;
            } else if (value.is_object()) {
                if (auto atIt = value.find("attachments"); atIt != value.end() && !atIt->is_null()) {
                    if (atIt->is_array()) {
                        spec.attachments = parseList(*atIt, "builtin_attachments.attachments");
                    } else if (atIt->is_string()) {
                        spec.attachments.push_back(parseResId(*atIt, "builtin_attachments.attachments"));
                    } else {
                        fail("builtin_attachments.attachments", "a string or string array");
                    }
                }
                auto defIt = value.find("default_attached");
                if (defIt == value.end()) defIt = value.find("default");
                if (defIt != value.end() && !defIt->is_null()) {
                    auto defId             = parseResId(*defIt, "builtin_attachments.default_attached");
                    spec.defaultAttachment = defId;
                    if (std::find(spec.attachments.begin(), spec.attachments.end(), defId) == spec.attachments.end()) {
                        spec.attachments.push_back(defId);
                    }
                }
                if (auto dispIt = value.find("display_attachment"); dispIt != value.end() && !dispIt->is_null()) {
                    spec.displayAttachment = parseResId(*dispIt, "builtin_attachments.display_attachment");
                }
                read(value, "show_icon", spec.showIcon);
            } else {
                fail("builtin_attachments", "a string, array, or object");
            }
            data.builtInAttachments[static_cast<size_t>(slotIdx)] = std::move(spec);
        }
    }
    if (auto* charges = object(j, "charging")) {
        for (auto const& [name, value] : charges->items()) {
            auto mode = parseFireMode(name);
            if (!mode || value.is_null()) continue;
            requireObject(value, "charging entry");
            ChargeData charge;
            if (auto it = value.find("type"); it != value.end() && !it->is_null()) {
                if (!it->is_string()) fail("charging.type", "a string");
                auto type = it->get<std::string>();
                charge.type = type == "auto" ? std::optional{ChargeType::Auto}
                    : type == "hold" ? std::optional{ChargeType::Hold}
                    : type == "delay" ? std::optional{ChargeType::Delay} : std::nullopt;
            }
            read(value, "increase_per_tick", charge.increasePerTick);
            read(value, "decrease_per_tick", charge.decreasePerTick);
            read(value, "decrease_on_fire", charge.decreaseOnFire);
            read(value, "max_charge", charge.maxCharge);
            read(value, "fire_threshold", charge.fireThreshold);
            read(value, "charge_during_cooldown", charge.chargeDuringCooldown);
            data.charging[*mode] = charge;
        }
    }
    return data;
}

GunIndexData parseGunIndex(nlohmann::json const& j) {
    requireObject(j, "gun index");
    GunIndexData index;
    read(j, "name", index.name);
    read(j, "tooltip", index.tooltip);
    read(j, "display", index.display);
    read(j, "data", index.data);
    read(j, "type", index.type);
    read(j, "item_type", index.itemType);
    read(j, "sort", index.sort);
    return index;
}

AdsPreset parseAdsPreset(nlohmann::json const& j) {
    requireObject(j,"ADS preset");
    auto curve=[](json const& value) {
        requireObject(value,"ADS curve");
        AdsCurve result;
        read(value,"start",result.start);
        read(value,"end",result.end);
        read(value,"clamp",result.clamp);
        if (auto i=value.find("smooth");i!=value.end() && !i->is_null()) {
            bool smooth=true; read(value,"smooth",smooth); result.smooth=smooth;
        }
        if (value.contains("ease")) {
            std::string ease;
            read(value,"ease",ease);
            result.ease=parseAdsEase(ease);
        }
        return result;
    };
    AdsPreset result;
    if (auto* path=object(j,"ads_path")) {
        AdsPath p;
        auto axis=[&](char const* key,AdsCurve& out) {
            auto i=path->find(key);
            if (i==path->end()) return;
            if (i->is_null()) { out.ease.reset(); return; }
            out=curve(*i);
        };
        axis("x",p.x); axis("y",p.y); axis("z",p.z); axis("rotation",p.rotation);
        result.path=p;
    }
    if (auto* fov=object(j,"ads_fov")) {
        AdsFov f;
        if (auto* model=object(*fov,"model")) f.model=curve(*model);
        if (auto* world=object(*fov,"world")) f.world=curve(*world);
        result.fov=f;
    }
    return result;
}

GunDisplay parseGunDisplay(nlohmann::json const& j) {
    requireObject(j, "gun display");
    GunDisplay display;
    if (auto* flash=object(j,"muzzle_flash")) {
        MuzzleFlash settings;
        read(*flash,"texture",settings.texture);
        read(*flash,"scale",settings.scale);
        std::string type;
        read(*flash,"type",type);
        if (type == "renew") settings.type = MuzzleFlash::Type::Renew;
        read(*flash,"smoke_scale",settings.smokeScale);
        read(*flash,"initial_speed_scale",settings.initialSpeedScale);
        read(*flash,"smoke_particle_count",settings.smokeParticleCount);
        settings.smokeDirection=parseSmokeDirectionConfig(*flash);
        // A missing key uses TaCZ's default definition. Explicit null disables the effect.
        auto readParticle = [&](char const* key, std::optional<ResourceId>& id) {
            if (flash->contains(key)) {
                id.reset();
                read(*flash,key,id);
            }
        };
        readParticle("first_person_flash",settings.firstPersonFlash);
        readParticle("first_person_smoke",settings.firstPersonSmoke);
        readParticle("third_person_flash",settings.thirdPersonFlash);
        readParticle("third_person_smoke",settings.thirdPersonSmoke);
        display.muzzleFlash=settings;
    }
    if (auto* shell=object(j,"shell")) {
        ShellEjection settings;
        auto vector=[&](char const* name,std::array<float,3>& out) {
            if (auto values=readVector3(*shell,name)) out=*values;
        };
        vector("initial_velocity",settings.initialVelocity);
        vector("random_velocity",settings.randomVelocity);
        vector("acceleration",settings.acceleration);
        vector("angular_velocity",settings.angularVelocity);
        read(*shell,"living_time",settings.livingTime);
        display.shell=settings;
    }
    if (auto* transform = object(j, "transform")) {
        if (auto* scale = object(*transform, "scale")) {
            display.transformScale = {
                readVector3(*scale, "thirdperson"), readVector3(*scale, "ground"), readVector3(*scale, "fixed")
            };
        }
    }
    auto readGunShow = [](json const& show) {
        LayerGunShow result;
        auto& [pos, rotate, scale] = result;
        pos = readVector3(show, "pos", pos).value_or(pos);
        rotate = readVector3(show, "rotate", rotate).value_or(rotate);
        scale = readVector3(show, "scale", scale).value_or(scale);
        return result;
    };
    if (auto* show = object(j, "offhand_show")) display.offhandShow = readGunShow(*show);
    if (auto* hotbar = object(j, "hotbar_show")) {
        for (auto const& [key, show] : hotbar->items()) {
            if (key.size() != 1 || key.front() < '0' || key.front() > '8' || show.is_null()) continue;
            requireObject(show, "hotbar_show entry");
            display.hotbarShow.emplace(key.front() - '0', readGunShow(show));
        }
    }
    read(j, "model", display.model);
    read(j, "texture", display.texture);
    read(j, "animation", display.animation);
    read(j, "default_animation", display.defaultAnimation);
    read(j, "state_machine", display.stateMachine);
    if (auto* params = object(j, "state_machine_param")) display.stateMachineParam = *params;
    read(j, "use_default_animation", display.useDefaultAnimation);
    read(j, "third_person_animation", display.thirdPersonAnimation);
    // Match Java Character.isWhitespace (used by StringUtils.defaultIfBlank) over UTF-8.
    static std::regex const javaWhitespace(R"((?:[\x09-\x0d\x1c-\x20]|\xe1\x9a\x80|\xe2\x80[\x80-\x86\x88-\x8a\xa8\xa9]|\xe2\x81\x9f|\xe3\x80\x80)*)");
    if (std::regex_match(display.thirdPersonAnimation, javaWhitespace)) {
        display.thirdPersonAnimation = "empty";
    }
    read(j, "iron_zoom", display.ironZoom);
    read(j, "zoom_model_fov", display.zoomModelFov);
    read(j, "model_fov", display.modelFov);
    // Java rejects <=0; also reject non-perspective values to keep matrices finite.
    auto safeFov=[](float f) { return std::isfinite(f) && f>0 && f<180 ? f : 70.f; };
    display.modelFov=safeFov(display.modelFov);
    display.zoomModelFov=safeFov(display.zoomModelFov);
    read(j,"ads_preset",display.adsPreset);
    display.adsOverrides=parseAdsPreset(j);
    display.ads=resolveAdsPreset(legacyAdsPreset(),display.adsOverrides);
    read(j, "show_crosshair", display.showCrosshair);
    read(j, "enable_transparency", display.enableTransparency);
    read(j,"hud",display.hud);
    read(j,"hud_empty",display.hudEmpty);
    std::string countStyle;
    read(j,"ammo_count_style",countStyle);
    display.ammoPercent=countStyle=="percent";
    parseSoundMap(j, display.sounds, display.soundData, &display.mutedSounds);
    // GunDisplayInstance: sounds every gun gets unless the display names its own (or explicitly silences it with "").
    for (auto const& [key, path] : std::initializer_list<std::pair<char const*, char const*>>{
             {"dry_fire",      "dry_fire"                       },
             {"fire_select",   "fire_select"                    },
             {"head_hit",      "head_hit"                       },
             {"flesh_hit",     "flesh_hit"                      },
             {"kill",          "kill"                           },
             {"melee_bayonet", "melee_bayonet/melee_bayonet_01"},
             {"melee_stock",   "melee_stock/melee_stock_01"    },
             {"melee_push",    "melee_stock/melee_stock_02"    },
    }) {
        if (!display.mutedSounds.contains(key)) {
            display.sounds.try_emplace(key, ResourceId{"tacz", path});
        }
    }
    display.textShows = parseTextShows(j);
    display.raw = j;
    return display;
}

AmmoIndexData parseAmmoIndex(nlohmann::json const& j) {
    requireObject(j, "ammo index");
    AmmoIndexData index;
    read(j, "name", index.name);
    read(j, "display", index.display);
    read(j, "stack_size", index.stackSize);
    read(j, "tooltip", index.tooltip);
    read(j, "sort", index.sort);
    return index;
}

std::optional<ShellDisplay> parseAmmoShell(nlohmann::json const& j) {
    requireObject(j,"ammo display");
    if (auto* shell=object(j,"shell")) {
        ShellDisplay result;
        read(*shell,"model",result.model);
        read(*shell,"texture",result.texture);
        return result;
    }
    return {};
}

BlockDisplay parseBlockDisplay(nlohmann::json const& j) {
    requireObject(j, "block display");
    BlockDisplay display;
    if (auto it = j.find("model"); it != j.end() && !it->is_null()) {
        display.model = toResourceId(*it, "model");
    }
    if (auto it = j.find("texture"); it != j.end() && !it->is_null()) {
        display.texture = toResourceId(*it, "texture");
    }
    if (auto* transforms = object(j, "transforms")) {
        for (auto const& [key, val] : transforms->items()) {
            if (val.is_null()) continue;
            requireObject(val, "block display transform");
            ItemTransform tr;
            if (auto v = readVector3(val, "rotation")) tr.rotation = *v;
            if (auto v = readVector3(val, "translation")) tr.translation = *v;
            if (auto v = readVector3(val, "scale")) tr.scale = *v;
            display.transforms.emplace(key, tr);
        }
    }
    return display;
}

} // namespace tacz::pack
