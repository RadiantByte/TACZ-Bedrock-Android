#include "pack/ItemTooltip.h"
#include "gun/AllowAttachment.h"
#include "gun/AttachmentEffects.h"
#include "gun/LaserColor.h"
#include "model/AmmoStorage.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>
namespace tacz::pack {
namespace {
std::string decimal(double n,int digits) {
    if (!std::isfinite(n)) n=0;
    std::ostringstream out; out.imbue(std::locale::classic());
    out<<std::fixed<<std::setprecision(digits)<<n;
    auto s=out.str();
    if (s.find('.')!=std::string::npos) { while (s.ends_with('0')) s.pop_back(); if (s.ends_with('.')) s.pop_back(); }
    if (s=="-0") s="0";
    return s;
}
std::string percent(double n,int digits=2) { return decimal(n*100,digits)+"%"; }
std::string argument(std::string s,std::string const& arg) {
    auto at=s.find("%s"); if (at!=std::string::npos) s.replace(at,2,arg); return s;
}
using Json=nlohmann::json;
Json const* field(Json const* data,char const* key) {
    if (!data || !data->is_object()) return nullptr;
    auto it=data->find(key);
    return it==data->end() ? nullptr : &*it;
}
Json const* field(Json const& data,char const* key) {
    return field(&data,key);
}
double number(Json const* data,char const* key,double fallback=0) {
    auto const* value=field(data,key);
    return value && value->is_number() && std::isfinite(value->get<double>()) ? value->get<double>() : fallback;
}
double number(Json const& data,char const* key,double fallback=0) {
    return number(&data,key,fallback);
}
// A tooltip probe against Java's fixed sample value (IJsonProperty.initComponents): the same
// AttachmentPropertyManager.eval a gun uses, including the modifier's Lua function.
int modifierDirection(gun::StaticModifier const& modifier,double sample,bool rounded=false) {
    auto result=gun::evaluateModifiers(sample,{modifier});
    if (!std::isfinite(result)) return 0;
    if (rounded) result=std::floor(result+.5); // Java Math.round
    return result>sample ? 1 : result<sample ? -1 : 0;
}
int modifierDirection(Json const* value,double sample,bool rounded=false) {
    return value && value->is_object() ? modifierDirection(gun::staticModifier(value),sample,rounded) : 0;
}
std::string rgbHex(int color) {
    char text[8]; std::snprintf(text,sizeof text,"#%06X",static_cast<unsigned>(color)&0xFFFFFFu);
    return text;
}
bool isChineseLocale(std::string_view locale) {
    return locale.size() >= 2 && (locale[0] == 'z' || locale[0] == 'Z') && (locale[1] == 'h' || locale[1] == 'H');
}
void splitMultilineLines(std::string_view text, std::string_view prefix, RichTooltip& rich, float firstGap) {
    bool first = true;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t const nl = text.find('\n', pos);
        std::string_view part = (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        if (!part.empty() && part.back() == '\r') part.remove_suffix(1);
        if (!part.empty()) {
            rich.lines.push_back(TooltipLine{
                std::string(prefix) + std::string(part) + "§r",
                first ? firstGap : 0.f,
                0.f
            });
            first = false;
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
}

void appendDyedTooltipLine(
    std::string&           text,
    RichTooltip&           rich,
    GunPackRegistry const& packs,
    std::string const&     locale,
    int                    color,
    bool                   showAdvancedColorHex
) {
    std::string formatted;
    if (showAdvancedColorHex) {
        formatted = "§r§7Color: " + rgbHex(color) + "§r";
    } else {
        std::string dyed = lookupTranslation(packs.languages(), "item.dyed", locale);
        if (dyed == "item.dyed") {
            dyed = isChineseLocale(locale) ? "已染色" : "Dyed";
        }
        formatted = "§r§7§o" + dyed + "§r";
    }
    text += "\n" + formatted;
    rich.lines.push_back(TooltipLine{std::move(formatted), 4.f, 0.f});
}
std::string formatIntArgument(std::string s, int64_t arg) {
    std::string const rep = std::to_string(arg);
    if (auto at = s.find("%d"); at != std::string::npos) {
        s.replace(at, 2, rep);
        return s;
    }
    if (auto at = s.find("%s"); at != std::string::npos) {
        s.replace(at, 2, rep);
    }
    return s;
}
std::string attachmentPackFooter(std::string_view name) {
    constexpr std::string_view base="§9§o";
    constexpr std::string_view prefix="§";
    std::string footer(base);
    while (!name.empty()) {
        if (!name.starts_with(prefix) || name.size()==prefix.size()) {
            footer+=name.front();
            name.remove_prefix(1);
            continue;
        }
        char code=name[prefix.size()];
        if (code>='A' && code<='Z') code+='a'-'A';
        // Java underline and strikethrough are different colours in Bedrock.
        if (code=='r') {
            footer+="§r";
            footer+=base;
        } else if (code!='m' && code!='n') {
            // Java colours clear preceding decorations, including the footer's base italic.
            if (std::string_view("0123456789abcdef").find(code)!=std::string_view::npos) footer+="§r";
            footer+=prefix;
            footer+=code;
        }
        name.remove_prefix(prefix.size()+1);
    }
    return footer;
}
// A tooltip line can only carry the 16 legacy formatting colours, so the 24-bit laser colour is
// approximated by the nearest one (squared RGB distance). Black and dark blue are skipped: they
// are unreadable on the dark tooltip box.
std::string nearestLegacyColor(int color) {
    struct Legacy { char code; int rgb; };
    constexpr Legacy palette[]={{'2',0x00AA00},{'3',0x00AAAA},{'4',0xAA0000},{'5',0xAA00AA},{'6',0xFFAA00},
        {'7',0xAAAAAA},{'8',0x555555},{'9',0x5555FF},{'a',0x55FF55},{'b',0x55FFFF},{'c',0xFF5555},{'d',0xFF55FF},{'e',0xFFFF55},{'f',0xFFFFFF}};
    auto channel=[](int rgb,int shift) { return (rgb>>shift)&0xFF; };
    char best='f'; long bestDistance=-1;
    for (auto const& candidate:palette) {
        long distance=0;
        for (int shift:{16,8,0}) { long d=channel(color,shift)-channel(candidate.rgb,shift); distance+=d*d; }
        if (bestDistance<0 || distance<bestDistance) { best=candidate.code; bestDistance=distance; }
    }
    return std::string("§")+best;
}
void attachmentDetails(std::vector<std::string>& lines,AttachmentEntry const& entry,AttachmentDisplay const* display,
                       GunPackRegistry const& packs,std::string const& locale,std::optional<int> laserColor) {
    auto line=[&](std::string const& color,std::string const& key) { lines.push_back(color+packs.localize(key,locale)+"§r"); };
    auto const& data=entry.data;
    auto const& raw=data.modifier;
    auto signedLine=[&](std::string const& key,int direction,bool positivelyBetter) {
        if (direction) line((direction>0)==positivelyBetter ? "§a" : "§c",
            "tooltip.tacz.attachment."+key+(direction>0 ? ".increase" : ".decrease"));
    };
    auto probe=[&](char const* key,double sample,bool better,bool rounded=false) {
        signedLine(key,modifierDirection(field(raw,key),sample,rounded),better);
    };
    if (auto const* push=field(raw,"recoil_push"); push && push->is_object()) line("§b","tooltip.tacz.attachment.recoil_push");
    if (data.flashHider && std::isfinite(*data.flashHider) && *data.flashHider>=0)
        signedLine("flash_hider",*data.flashHider>1 ? 1 : *data.flashHider<1 ? -1 : 0,false);
    if (data.smokeHider && std::isfinite(*data.smokeHider) && *data.smokeHider>=0)
        signedLine("smoke_hider",*data.smokeHider>1 ? 1 : *data.smokeHider<1 ? -1 : 0,false);
    // Java: a stored colour wins, else the display's laser config default; no laser config and no stored colour = no line.
    auto laserConfig=display ? gun::laser::configOf(display->raw) : std::nullopt;
    if (laserColor || laserConfig) {
        int rgb=gun::laser::rgb(laserColor ? *laserColor : laserConfig->defaultColor);
        lines.push_back(nearestLegacyColor(rgb)+argument(packs.localize("tooltip.tacz.attachment.laser.color",locale),rgbHex(rgb))+"§r");
    }
    if (entry.index.type=="scope" && display && display->zoom) {
        std::string zoom;
        for (float value:*display->zoom) {
            if (!zoom.empty()) zoom+=", ";
            auto text=decimal(value,6);
            if (text.find('.')==std::string::npos) text+=".0"; // Float.toString, e.g. x2.0
            zoom+="x"+text;
        }
        lines.push_back("§6"+argument(packs.localize("tooltip.tacz.attachment.zoom",locale),zoom)+"§r");
    }
    if (display) {
        bool hasRangefinder = false;
        bool hasImpactPrediction = false;
        bool hasAmmoCounter = false;
        for (auto const& [showKey, cfg] : display->textShows) {
            (void)showKey;
            if (cfg.rangefinder) {
                hasRangefinder = true;
                if (cfg.rangefinder->showImpactPrediction) hasImpactPrediction = true;
            }
            if (entry.index.type=="scope" && !hasAmmoCounter && !cfg.textKey.empty()) {
                if (cfg.textKey.find("%ammo_count%")!=std::string::npos
                    || packs.localize(cfg.textKey,locale).find("%ammo_count%")!=std::string::npos) {
                    hasAmmoCounter = true;
                }
            }
        }
        if (hasRangefinder) line("§b","tooltip.tacz.attachment.rangefinder");
        if (hasImpactPrediction) line("§b","tooltip.tacz.attachment.fire_control");
        if (entry.index.type=="scope") {
            if (auto const* lens = field(display->raw,"scope_lens")) {
                if (auto const* vm = field(*lens,"vision_mode"); vm && vm->is_string()) {
                    std::string mode = vm->get<std::string>();
                    for (char& ch : mode) {
                        if (ch>='A' && ch<='Z') ch = static_cast<char>(ch + ('a' - 'A'));
                    }
                    if (mode=="thermal_white_hot") line("§b","tooltip.tacz.attachment.thermal_imaging.white_hot");
                    else if (mode=="thermal_black_hot") line("§b","tooltip.tacz.attachment.thermal_imaging.black_hot");
                    else if (mode=="thermal_ironbow") line("§b","tooltip.tacz.attachment.thermal_imaging.ironbow");
                }
            }
            if (hasAmmoCounter) line("§b","tooltip.tacz.attachment.ammo_counter");
        }
    }
    if (entry.index.type=="extended_mag" && data.extendedMagLevel>=1 && data.extendedMagLevel<=3)
        line(data.extendedMagLevel==1 ? "§7" : data.extendedMagLevel==2 ? "§9" : "§d",
             "tooltip.tacz.attachment.extended_mag_level_"+std::to_string(data.extendedMagLevel));
    // AttachmentPropertyManager registration order, including deprecated fields.
    auto const* ads=field(raw,"ads");
    auto adsMod=(ads && !ads->is_null()) ? gun::staticModifier(ads) : gun::StaticModifier{number(raw,"ads_addend"),0,1,false,{}};
    signedLine("ads",modifierDirection(adsMod,.2),false);
    probe("ammo_speed",300,true); probe("armor_ignore",.5,true); probe("damage",9,true);
    probe("effective_range",25,true);
    if (auto const* explode=field(field(raw,"explosion"),"explode"); explode && *explode==true) line("§6","tooltip.tacz.attachment.explosion");
    probe("head_shot",2,true);
    if (auto const* ig = field(raw, "ignite")) {
        if (ig->is_boolean() && ig->get<bool>()) {
            line("§a", "tooltip.tacz.attachment.ignite.entity");
            line("§a", "tooltip.tacz.attachment.ignite.block");
        } else {
            for (auto key : {"entity", "block"}) {
                if (auto const* ignite = field(ig, key); ignite && *ignite == true) {
                    line("§a", std::string("tooltip.tacz.attachment.ignite.") + key);
                }
            }
        }
    }
    auto const* inaccuracy=field(raw,"inaccuracy");
    auto inaccuracyMod=(inaccuracy && !inaccuracy->is_null()) ? gun::staticModifier(inaccuracy) : gun::StaticModifier{number(raw,"inaccuracy_addend"),0,1,false,{}};
    // Dispersion increase means accuracy decrease: Java deliberately reverses
    // the translation suffix as well as the green/red direction here.
    signedLine("inaccuracy",-modifierDirection(inaccuracyMod,5),true);
    for (auto key:{"aim_inaccuracy","sneak_inaccuracy","lie_inaccuracy"})
        signedLine(key,-modifierDirection(field(raw,key),5),true);
    probe("knockback",.2,true); probe("pierce",5,true,true);
    auto const* recoil=field(raw,"recoil");
    auto const* recoilModifier=field(raw,"recoil_modifier");
    for (auto key:{"pitch","yaw"}) {
        auto const* value=field(recoil,key);
        auto mod=(recoil && !recoil->is_null()) ? gun::staticModifier(value) : gun::StaticModifier{0,number(recoilModifier,key),1,false,{}};
        signedLine(key,modifierDirection(mod,1),false);
    }
    probe("rpm",300,true,true);
    auto const* silence=field(raw,"silence");
    auto const* distance=field(silence,"distance");
    auto distMod=(distance && !distance->is_null()) ? gun::staticModifier(distance) : gun::StaticModifier{number(silence,"distance_addend"),0,1,false,{}};
    auto soundDirection=modifierDirection(distMod,64,true); // Java default configuration (GunConfig:21)
    // Java 1.2.0 uses .increase in both branches (SilenceModifier:80-82).
    if (soundDirection) line(soundDirection>0 ? "§c" : "§a","tooltip.tacz.attachment.sound_distance.increase");
    if (auto const* useSilence=field(silence,"use_silence_sound"); useSilence && *useSilence==true) line("§a","tooltip.tacz.attachment.silence");
    auto const* weight=field(raw,"weight_modifier");
    auto weightMod=(weight && !weight->is_null()) ? gun::staticModifier(weight) : gun::StaticModifier{number(raw,"weight"),0,1,false,{}};
    signedLine("weight",modifierDirection(weightMod,.2),false);
    auto const* movement=field(raw,"movement_speed");
    for (auto const& [fieldName,key]:std::array<std::pair<char const*,char const*>,3>{{
        {"base","movement_speed"},{"aim","aim_speed"},{"reload","reload_speed"}}}) {
        auto amount=number(movement,fieldName); signedLine(key,amount>0 ? 1 : amount<0 ? -1 : 0,true);
    }
}

template<class Visitor>
void forEachSupportedGun(GunPackRegistry const& packs,AttachmentEntry const& entry,Visitor&& visit) {
    auto const& tags=packs.ruleTags();
    auto const attachmentId=entry.id.toString();
    std::string_view type=entry.index.type;
    for (auto const& names:gun::AttachmentTypes) if (names.serialized==type) { type=names.constant; break; }
    for (auto const& [id,gun]:packs.guns()) {
        if (gun::allowAttachment(id.toString(),attachmentId,type,tags,&gun.data.allowAttachmentTypes)) visit(id);
    }
}

AttachmentRichTooltip attachmentText(GunPackRegistry const& packs,ResourceId const& id,AttachmentEntry const* entry,
    std::string const& locale,TooltipState const& state,std::string const& customName) {
    AttachmentRichTooltip out;
    auto title=customName.empty() ? itemName(packs,{ItemKind::Attachment,id},locale) : stripFormatting(customName);
    if (customName.empty() && entry && !entry->index.name.empty()) title=packs.localize(entry->index.name,locale);
    out.upperLines.push_back("§r§f"+title+"§r");
    if (!entry) return out;
    if (entry->index.builtinAttachment) {
        out.upperLines.push_back(packs.localize("tooltip.tacz.attachment.builtin",locale)+"§r");
    }

    if (!entry->index.tooltip.empty()) {
        std::istringstream text(packs.localize(entry->index.tooltip,locale));
        std::string part;
        while (std::getline(text,part)) out.upperLines.push_back("§7"+part+"§r");
    }
    auto display=entry->index.display ? packs.attachmentDisplay(*entry->index.display) : nullptr;
    attachmentDetails(out.upperLines,*entry,display,packs,locale,state.laserColor);
    out.shiftHint="§7"+packs.localize("tooltip.tacz.attachment.yaw.shift",locale)+"§r";
    out.supportBanner=packs.localize("tooltip.tacz.attachment.yaw.support",locale);
    auto packName=packs.packDisplayName(id,locale);
    if (!packName.empty()) out.lowerLines.push_back(attachmentPackFooter(packName)+"§r");
    return out;
}
}
std::string ItemTooltip::text() const {
    std::string out;
    for (auto const& line:lines) { if (!out.empty()) out+='\n'; out+=line; }
    return out;
}
std::vector<std::string> AttachmentRichTooltip::textLines(bool shift) const {
    auto lines=upperLines;
    if (shift && supportBanner) lines.push_back("§7"+*supportBanner+"§r");
    if (!shift && !shiftHint.empty()) lines.push_back(shiftHint);
    lines.insert(lines.end(),lowerLines.begin(),lowerLines.end());
    return lines;
}
std::vector<SupportedGunIcon> buildSupportedGunIcons(GunPackRegistry const& packs,ResourceId const& id) {
    std::vector<SupportedGunIcon> out;
    auto entry=packs.attachment(id);
    if (!entry) return out;
    forEachSupportedGun(packs,*entry,[&](ResourceId const& gun) {
        out.push_back({gun,itemIcon(packs,{ItemKind::Gun,gun})});
    });
    return out;
}
AttachmentRichTooltip buildAttachmentTooltip(GunPackRegistry const& packs,ResourceId const& id,std::string const& locale,
    TooltipState const& state,std::string const& customName,std::span<std::string const> lore,bool includeSupportedGuns) {
    auto entry=packs.attachment(id);
    auto out=attachmentText(packs,id,entry,locale,state,customName);
    if (entry && includeSupportedGuns) out.supportedGuns=buildSupportedGunIcons(packs,id);
    for (auto const& line:lore) out.lowerLines.push_back("§r§7"+line+"§r");
    // Match the native hover's line splitting so multiline pack text or lore
    // contributes its full height to the sections around the icon grid.
    out.upperLines=tooltipLines(ItemTooltip{std::move(out.upperLines),std::nullopt}.text());
    out.lowerLines=tooltipLines(ItemTooltip{std::move(out.lowerLines),std::nullopt}.text());
    return out;
}
std::vector<std::string> tooltipLines(std::string_view text) {
    std::vector<std::string> lines;
    while (!text.empty()) {
        auto end=text.find('\n');
        lines.emplace_back(text.substr(0,end));
        if (end==std::string_view::npos) break;
        text.remove_prefix(end+1);
    }
    return lines;
}
std::optional<std::vector<std::string>> matchTooltipPrefix(std::string_view content, std::string_view cachedKey) {
    constexpr std::string_view reset = "§r";
    auto trimBack = [&](std::string_view s) {
        for (;;) {
            if (!s.empty() && (s.back() == '\r' || s.back() == '\n')) {
                s.remove_suffix(1);
            } else if (s.ends_with(reset)) {
                s.remove_suffix(reset.size());
            } else {
                break;
            }
        }
        return s;
    };
    auto c = trimBack(content);
    auto k = trimBack(cachedKey);
    while (c.starts_with(reset)) {
        c.remove_prefix(reset.size());
    }
    while (k.starts_with(reset)) {
        k.remove_prefix(reset.size());
    }
    if (c == k) {
        return std::vector<std::string>{};
    }
    if (k.empty() || !c.starts_with(k)) {
        return std::nullopt;
    }
    auto rem = c.substr(k.size());
    while (rem.starts_with(reset)) {
        rem.remove_prefix(reset.size());
    }
    if (rem.empty()) {
        return std::vector<std::string>{};
    }
    if (rem.front() != '\n' && rem.front() != '\r') {
        return std::nullopt;
    }
    while (!rem.empty() && (rem.front() == '\n' || rem.front() == '\r')) {
        rem.remove_prefix(1);
    }
    std::vector<std::string> extra;
    while (!rem.empty()) {
        auto const end = rem.find('\n');
        auto part = (end == std::string_view::npos) ? rem : rem.substr(0, end);
        if (!part.empty() && part.back() == '\r') part.remove_suffix(1);
        if (!part.empty()) {
            extra.emplace_back(part);
        }
        if (end == std::string_view::npos) break;
        rem.remove_prefix(end + 1);
    }
    return extra;
}
std::string tooltipIdentityMarker(std::string_view id) {
    // Formatting codes only. Identical visible names/modifiers must not bind
    // different attachment allow lists to the same cached native hover content.
    constexpr char hex[]="0123456789abcdef";
    std::string out="§r";
    for (unsigned char c:id) { out+="§"; out+=hex[c>>4]; out+="§"; out+=hex[c&15]; }
    return out+"§r";
}
std::optional<ResourceId> decodeTooltipIdentityMarker(std::string_view text) {
    constexpr std::string_view section="§";
    constexpr std::string_view reset="§r";
    constexpr size_t nibbleBytes=section.size()+1;
    if (auto const lineEnd=text.find('\n'); lineEnd!=std::string_view::npos) text=text.substr(0,lineEnd);
    if (!text.empty() && text.back()=='\r') text.remove_suffix(1);
    auto hexValue=[](char c) -> int {
        if (c>='0' && c<='9') return c-'0';
        if (c>='a' && c<='f') return 10+(c-'a');
        return -1;
    };
    size_t searchEnd=text.size();
    while (searchEnd>=reset.size()*2) {
        auto closePos=text.rfind(reset,searchEnd-reset.size());
        if (closePos==std::string_view::npos || closePos<reset.size()) break;
        auto openPos=text.rfind(reset,closePos-reset.size());
        if (openPos==std::string_view::npos) break;
        auto payload=text.substr(openPos+reset.size(),closePos-(openPos+reset.size()));
        if (!payload.empty() && payload.size()%(nibbleBytes*2)==0) {
            std::string decoded;
            decoded.reserve(payload.size()/(nibbleBytes*2));
            bool ok=true;
            for (size_t i=0;i<payload.size();i+=nibbleBytes*2) {
                if (payload.substr(i,section.size())!=section || payload.substr(i+nibbleBytes,section.size())!=section) {
                    ok=false;
                    break;
                }
                int hi=hexValue(payload[i+section.size()]);
                int lo=hexValue(payload[i+nibbleBytes+section.size()]);
                if (hi<0 || lo<0) {
                    ok=false;
                    break;
                }
                decoded.push_back(static_cast<char>((hi<<4)|lo));
            }
            if (ok) {
                if (auto parsed=ResourceId::parse(decoded)) return parsed;
            }
        }
        searchEnd=closePos;
    }
    return std::nullopt;
}
std::vector<int> tooltipAmmoIconLines(std::string_view drawn,std::string_view built) {
    std::vector<int> lines;
    auto first=built.find(AmmoIconMarker);
    if (first==std::string_view::npos) return lines;
    // Match up to the first newline after the marker so later word-wrapped lines don't break detection.
    auto lineEnd=built.find('\n',first);
    std::string_view anchor=(lineEnd==std::string_view::npos)
        ? built.substr(first)
        : built.substr(first,lineEnd-first);
    if (drawn.find(anchor)==std::string_view::npos) return lines;
    for (size_t pos=drawn.find(AmmoIconMarker); pos!=std::string_view::npos;
         pos=drawn.find(AmmoIconMarker,pos+AmmoIconMarker.size())) {
        lines.push_back(static_cast<int>(std::count(drawn.begin(),drawn.begin()+pos,'\n')));
    }
    return lines;
}
std::optional<int> tooltipAmmoIconLine(std::string_view drawn,std::string_view built) {
    auto const lines=tooltipAmmoIconLines(drawn,built);
    if (lines.empty()) return std::nullopt;
    return lines.front();
}
ItemTooltip buildItemTooltip(GunPackRegistry const& packs,ItemIdentity const& identity,std::string const& locale,
    TooltipState const& state,std::string const& customName) {
    ItemTooltip out;
    auto tr=[&](std::string const& key) { return packs.localize(key,locale); };
    auto line=[&](std::string s) { out.lines.push_back(std::move(s)+"§r"); };
    if (identity.kind==ItemKind::Attachment) {
        auto entry=packs.attachment(identity.id);
        auto attachment=attachmentText(packs,identity.id,entry,locale,state,customName);
        if (!entry || !state.attachmentShift) {
            out.lines=attachment.textLines(false);
            return out;
        }
        out.lines=std::move(attachment.upperLines);
        line("§7"+*attachment.supportBanner);
        size_t count=0;
        forEachSupportedGun(packs,*entry,[&](ResourceId const& id) {
            if (count++<AttachmentGunNameLimit) line("§7"+itemName(packs,{ItemKind::Gun,id},locale));
        });
        if (count>AttachmentGunNameLimit)
            line("§7"+argument(tr("tooltip.tacz.attachment.more_guns"),std::to_string(count-AttachmentGunNameLimit)));
        out.lines.insert(out.lines.end(),attachment.lowerLines.begin(),attachment.lowerLines.end());
        return out;
    }
    auto title=customName.empty() ? itemName(packs,identity,locale) : stripFormatting(customName);
    // Java AmmoItem.getName returns the translated component, including the
    // pack's formatting. Keep custom names/gun titles on the existing path.
    if (customName.empty() && identity.kind==ItemKind::Ammo)
        if (auto ammo=packs.ammo(identity.id)) title=tr(ammo->index.name);
    line("§r§f"+title);
    out.rich.lines.push_back(TooltipLine{"§r§f"+title+"§r", 0.f, 0.f});
    auto packName=packs.packDisplayName(identity.id,locale);
    if (identity.kind==ItemKind::Ammo) {
        bool hasDesc = false;
        if (auto ammo=packs.ammo(identity.id); ammo && !ammo->index.tooltip.empty()) {
            std::string desc = tr(ammo->index.tooltip);
            line("§7"+desc);
            size_t const before = out.rich.lines.size();
            splitMultilineLines(desc, "§7", out.rich, 2.f);
            hasDesc = out.rich.lines.size() > before;
        }
        std::string tabText = "§9"+tr("itemGroup.tab.tacz.ammo")+"§r";
        out.lines.push_back(tabText);
        out.rich.lines.push_back(TooltipLine{std::move(tabText), hasDesc ? 4.f : 2.f, 0.f});
        if (!packName.empty()) {
            std::string packText = "§9§o"+packName+"§r";
            out.lines.push_back(packText);
            out.rich.lines.push_back(TooltipLine{std::move(packText), 0.f, 0.f});
        }
        return out;
    }
    auto gun=identity.kind==ItemKind::Gun ? packs.gun(identity.id) : nullptr;
    if (!gun) return out;
    auto const& data=gun->data;
    auto display=gun->index.display ? packs.gunDisplay(*gun->index.display) : nullptr;
    auto shown=[&](unsigned bit) { return !(state.hideFlags&(1u<<bit)); };
    auto type=tr("tacz.type."+gun->index.type+".name");
    bool firstAfterTitle = true;
    auto sectionGap = [&](float g) {
        float const r = (firstAfterTitle ? 2.f : 0.f) + g;
        firstAfterTitle = false;
        return r;
    };
    if (shown(0) && !gun->index.tooltip.empty()) {
        std::string desc = tr(gun->index.tooltip);
        line("§7"+desc);
        size_t const before = out.rich.lines.size();
        splitMultilineLines(desc, "§7", out.rich, 4.f);
        if (out.rich.lines.size() > before) firstAfterTitle = false;
    }
    if (shown(1) && data.ammoId) {
        ItemIdentity ammo{ItemKind::Ammo,*data.ammoId};
        out.ammoIcon=itemIcon(packs,ammo);
        auto indent=out.ammoIcon ? std::string(AmmoIconMarker)+"     " : std::string{};
        // The title is forced white, but inside the Java gun panel the pack's
        // ammo-name formatting is retained on top of its orange base colour.
        auto entry=packs.ammo(*data.ammoId);
        std::string const ammoName = "§6"+(entry ? tr(entry->index.name) : itemName(packs,ammo,locale))+"§r";
        out.lines.push_back(indent+ammoName);
        int chamber=state.chamber && data.bolt!=Bolt::OpenBolt ? 1 : 0;
        int current=std::max(0,state.ammo)+chamber,max=std::max(0,state.capacity.value_or(data.ammoAmount))+chamber;
        auto count=display && display->ammoPercent ? percent(double(current)/std::max(1,max),0)
            : std::to_string(current)+"/"+std::to_string(max);
        if (state.dummy) count+=" ("+std::to_string(std::max(0,*state.dummy))+")";
        std::string const countText = (data.reload.type==FeedType::Inventory ? "§e"+tr("tooltip.tacz.gun.inventory_mode") : "§8"+count)+"§r";
        out.lines.push_back(std::string(out.ammoIcon ? "     " : "")+countText);

        float const indentPx = out.ammoIcon ? 20.f : 0.f;
        size_t const anchor = out.rich.lines.size();
        out.rich.lines.push_back(TooltipLine{ammoName, sectionGap(4.f), indentPx});
        if (out.ammoIcon) {
            out.rich.icons.push_back(TooltipIconEntry{*out.ammoIcon, anchor, 0.f, 0.f, 16.f});
        }
        out.rich.lines.push_back(TooltipLine{countText, 0.f, indentPx});
    }
    auto adjust=data.fireModeAdjustFor(state.mode);
    auto const& extra=data.bullet.extraDamage;
    double damage=extra && !extra->damageAdjust.empty() ? extra->damageAdjust.front().damage : data.bullet.damage;
    if (adjust) damage+=adjust->damage;
    damage *= std::max(0.0, state.damageMultiplier);
    if (shown(2)) {
        std::string l1 = "§8"+tr("tooltip.tacz.gun.level")+"§50 (MAX)§r"; // ModernKineticGunItem: level=maxLevel=0
        std::string l2 = "§8"+tr("tooltip.tacz.gun.type")+"§b"+type+"§r";
        auto damageText=decimal(damage,2);
        bool perProjectile = true;
        if (display) {
            if (auto style = display->raw.find("damage_style"); style != display->raw.end() && style->is_string()) {
                perProjectile = (*style == "per_projectile");
            }
        }
        if (perProjectile && data.bullet.bulletAmount > 1)
            damageText=decimal(damage/data.bullet.bulletAmount,2)+"x"+std::to_string(data.bullet.bulletAmount);
        if (data.bullet.explosion && data.bullet.explosion->explode)
            damageText+=" + "+decimal(data.bullet.explosion->damage * std::max(0.0, state.damageMultiplier),2)+tr("tooltip.tacz.gun.explosion");
        std::string l3 = "§8"+tr("tooltip.tacz.gun.damage")+"§b"+damageText+"§r";
        out.lines.push_back(l1); out.lines.push_back(l2); out.lines.push_back(l3);
        out.rich.lines.push_back(TooltipLine{std::move(l1), sectionGap(4.f), 0.f});
        out.rich.lines.push_back(TooltipLine{std::move(l2), 0.f, 0.f});
        out.rich.lines.push_back(TooltipLine{std::move(l3), 0.f, 0.f});
    }
    if (shown(3)) {
        double armor=extra ? std::clamp((double(extra->armorIgnore)+(adjust ? adjust->armorIgnore : 0))*std::max(0.0, state.armorIgnoreMultiplier),0.,1.) : 0;
        double head=(extra ? double(extra->headShotMultiplier)+(adjust ? adjust->headShotMultiplier : 0) : 1)*std::max(0.0, state.headShotMultiplier);
        std::string l1 = "§6"+argument(tr("tooltip.tacz.gun.armor_ignore"),percent(armor))+"§r";
        std::string l2 = "§6"+argument(tr("tooltip.tacz.gun.head_shot_multiplier"),percent(head))+"§r";
        double const weightPenalty = state.weightSpeedMultiplier > 0.0 ? (-state.weightSpeedMultiplier * data.weight) : 0.0;
        std::string l3 = "§c"+argument(tr("tooltip.tacz.gun.movement_speed"),percent(weightPenalty,1))+"§r";
        out.lines.push_back(l1); out.lines.push_back(l2); out.lines.push_back(l3);
        out.rich.lines.push_back(TooltipLine{std::move(l1), sectionGap(4.f), 0.f});
        out.rich.lines.push_back(TooltipLine{std::move(l2), 0.f, 0.f});
        out.rich.lines.push_back(TooltipLine{std::move(l3), 0.f, 0.f});
    }
    if (shown(4)) {
        std::string const refitLabel = state.refitKey.empty() ? std::string("Z") : state.refitKey;
        std::string tipLine = "§e§o"+argument(tr("tooltip.tacz.gun.tips"),refitLabel)+"§r";
        out.lines.push_back(tipLine);
        out.rich.lines.push_back(TooltipLine{std::move(tipLine), sectionGap(4.f), 0.f});
    }
    bool const hasPackInfo = shown(5) && !packName.empty();
    if (hasPackInfo) {
        std::string pLine = "§9§o"+packName+"§r";
        out.lines.push_back(pLine);
        out.rich.lines.push_back(TooltipLine{std::move(pLine), sectionGap(4.f), 0.f});
    }
    std::string footer = "§9"+type+"§r"; // creative/type footer as in the Java inventory tooltip
    out.lines.push_back(footer);
    out.rich.lines.push_back(TooltipLine{std::move(footer), hasPackInfo ? 2.f : sectionGap(4.f), 0.f});
    return out;
}
std::optional<std::string_view> customBlockTitlePrefix(std::string_view blockTypeName) {
    if (blockTypeName=="tacz:ammo_storage_gold") return std::string_view{"§e"};
    if (blockTypeName=="tacz:ammo_storage_diamond") return std::string_view{"§b"};
    if (blockTypeName=="tacz:gun_pegboard" || blockTypeName=="tacz:glow_gun_pegboard"
        || blockTypeName=="tacz:gun_display_case" || blockTypeName=="tacz:ammo_storage") {
        return std::string_view{""};
    }
    return std::nullopt;
}
std::optional<std::string_view> customBlockNameKey(std::string_view blockTypeName) {
    if (blockTypeName=="tacz:gun_pegboard") return std::string_view{"block.tacz.gun_pegboard"};
    if (blockTypeName=="tacz:glow_gun_pegboard") return std::string_view{"block.tacz.glow_gun_pegboard"};
    if (blockTypeName=="tacz:gun_display_case") return std::string_view{"block.tacz.gun_display_case"};
    if (blockTypeName=="tacz:ammo_storage") return std::string_view{"block.tacz.ammo_storage"};
    if (blockTypeName=="tacz:ammo_storage_gold") return std::string_view{"block.tacz.ammo_storage_gold"};
    if (blockTypeName=="tacz:ammo_storage_diamond") return std::string_view{"block.tacz.ammo_storage_diamond"};
    return std::nullopt;
}
std::optional<CustomBlockTooltipResult> buildCustomBlockTooltip(
    GunPackRegistry const&         packs,
    std::string_view               blockTypeName,
    std::string const&             locale,
    CustomBlockTooltipInput const& input
) {
    auto const prefix = customBlockTitlePrefix(blockTypeName);
    auto const key    = customBlockNameKey(blockTypeName);
    if (!prefix || !key) return std::nullopt;

    std::string const title = input.customName.empty()
                                ? lookupTranslation(packs.languages(), std::string(*key), locale)
                                : input.customName;
    std::string const color = prefix->empty() ? std::string{"§f"} : std::string{*prefix};
    CustomBlockTooltipResult result;
    std::string&             text = result.text;
    std::string const titleLine = (input.customName.empty() ? ("§r" + color) : ("§r§o" + color)) + title + "§r";
    text = titleLine;
    result.rich.lines.push_back(TooltipLine{titleLine, 0.f, 0.f});

    if (blockTypeName == "tacz:gun_pegboard" || blockTypeName == "tacz:glow_gun_pegboard") {
        std::string const l1 = "§r§7" + lookupTranslation(packs.languages(), "tooltip.tacz.gun_pegboard.dye", locale) + "§r";
        std::string const l2 = "§r§7" + lookupTranslation(packs.languages(), "tooltip.tacz.gun_pegboard.link_color", locale) + "§r";
        text += "\n" + l1 + "\n" + l2;
        result.rich.lines.push_back(TooltipLine{l1, 2.f, 0.f});
        result.rich.lines.push_back(TooltipLine{l2, 0.f, 0.f});
        if (input.pegboardColor) {
            appendDyedTooltipLine(text, result.rich, packs, locale, *input.pegboardColor, input.showAdvancedColorHex);
        }
    } else if (blockTypeName == "tacz:gun_display_case") {
        std::string const l1 = "§r§7" + lookupTranslation(packs.languages(), "tooltip.tacz.gun_display_case", locale) + "§r";
        text += "\n" + l1;
        result.rich.lines.push_back(TooltipLine{l1, 2.f, 0.f});
    } else {
        std::string const l1 = "§r§7" + lookupTranslation(packs.languages(), "tooltip.tacz.ammo_storage.description", locale) + "§r";
        std::string const l2 = "§r§7" + lookupTranslation(packs.languages(), "tooltip.tacz.ammo_storage.description.extra", locale) + "§r";
        text += "\n" + l1 + "\n" + l2;
        result.rich.lines.push_back(TooltipLine{l1, 2.f, 0.f});
        result.rich.lines.push_back(TooltipLine{l2, 0.f, 0.f});
        if (!input.ammoStorageJson.empty()) {
            if (auto state = model::ammostorage::decodeJson(input.ammoStorageJson)) {
                size_t const shown = std::min<size_t>(5, state->entries.size());
                for (size_t i = 0; i < shown; ++i) {
                    auto const&                e    = state->entries[i];
                    auto const                 aid  = ResourceId::parse(e.key.ammoId);
                    std::optional<std::string> icon = aid ? itemIcon(packs, {ItemKind::Ammo, *aid}) : std::nullopt;
                    std::string                ammoName = e.key.ammoId;
                    if (aid) {
                        auto const entry = packs.ammo(*aid);
                        ammoName         = entry ? packs.localize(entry->index.name, locale)
                                                 : itemName(packs, {ItemKind::Ammo, *aid}, locale);
                    }
                    if (icon) {
                        result.ammoIcons.push_back(*icon);
                    }
                    std::string const nameLine  = "§r§6" + ammoName + "§r";
                    std::string const countLine = "§r§8"
                        + formatIntArgument(lookupTranslation(packs.languages(), "tooltip.tacz.ammo_box.count", locale), e.count)
                        + "§r";
                    text += "\n" + (icon ? std::string(AmmoIconMarker) + "     " : std::string{}) + "§r§6" + ammoName;
                    text += "\n" + (icon ? std::string{"     "} : std::string{}) + "§r§8"
                          + formatIntArgument(
                              lookupTranslation(packs.languages(), "tooltip.tacz.ammo_box.count", locale),
                              e.count
                          );
                    float const indent = icon ? 20.f : 0.f;
                    size_t const anchor = result.rich.lines.size();
                    result.rich.lines.push_back(TooltipLine{nameLine, i == 0 ? 4.f : 7.f, indent});
                    if (icon) {
                        result.rich.icons.push_back(TooltipIconEntry{*icon, anchor, 0.f, 1.f, 16.f});
                    }
                    result.rich.lines.push_back(TooltipLine{countLine, 1.f, indent});
                }
                if (state->entries.size() > 5) {
                    int64_t const remaining = static_cast<int64_t>(state->entries.size() - 5);
                    std::string   more      = lookupTranslation(packs.languages(), "container.shulkerBox.more", locale);
                    if (more != "container.shulkerBox.more") {
                        more = formatIntArgument(std::move(more), remaining);
                    } else if (isChineseLocale(locale)) {
                        more = "还有 " + std::to_string(remaining) + " 个...";
                    } else {
                        more = "and " + std::to_string(remaining) + " more...";
                    }
                    text += "\n§r§7§o" + more;
                    result.rich.lines.push_back(TooltipLine{"§r§7§o" + more + "§r", 3.f, 0.f});
                }
            }
        }
    }
    for (size_t i = 0; i < input.lore.size(); ++i) {
        std::string const loreLine = "§r§5§o" + input.lore[i];
        text += "\n" + loreLine;
        result.rich.lines.push_back(TooltipLine{loreLine + "§r", i == 0 ? 4.f : 0.f, 0.f});
    }
    if (text.ends_with("§r")) {
        text.erase(text.size() - std::string_view{"§r"}.size());
    }
    return result;
}
std::optional<std::string> buildCustomBlockTooltipText(
    GunPackRegistry const&         packs,
    std::string_view               blockTypeName,
    std::string const&             locale,
    CustomBlockTooltipInput const& input
) {
    auto res = buildCustomBlockTooltip(packs, blockTypeName, locale, input);
    return res ? std::optional<std::string>{std::move(res->text)} : std::nullopt;
}
RichTooltip buildPackBlockRichTooltip(
    GunPackRegistry const&       packs,
    ResourceId const&            blockId,
    std::string const&           locale,
    std::string const&           customName,
    std::span<std::string const> lore
) {
    RichTooltip rich;
    auto const* block = packs.block(blockId);
    if (!block) return rich;
    std::string const title = customName.empty()
                                ? lookupTranslation(packs.languages(), block->index.name, locale)
                                : customName;
    rich.lines.push_back(TooltipLine{(customName.empty() ? "§r§f" : "§r§o§f") + title + "§r", 0.f, 0.f});
    bool hasDesc = false;
    if (block->index.tooltip) {
        std::string const desc = lookupTranslation(packs.languages(), *block->index.tooltip, locale);
        size_t const      before = rich.lines.size();
        splitMultilineLines(desc, "§r§7", rich, 2.f);
        hasDesc = rich.lines.size() > before;
    }
    for (size_t i = 0; i < lore.size(); ++i) {
        rich.lines.push_back(TooltipLine{"§r§7" + lore[i] + "§r", i == 0 ? (hasDesc ? 4.f : 2.f) : 0.f, 0.f});
    }
    if (auto const* info = packs.packInfo(blockId.ns)) {
        auto packTitle = stripFormatting(lookupTranslation(packs.languages(), info->name, locale));
        if (!packTitle.empty()) {
            rich.lines.push_back(TooltipLine{"§r§9§o" + packTitle + "§r", 6.f, 0.f});
        }
    }
    return rich;
}
std::string packBlockTooltipText(RichTooltip const& rich) {
    std::string text;
    for (auto const& line : rich.lines) {
        if (!text.empty()) text += '\n';
        text += line.text;
    }
    return text;
}
AmmoBoxTooltipResult buildAmmoBoxTooltip(
    GunPackRegistry const&     packs,
    std::string const&         locale,
    AmmoBoxTooltipInput const& input
) {
    std::string_view nameKey = "item.tacz.ammo_box.iron";
    std::string_view color   = "§f";
    if (input.allTypeCreative) {
        nameKey = "item.tacz.ammo_box.all_type_creative";
        color   = "§5";
    } else if (input.creative) {
        nameKey = "item.tacz.ammo_box.creative";
        color   = "§5";
    } else if (input.level == 1) {
        nameKey = "item.tacz.ammo_box.gold";
        color   = "§e";
    } else if (input.level == 2) {
        nameKey = "item.tacz.ammo_box.diamond";
        color   = "§b";
    }

    std::string const    title = input.customName.empty()
                                   ? lookupTranslation(packs.languages(), std::string(nameKey), locale)
                                   : input.customName;
    AmmoBoxTooltipResult result;
    std::string&         text  = result.text;
    text = (input.customName.empty() ? ("§r" + std::string(color)) : ("§r§o" + std::string(color))) + title + "§r";
    result.rich.lines.push_back(TooltipLine{text, 0.f, 0.f});

    bool const hasStoredAmmo = input.ammoId.has_value() && !input.ammoId->ns.empty() && !input.ammoId->path.empty()
                            && !(input.ammoId->ns == "tacz" && input.ammoId->path == "empty")
                            && (input.creative || input.ammoCount > 0);
    if (hasStoredAmmo) {
        result.ammoIcon      = itemIcon(packs, {ItemKind::Ammo, *input.ammoId});
        auto const  entry    = packs.ammo(*input.ammoId);
        std::string ammoName = entry ? packs.localize(entry->index.name, locale)
                                     : itemName(packs, {ItemKind::Ammo, *input.ammoId}, locale);
        std::string const indent1 = result.ammoIcon ? (std::string(AmmoIconMarker) + "     ") : std::string{};
        std::string const indent2 = result.ammoIcon ? std::string{"     "} : std::string{};
        std::string const nameLine = "§r§6" + ammoName + "§r";
        std::string const countLine = input.creative
            ? "§r§8∞§r"
            : ("§r§8" + formatIntArgument(lookupTranslation(packs.languages(), "tooltip.tacz.ammo_box.count", locale), input.ammoCount) + "§r");
        text += "\n" + indent1 + nameLine;
        text += "\n" + indent2 + countLine;

        float const indent = result.ammoIcon ? 20.f : 0.f;
        size_t const anchor = result.rich.lines.size();
        result.rich.lines.push_back(TooltipLine{nameLine, 6.f, indent});
        if (result.ammoIcon) {
            result.rich.icons.push_back(TooltipIconEntry{*result.ammoIcon, anchor, 0.f, 1.f, 16.f});
        }
        result.rich.lines.push_back(TooltipLine{countLine, 1.f, indent});
    }

    float const usageGap = hasStoredAmmo ? 3.f : 2.f;
    if (input.allTypeCreative) {
        std::string const u1 = "§r§6" + lookupTranslation(packs.languages(), "tooltip.tacz.ammo_box.usage.all_type_creative", locale) + "§r";
        text += "\n" + u1;
        result.rich.lines.push_back(TooltipLine{u1, usageGap, 0.f});
    } else if (input.creative) {
        std::string const u1 = "§r§e" + lookupTranslation(packs.languages(), "tooltip.tacz.ammo_box.usage.creative.1", locale) + "§r";
        std::string const u2 = "§r§e" + lookupTranslation(packs.languages(), "tooltip.tacz.ammo_box.usage.creative.2", locale) + "§r";
        text += "\n" + u1 + "\n" + u2;
        result.rich.lines.push_back(TooltipLine{u1, usageGap, 0.f});
        result.rich.lines.push_back(TooltipLine{u2, 0.f, 0.f});
    } else {
        std::string const u1 = "§r§7" + lookupTranslation(packs.languages(), "tooltip.tacz.ammo_box.usage.deposit", locale) + "§r";
        std::string const u2 = "§r§7" + lookupTranslation(packs.languages(), "tooltip.tacz.ammo_box.usage.remove", locale) + "§r";
        text += "\n" + u1 + "\n" + u2;
        result.rich.lines.push_back(TooltipLine{u1, usageGap, 0.f});
        result.rich.lines.push_back(TooltipLine{u2, 0.f, 0.f});
    }

    if (input.color) {
        appendDyedTooltipLine(text, result.rich, packs, locale, *input.color, input.showAdvancedColorHex);
    }
    for (size_t i = 0; i < input.lore.size(); ++i) {
        std::string const loreLine = "§r§5§o" + input.lore[i];
        text += "\n" + loreLine;
        result.rich.lines.push_back(TooltipLine{loreLine + "§r", i == 0 ? 4.f : 0.f, 0.f});
    }
    if (text.ends_with("§r")) {
        text.erase(text.size() - std::string_view{"§r"}.size());
    }
    return result;
}
std::string buildAmmoBoxTooltipText(
    GunPackRegistry const&     packs,
    std::string const&         locale,
    AmmoBoxTooltipInput const& input
) {
    return buildAmmoBoxTooltip(packs, locale, input).text;
}
}
