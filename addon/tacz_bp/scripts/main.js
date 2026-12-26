const nativeBridge = globalThis.__taczAndroidBridge_81d2b953;
import "./ammo_storage.js";
import { isAmmunition, isStoredItem } from "./ammunition.js";
import "./target_cart.js";
import "./displays.js";
import { registerWorkbenches } from "./workbenches.js";
import { emitBlockImpact } from "./impacts.js";
import * as MC from "@minecraft/server";
const { world, system, EntityDamageCause, ItemStack } = MC;
import { ActionFormData, ModalFormData, FormCancelationReason } from "@minecraft/server-ui";
import { TACZ_RECIPES } from "./recipes.js";
import { GUN_PROFILES } from "./gun_profiles.js";
import { PACK_GUNS, PACK_ATTACHMENTS, PACK_AMMO } from "./pack_profiles.js";
import { hasCreativeAmmo, selectedCreativeCaliber } from "./creative_ammo.js";
import { updateHeldPresentation, forgetHeldPresentation, playGunAction, toggleSling, setGunStance, shotOrigin } from "./gun_presentation.js";
import { hitTarget, registerTarget, toggleTarget } from "./target.js";

delete globalThis.__taczAndroidBridge_81d2b953;

const MAX_ACTIVE_BULLETS = 160;
const TICK_DT = 0.05;
const DEG_TO_RAD = Math.PI / 180.0;

const defaultOptions = Object.freeze({
    destroyGlass: true,
    explosiveBreaksBlocks: true,
    igniteBlock: true,
    igniteEntity: true,
    creativeConsumeAmmo: false,
    soundAlertDistance: 64,
    targetSoundDistance: 128,
    damageCounterResetSec: 5,
    hitMarkerEnable: true,
    killAmountEnable: true,
    thermalView: false,
    native: false
});
const optionsByPlayer = new Map();
const workbenchSessions = new Map();
const gunProfile = id => typeof id === "string" && Object.hasOwn(GUN_PROFILES, id)
    ? (PACK_GUNS[id] ?? GUN_PROFILES[id]) : PACK_GUNS[id];
const itemForAmmo = id => {
    if (!id) return "";
    const [namespace, path] = id.includes(":") ? id.split(":") : ["tacz", id];
    return namespace + ":ammo_" + path;
};
const ammoIds = Object.keys(PACK_AMMO).concat(TACZ_RECIPES.ammo.map(recipe => recipe.id));
const optionsFor = (player) => optionsByPlayer.get(player?.id) ?? defaultOptions;

function notifyNative(player, token) {
    try { return nativeBridge?.(player.id, token) === true; }
    catch { return false; }
}

const bullets = [];

const lastInteractTick = new Map();

const targetStats = new Map();

const TAG_ITEMS = {
    "forge:dusts/glowstone": ["minecraft:glowstone_dust"],
    "forge:dusts/redstone": ["minecraft:redstone"],
    "forge:gems/amethyst": ["minecraft:amethyst_shard"],
    "forge:gems/diamond": ["minecraft:diamond"],
    "forge:gems/lapis": ["minecraft:lapis_lazuli"],
    "forge:gems/quartz": ["minecraft:quartz"],
    "forge:gunpowder": ["minecraft:gunpowder"],
    "forge:ingots/copper": ["minecraft:copper_ingot"],
    "forge:ingots/gold": ["minecraft:gold_ingot"],
    "forge:ingots/iron": ["minecraft:iron_ingot"],
    "forge:ingots/netherite": ["minecraft:netherite_ingot"],
    "forge:leather": ["minecraft:leather"],
    "forge:nuggets/iron": ["minecraft:iron_nugget"],
    "forge:rods/blaze": ["minecraft:blaze_rod"],
    "forge:rods/wooden": ["minecraft:stick"],
    "forge:glass": [
        "minecraft:glass", "minecraft:tinted_glass", "minecraft:glass_pane",
        "minecraft:white_stained_glass", "minecraft:light_gray_stained_glass", "minecraft:gray_stained_glass",
        "minecraft:black_stained_glass", "minecraft:brown_stained_glass", "minecraft:red_stained_glass",
        "minecraft:orange_stained_glass", "minecraft:yellow_stained_glass", "minecraft:lime_stained_glass",
        "minecraft:green_stained_glass", "minecraft:cyan_stained_glass", "minecraft:light_blue_stained_glass",
        "minecraft:blue_stained_glass", "minecraft:purple_stained_glass", "minecraft:magenta_stained_glass",
        "minecraft:pink_stained_glass", "minecraft:stained_glass",
    ],
    "minecraft:logs": [
        "minecraft:oak_log", "minecraft:spruce_log", "minecraft:birch_log", "minecraft:jungle_log",
        "minecraft:acacia_log", "minecraft:dark_oak_log", "minecraft:mangrove_log", "minecraft:cherry_log",
        "minecraft:pale_oak_log", "minecraft:crimson_stem", "minecraft:warped_stem",
        "minecraft:stripped_oak_log", "minecraft:stripped_spruce_log", "minecraft:stripped_birch_log",
        "minecraft:stripped_jungle_log", "minecraft:stripped_acacia_log", "minecraft:stripped_dark_oak_log",
        "minecraft:stripped_mangrove_log", "minecraft:stripped_cherry_log", "minecraft:stripped_pale_oak_log",
        "minecraft:stripped_crimson_stem", "minecraft:stripped_warped_stem",
        "minecraft:oak_wood", "minecraft:spruce_wood", "minecraft:birch_wood", "minecraft:jungle_wood",
        "minecraft:acacia_wood", "minecraft:dark_oak_wood", "minecraft:mangrove_wood", "minecraft:cherry_wood",
        "minecraft:pale_oak_wood", "minecraft:crimson_hyphae", "minecraft:warped_hyphae",
        "minecraft:log", "minecraft:log2", "minecraft:bamboo_block",
    ],
    "minecraft:planks": [
        "minecraft:oak_planks", "minecraft:spruce_planks", "minecraft:birch_planks", "minecraft:jungle_planks",
        "minecraft:acacia_planks", "minecraft:dark_oak_planks", "minecraft:mangrove_planks",
        "minecraft:cherry_planks", "minecraft:pale_oak_planks", "minecraft:bamboo_planks",
        "minecraft:crimson_planks", "minecraft:warped_planks", "minecraft:planks",
    ],
    "minecraft:wool": [
        "minecraft:white_wool", "minecraft:light_gray_wool", "minecraft:gray_wool", "minecraft:black_wool",
        "minecraft:brown_wool", "minecraft:red_wool", "minecraft:orange_wool", "minecraft:yellow_wool",
        "minecraft:lime_wool", "minecraft:green_wool", "minecraft:cyan_wool", "minecraft:light_blue_wool",
        "minecraft:blue_wool", "minecraft:purple_wool", "minecraft:magenta_wool", "minecraft:pink_wool",
        "minecraft:wool",
    ],
};

const TAG_LABELS = {
    "forge:dusts/glowstone": "Glowstone Dust",
    "forge:dusts/redstone": "Redstone",
    "forge:gems/amethyst": "Amethyst Shard",
    "forge:gems/diamond": "Diamond",
    "forge:gems/lapis": "Lapis Lazuli",
    "forge:gems/quartz": "Nether Quartz",
    "forge:glass": "Glass",
    "forge:gunpowder": "Gunpowder",
    "forge:ingots/copper": "Copper Ingot",
    "forge:ingots/gold": "Gold Ingot",
    "forge:ingots/iron": "Iron Ingot",
    "forge:ingots/netherite": "Netherite Ingot",
    "forge:leather": "Leather",
    "forge:nuggets/iron": "Iron Nugget",
    "forge:rods/blaze": "Blaze Rod",
    "forge:rods/wooden": "Stick",
    "minecraft:logs": "Any Log",
    "minecraft:planks": "Any Planks",
    "minecraft:wool": "Any Wool",
};

const CAT_LABELS = {

    rifle: "Assault Rifles",
    pistol: "Pistols",
    sniper: "Sniper Rifles",
    shotgun: "Shotguns",
    smg: "SMGs",
    mg: "Machine Guns (LMG)",
    dmr: "Marksman (DMR)",
    rpg: "Launchers (RPG)",

    scope: "Optics & Scopes",
    muzzle: "Muzzles & Suppressors",
    stock: "Stocks",
    grip: "Foregrips",
    laser: "Tactical Lasers",
    extended_mag: "Magazines & Ammo Mods",

    rifle_ammo: "Rifle Ammo",
    pistol_ammo: "Pistol Ammo",
    sniper_ammo: "Sniper Ammo",
    shotgun_shells: "Shotgun Shells",
    heavy_ammo: "Heavy & Launcher",
    ammo: "Ammunition",
};

function isEntityValid(e) {
    if (!e) return false;
    try {
        return e.isValid;
    } catch {
        return false;
    }
}

function isCreativeOrSpec(player) {
    try {
        const gm = typeof player.getGameMode === "function" ? String(player.getGameMode()).toLowerCase() : "";
        return gm === "creative" || gm === "spectator";
    } catch {
        return false;
    }
}

function isGlassBlock(typeId) {
    if (!typeId) return false;
    return (
        typeId === "minecraft:glass" ||
        typeId === "minecraft:glass_pane" ||
        typeId === "minecraft:tinted_glass" ||
        typeId === "minecraft:stained_glass" ||
        typeId === "minecraft:stained_glass_pane" ||
        typeId.endsWith("_stained_glass") ||
        typeId.endsWith("_stained_glass_pane")
    );
}

function prettyItemName(id) {
    const raw = id.includes(":") ? id.split(":").pop() : id;
    return raw.replace(/_/g, " ").replace(/\b\w/g, (c) => c.toUpperCase());
}

function matLabel(m) {
    if (m.t) return TAG_LABELS[m.t] || prettyItemName(m.t.split("/").pop());
    return prettyItemName(m.i || "unknown");
}

function matMatchesItem(m, item) {
    if (!item || !item.typeId) return false;
    const tid = item.typeId;
    if (m.i) return tid === m.i;
    if (m.t) {
        const list = TAG_ITEMS[m.t];
        if (list && list.includes(tid)) return true;

        if (m.t === "minecraft:logs" && (tid.endsWith("_log") || tid.endsWith("_stem") || tid.endsWith("_wood"))) return true;
        if (m.t === "minecraft:planks" && tid.endsWith("_planks")) return true;
        if (m.t === "minecraft:wool" && tid.endsWith("_wool")) return true;
        if (m.t === "forge:glass" && isGlassBlock(tid)) return true;
        try {
            if (typeof item.hasTag === "function" && item.hasTag(m.t)) return true;
        } catch {

        }
    }
    return false;
}

function countMaterial(container, m) {
    let total = 0;
    const limit = Math.min(36, container.size);
    for (let s = 0; s < limit; s++) {
        const it = container.getItem(s);
        if (it && matMatchesItem(m, it)) total += it.amount;
    }
    return total;
}

function canCraftRecipe(container, recipe, mult = 1) {
    for (const m of recipe.m) {
        if (countMaterial(container, m) < m.c * mult) return false;
    }
    return true;
}

function maxCraftableBatches(container, recipe, cap = 16) {
    let best = cap;
    for (const m of recipe.m) {
        const have = countMaterial(container, m);
        best = Math.min(best, Math.floor(have / m.c));
        if (best <= 0) return 0;
    }
    return best;
}

function consumeMaterial(container, m, amount) {
    let rem = amount;
    const limit = Math.min(36, container.size);
    for (let s = 0; s < limit && rem > 0; s++) {
        const it = container.getItem(s);
        if (!it || !matMatchesItem(m, it)) continue;
        const take = Math.min(rem, it.amount);
        rem -= take;
        if (it.amount - take <= 0) {
            container.setItem(s, undefined);
        } else {
            it.amount -= take;
            container.setItem(s, it);
        }
    }
    return rem === 0;
}

function giveOrDropItem(player, typeId, totalCount) {
    const inv = player.getComponent("minecraft:inventory")?.container;
    let rem = Math.max(1, Math.trunc(totalCount));
    while (rem > 0) {
        const probe = new ItemStack(typeId, 1);
        const maxStk = Math.max(1, Math.min(64, probe.maxAmount || 64));
        const chunk = Math.min(rem, maxStk);
        rem -= chunk;
        const stk = new ItemStack(typeId, chunk);
        let leftover = stk;
        if (inv) {
            try {
                leftover = inv.addItem(stk);
            } catch {
                leftover = stk;
            }
        }
        if (leftover && isEntityValid(player)) {
            try {
                player.dimension.spawnItem(leftover, player.location);
            } catch {

            }
        }
    }
}

function normalize(v) {
    const len = Math.sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (!Number.isFinite(len) || len < 1e-6) return { x: 0, y: 0, z: 1 };
    return { x: v.x / len, y: v.y / len, z: v.z / len };
}

function applySpread(view, spread) {
    const jitter = () => 0.0172275 * spread * (Math.random() - Math.random());
    return { x: view.x + jitter(), y: view.y + jitter(), z: view.z + jitter() };
}

function safeParticle(dim, id, pos) {
    try {
        dim.spawnParticle(id, pos);
    } catch {

    }
}

function safeActionBar(player, text) {
    if (!isEntityValid(player)) return;
    try {
        player.onScreenDisplay?.setActionBar(text);
    } catch {

    }
}

function safeKnockback(entity, dirX, dirZ, horiz, vert) {
    if (horiz <= 0.001 && vert <= 0.001) return;
    const hl = Math.sqrt(dirX * dirX + dirZ * dirZ);
    const nx = hl > 1e-4 ? dirX / hl : 0;
    const nz = hl > 1e-4 ? dirZ / hl : 0;
    try {
        entity.applyKnockback(nx, nz, horiz, vert);
    } catch {
        try {
            entity.applyKnockback({ x: nx * horiz, z: nz * horiz }, vert);
        } catch {

        }
    }
}

function safeHitFeedback(shooter, headshot, killed) {
    if (!isEntityValid(shooter)) return;
    const cfg = optionsFor(shooter);
    if (killed && !cfg.killAmountEnable && !cfg.hitMarkerEnable) return;
    if (!killed && !cfg.hitMarkerEnable) return;
    try {
        if (killed) {

            shooter.playSound("tacz.kill", { volume: 0.9, pitch: headshot ? 1.12 : 1.0 });
        } else {

            shooter.playSound(headshot ? "tacz.head_hit" : "tacz.flesh_hit",
                { volume: headshot ? 0.95 : 0.8, pitch: 1.0 });
        }
    } catch {

    }

    if (cfg.hitMarkerEnable) {
        try {
            const marker = (killed ? "\u2064" : "\u2063") + (headshot ? "\u2064" : "\u2063");
            shooter.onScreenDisplay.setTitle(marker, {
                fadeInDuration: 0, stayDuration: 0, fadeOutDuration: 6
            });
        } catch {}
    }
    if (cfg.native && killed && cfg.killAmountEnable) notifyNative(shooter, "hf_count");
}

function holeFaceOf(fl) {

    const d = [fl.x, 1 - fl.x, fl.y, 1 - fl.y, fl.z, 1 - fl.z];
    let bi = 0;
    for (let i = 1; i < 6; ++i) if (d[i] < d[bi]) bi = i;
    return ['west', 'east', 'down', 'up', 'north', 'south'][bi];
}

function blockFacePoint(hit, face) {
    const point = {...hit.faceLocation};
    if (face === "east" && point.x < 0.0001) point.x = 1;
    if (face === "up" && point.y < 0.0001) point.y = 1;
    if (face === "south" && point.z < 0.0001) point.z = 1;
    return point;
}

function recordTargetHit(key, label, dim, hitPos, shooter, rawDmg, bullseye, hsMult) {
    const nowTick = system.currentTick;
    const cfg = optionsFor(shooter);
    const resetTicks = Math.max(20, cfg.damageCounterResetSec * 20);
    let st = targetStats.get(key);
    if (!st || (nowTick - st.lastTick) > resetTicks) {
        st = { total: 0, hits: 0, firstTick: nowTick, lastTick: nowTick, bullseyes: 0 };
        targetStats.set(key, st);
    }
    const effDmg = bullseye ? rawDmg * hsMult : rawDmg;
    st.total += effDmg;
    st.hits += 1;
    if (bullseye) st.bullseyes += 1;
    st.lastTick = nowTick;

    if (targetStats.size > 128) {
        for (const [k, v] of targetStats.entries()) {
            if ((nowTick - v.lastTick) > resetTicks * 2) targetStats.delete(k);
        }
    }

    safeParticle(dim, bullseye ? "minecraft:critical_hit_emitter" : "minecraft:basic_smoke_particle", hitPos);

    let dist = 0;
    if (isEntityValid(shooter)) {
        try {
            const eye = shooter.getHeadLocation();
            const dx = hitPos.x - eye.x;
            const dy = hitPos.y - eye.y;
            const dz = hitPos.z - eye.z;
            dist = Math.sqrt(dx * dx + dy * dy + dz * dz);
        } catch {
            dist = 0;
        }
    }

    const maxDist = Math.max(16, cfg.targetSoundDistance);
    const pitch = bullseye ? 1.28 + Math.random() * 0.12 : 0.90 + Math.random() * 0.15;
    if (isEntityValid(shooter) && dist <= maxDist) {
        const vol = Math.max(0.25, Math.min(1.0, 1.0 - (dist / (maxDist * 1.25))));
        try {
            shooter.playSound("tacz.target_block_hit", { volume: vol, pitch });
        } catch {
            try {
                shooter.playSound("note.bell", { volume: vol * 0.7, pitch: pitch * 1.2 });
            } catch {

            }
        }
    }

    if (isEntityValid(shooter)) {
        const elapsedSec = Math.max(0.25, (nowTick - st.firstTick) * TICK_DT);
        const dps = st.hits > 1 ? (st.total / elapsedSec) : effDmg;
        const zone = bullseye ? "§6✦ BULLSEYE" : `§b◎ ${label}`;
        safeActionBar(
            shooter,
            `${zone} §7(${dist.toFixed(1)}m) §8| §e+${effDmg.toFixed(1)} §8| §aΣ ${st.total.toFixed(1)} §7(${st.hits}x · ${dps.toFixed(1)} DPS)`
        );
    }
}

function readHealth(entity) {
    try {
        const hp = entity.getComponent("minecraft:health");
        return hp ? hp.currentValue : null;
    } catch {
        return null;
    }
}

function isDamageableTarget(target) {
    if (!isEntityValid(target)) return false;
    const typeId = target.typeId || "";
    if (typeId === "minecraft:item" || typeId === "minecraft:xp_orb" || typeId === "tacz:bullet" || typeId === "tacz:target_upper" || typeId.startsWith("tacz:block_impact") ||
        typeId === "tacz:display_item" || typeId === "tacz:statue_render" || typeId === "tacz:attachment_workbench_render" || typeId === "minecraft:arrow") {
        return false;
    }
    return true;
}

function applyBulletDamageNow(target, shooter, dmg, armorIgnore, headshot, hitPos, dir, knockback, igniteEnt) {
    if (!isDamageableTarget(target) || dmg <= 0.01) return false;

    const hpBefore = readHealth(target);
    const wasAlive = hpBefore === null || hpBefore > 0;
    const validShooter = isEntityValid(shooter);
    const source = validShooter ? { damagingEntity: shooter } : {};
    const normalCause = validShooter ? EntityDamageCause.entityAttack : EntityDamageCause.projectile;
    const normalDamage = amount => target.applyDamage(amount, { cause: normalCause, ...source });

    let applied = false;
    try {
        if (armorIgnore >= 0.99 && !validShooter) {
            applied = target.applyDamage(dmg, { cause: EntityDamageCause.override });
        } else if (armorIgnore > 0.01 && validShooter && (hpBefore === null || dmg < hpBefore)) {
            const pierce = dmg * Math.min(1, armorIgnore);
            const normal = dmg - pierce;
            if (normal > 0.05) applied = normalDamage(normal);
            if (isEntityValid(target) && (readHealth(target) ?? 1) > 0) {
                const rest = applied ? pierce : dmg;
                applied = target.applyDamage(rest, { cause: EntityDamageCause.override, ...source }) || applied;
            }
        } else {
            applied = normalDamage(dmg);
        }
    } catch {
        if (!applied && isEntityValid(target)) {
            try { applied = normalDamage(dmg); } catch {}
        }
    }

    if (!applied) return false;

    if (igniteEnt && isEntityValid(target)) {
        try {
            target.setOnFire(4, true);
        } catch {

        }
    }

    if (knockback > 0.01) {
        safeKnockback(target, dir.x, dir.z, Math.min(2.2, knockback * 0.42), Math.min(0.42, 0.10 + knockback * 0.07));
    }

    let killed = false;
    if (wasAlive) {
        if (!isEntityValid(target)) {
            killed = true;
        } else {
            const hpAfter = readHealth(target);
            if (hpAfter !== null && hpAfter <= 0) killed = true;
        }
    }

    try {
        safeParticle(target.dimension, headshot ? "minecraft:critical_hit_emitter" : "minecraft:basic_smoke_particle", hitPos);
    } catch {

    }

    safeHitFeedback(shooter, headshot, killed);
    return true;
}

function flushHitBatch(batch) {
    if (!batch || batch.size === 0) return;
    for (const entry of batch.values()) {
        const armorIgn = entry.weight > 0 ? (entry.armorIgnSum / entry.weight) : 0;
        applyBulletDamageNow(
            entry.target,
            entry.shooter,
            entry.dmg,
            armorIgn,
            entry.headshot,
            entry.hitPos,
            entry.dir,
            entry.kb,
            entry.igniteEnt
        );
    }
    batch.clear();
}

function queueHit(batch, target, shooter, dmg, armorIgn, headshot, hitPos, dir, kb, igniteEnt) {
    if (!isDamageableTarget(target)) return false;
    const key = `${shooter?.id ?? "_"}:${target.id}`;
    const existing = batch.get(key);
    if (existing) {
        existing.dmg += dmg;
        existing.armorIgnSum += armorIgn * dmg;
        existing.weight += dmg;
        existing.headshot = existing.headshot || headshot;
        existing.igniteEnt = existing.igniteEnt || igniteEnt;
        existing.kb = Math.min(2.5, existing.kb + kb * 0.25);
        return true;
    }
    batch.set(key, {
        target,
        shooter,
        dmg,
        armorIgnSum: armorIgn * dmg,
        weight: dmg,
        headshot,
        hitPos,
        dir,
        kb,
        igniteEnt,
    });
    return true;
}

function triggerExplosion(dim, pos, bullet) {
    if (bullet.explRad <= 0.1) return;
    try {
        dim.createExplosion(pos, bullet.explRad, {
            causesFire: bullet.igniteBlock,
            breaksBlocks: bullet.breaksBlocks,
            source: isEntityValid(bullet.shooter) ? bullet.shooter : undefined,
        });
    } catch {

    }
}

function rayBoxDistance(origin, direction, distance, {center, extent}) {
    let enter = 0;
    let exit = distance;
    for (const axis of ["x", "y", "z"]) {
        const half = extent[axis] + (axis === "y" ? 0.008 : 0.018);
        const min = center[axis] - half - origin[axis];
        const max = center[axis] + half - origin[axis];
        const delta = direction[axis];
        if (Math.abs(delta) < 0.000001) {
            if (min > 0 || max < 0) return undefined;
            continue;
        }
        const a = min / delta;
        const b = max / delta;
        enter = Math.max(enter, Math.min(a, b));
        exit = Math.min(exit, Math.max(a, b));
        if (exit < enter) return undefined;
    }
    return enter;
}

function bulletEntityHits(bullet, start, direction, distance) {
    if (distance <= 0.001) return [];
    const valid = (entity) => entity && entity.id !== bullet.shooterId && !bullet.hitIds.has(entity.id) &&
        (entity.typeId === "tacz:target_minecart" || isDamageableTarget(entity));
    let hits = [];
    try {
        hits = bullet.dim.getEntitiesFromRay(start, direction, {maxDistance: distance}).filter(hit => valid(hit.entity));
    } catch {}

    if (!bullet.sweep || hits.length || bullet.age > 3) return hits;
    const end = {x: start.x + direction.x * distance, y: start.y + direction.y * distance,
        z: start.z + direction.z * distance};
    const corner = {x: Math.min(start.x, end.x) - 0.75, y: Math.min(start.y, end.y) - 1.25,
        z: Math.min(start.z, end.z) - 0.75};
    const size = {x: Math.abs(end.x - start.x) + 1.5, y: Math.abs(end.y - start.y) + 2.5,
        z: Math.abs(end.z - start.z) + 1.5};
    try {
        for (const entity of bullet.dim.getEntities({location: corner, volume: size, closest: 48})) {
            if (!valid(entity) || typeof entity.getAABB !== "function") continue;
            try {
                const box = entity.getAABB();
                const hit = rayBoxDistance(start, direction, distance, box);
                if (hit !== undefined && hit < distance) hits.push({entity, distance: hit});
            } catch {}
        }
    } catch {}
    return hits;
}

function stepBullet(b, hitBatch) {
    if (!b.dim) return false;
    b.age++;
    if (b.age > b.life) return false;
    if (b.explRad > 0.1 && b.age > b.fuse) {
        triggerExplosion(b.dim, b.pos, b);
        return false;
    }

    const stepX = b.vel.x * TICK_DT;
    const stepY = b.vel.y * TICK_DT;
    const stepZ = b.vel.z * TICK_DT;
    const segLen = Math.sqrt(stepX * stepX + stepY * stepY + stepZ * stepZ);
    if (!Number.isFinite(segLen) || segLen < 1e-4) return false;

    const dir = { x: stepX / segLen, y: stepY / segLen, z: stepZ / segLen };
    const start = b.pos;

    let blockDist = segLen + 1.0;
    let blockHitPos = null;
    let hitBlock = null;
    let hitFaceLoc = null;
    let hitFace = "";
    try {
        let rayStart = start;
        let rayRemain = segLen;
        let walked = 0.0;
        let glassBroken = 0;
        while (rayRemain > 0.05) {
            const bh = b.dim.getBlockFromRay(rayStart, dir, {
                maxDistance: rayRemain,
                includePassableBlocks: false,
                includeLiquidBlocks: false,
            });
            if (!bh || !bh.block) {
                hitBlock = null;
                blockHitPos = null;
                blockDist = segLen + 1.0;
                break;
            }
            const face = String(bh.face || holeFaceOf(bh.faceLocation)).toLowerCase();
            const fl = blockFacePoint(bh, face);
            const bx = bh.block.location.x + fl.x;
            const by = bh.block.location.y + fl.y;
            const bz = bh.block.location.z + fl.z;
            const dx = bx - rayStart.x;
            const dy = by - rayStart.y;
            const dz = bz - rayStart.z;
            const stepDist = Math.sqrt(dx * dx + dy * dy + dz * dz);
            const btype = bh.block.typeId || "";

            if ((b.destroyGlass ?? true) && b.explRad <= 0.1 && glassBroken < 4 && isGlassBlock(btype)) {
                try {
                    bh.block.setType("minecraft:air");
                    const gp = { x: bx, y: by, z: bz };
                    b.dim.playSound?.("random.glass", gp, { volume: 0.75, pitch: 0.95 + Math.random() * 0.2 });
                    safeParticle(b.dim, "minecraft:basic_smoke_particle", gp);
                    b.dmg *= 0.92;
                    glassBroken++;
                    const advance = Math.max(0.18, stepDist + 0.14);
                    walked += advance;
                    rayRemain = segLen - walked;
                    rayStart = {
                        x: start.x + dir.x * walked,
                        y: start.y + dir.y * walked,
                        z: start.z + dir.z * walked,
                    };
                    if (b.dmg <= 0.25) return false;
                    continue;
                } catch {

                }
            }

            hitBlock = bh.block;
            hitFaceLoc = fl;
            hitFace = face;
            blockDist = walked + stepDist;
            blockHitPos = { x: bx, y: by, z: bz };
            break;
        }
    } catch {
        return false;
    }

    const maxEntDist = Math.min(segLen, blockDist);
    let stopped = false;
    try {
        const hits = bulletEntityHits(b, start, dir, maxEntDist);
        if (hits && hits.length > 0) {
            hits.sort((a, c) => a.distance - c.distance);
            for (const h of hits) {
                const ent = h.entity;
                if (!ent || ent.id === b.shooterId || b.hitIds.has(ent.id)) continue;
                const d = Math.max(0, Math.min(maxEntDist, h.distance));
                const hp = {
                    x: start.x + dir.x * d,
                    y: start.y + dir.y * d,
                    z: start.z + dir.z * d,
                };

                if (ent.typeId === "tacz:target_minecart") {
                    b.hitIds.add(ent.id);
                    const relY = hp.y - ent.location.y;
                    const bullseye = relY >= 0.48 && relY <= 0.82;
                    recordTargetHit(`cart:${ent.id}`, "TARGET CART", b.dim, hp, b.shooter, b.dmg, bullseye, b.hsMult);
                    if (b.explRad > 0.1) {
                        triggerExplosion(b.dim, hp, b);
                        return false;
                    }
                    b.pierceLeft--;
                    b.dmg *= 0.82;
                    if (b.pierceLeft <= 0) {
                        stopped = true;
                        break;
                    }
                    continue;
                }

                let headshot = false;
                try {
                    const head = ent.getHeadLocation();
                    if (head && Math.abs(hp.y - head.y) <= 0.36 && b.hsMult > 1.05) {
                        headshot = true;
                    }
                } catch {
                    headshot = false;
                }
                const falloff = b.falloff.find(([range]) => range === "infinite" || b.distance + d <= range);
                const bodyDamage = falloff && b.baseDamage > 0 ? b.dmg * falloff[1] / b.baseDamage : b.dmg;
                const dmg = headshot ? bodyDamage * b.hsMult : bodyDamage;
                b.hitIds.add(ent.id);
                const didHit = hitBatch
                    ? queueHit(hitBatch, ent, b.shooter, dmg, b.armorIgn, headshot, hp, dir, b.kb, b.igniteEntity)
                    : applyBulletDamageNow(ent, b.shooter, dmg, b.armorIgn, headshot, hp, dir, b.kb, b.igniteEntity);
                if (didHit) {
                    if (b.explRad > 0.1) {
                        triggerExplosion(b.dim, hp, b);
                        return false;
                    }
                    b.pierceLeft--;
                    b.dmg *= 0.82;
                    if (b.pierceLeft <= 0) {
                        stopped = true;
                        break;
                    }
                }
            }
        }
    } catch {

    }

    if (stopped) return false;

    if (blockHitPos && blockDist <= segLen && hitBlock) {
        const btype = hitBlock.typeId || "";

        if (b.explRad <= 0.1 && btype !== "tacz:target" && !WORKBENCH_META[btype]) {
            emitBlockImpact(hitBlock, hitFace, blockHitPos);
        }

        if (btype === "tacz:target") {
            const target = hitTarget(hitBlock, hitFace, hitFaceLoc);
            if (target) recordTargetHit(target.key, "TARGET", b.dim, blockHitPos, b.shooter, b.dmg, target.bullseye, b.hsMult);
            if (b.explRad > 0.1) triggerExplosion(b.dim, blockHitPos, b);
            return false;
        }

        if ((b.destroyGlass ?? true) && b.explRad <= 0.1 && isGlassBlock(btype)) {
            try {
                hitBlock.setType("minecraft:air");
                b.dim.playSound?.("random.glass", blockHitPos, { volume: 0.75, pitch: 0.95 + Math.random() * 0.2 });
                safeParticle(b.dim, "minecraft:basic_smoke_particle", blockHitPos);
                b.dmg *= 0.90;

                b.pos = {
                    x: blockHitPos.x + dir.x * 0.18,
                    y: blockHitPos.y + dir.y * 0.18,
                    z: blockHitPos.z + dir.z * 0.18,
                };
                return b.dmg > 0.25;
            } catch {

            }
        }

        if (b.explRad > 0.1) {
            triggerExplosion(b.dim, blockHitPos, b);
        } else {
            safeParticle(b.dim, "minecraft:basic_smoke_particle", {
                x: blockHitPos.x - dir.x * 0.08,
                y: blockHitPos.y - dir.y * 0.08,
                z: blockHitPos.z - dir.z * 0.08,
            });
        }
        return false;
    }

    b.pos = { x: start.x + stepX, y: start.y + stepY, z: start.z + stepZ };
    b.distance += segLen;
    let water = false;
    try { water = b.dim.getBlock(start)?.typeId === "minecraft:water"; } catch {}
    const drag = water ? 0.6 : 1 - b.friction;
    b.vel.x *= drag;
    b.vel.y = b.vel.y * drag - b.grav * (water ? 12 : 20);
    b.vel.z *= drag;
    return b.age < b.life - 1;
}

system.runInterval(() => {
    if (bullets.length === 0) return;
    const batch = new Map();
    let write = 0;
    for (let i = 0; i < bullets.length; i++) {
        const b = bullets[i];
        if (stepBullet(b, batch)) {
            bullets[write++] = b;
        }
    }
    bullets.length = write;
    flushHitBatch(batch);
}, 1);

system.runInterval(() => {
    let enabled = false;
    for (const options of optionsByPlayer.values()) {
        if (options.native && options.thermalView) { enabled = true; break; }
    }
    if (!enabled) return;
    for (const player of world.getPlayers()) {
        const cfg = optionsFor(player);
        if (!cfg.native || !cfg.thermalView) continue;
        try {
            const {dimension} = player;
            const eye = player.getHeadLocation();
            const direction = player.getViewDirection();
            const length = Math.hypot(direction.x, direction.z);
            if (length < 0.0001) continue;
            const rx = -direction.z / length, rz = direction.x / length;
            const ux = -rz * direction.y, uy = length, uz = rx * direction.y;
            const visible = [];
            const entities = dimension.getEntities({ location: eye, maxDistance: 48, closest: 28 });
            for (const entity of entities) {
                if (visible.length >= 8) break;
                if (entity.id === player.id || !isDamageableTarget(entity)) continue;
                let box;
                try { box = entity.getAABB(); } catch { continue; }
                const dx = box.center.x - eye.x, dy = box.center.y - eye.y, dz = box.center.z - eye.z;
                const z = dx * direction.x + dy * direction.y + dz * direction.z;
                if (z <= 0.5) continue;
                const screenX = (dx * rx + dz * rz) / z;
                const screenY = (dx * ux + dy * uy + dz * uz) / z;
                if (Math.abs(screenX) > 0.6 || Math.abs(screenY) > 0.6) continue;
                const distance = Math.hypot(dx, dy, dz);
                const ray = { x: dx / distance, y: dy / distance, z: dz / distance };
                const halfWidth = (Math.abs(rx) * box.extent.x + Math.abs(rz) * box.extent.z) / z;
                const front = Math.min(.6, Math.max(box.extent.x, box.extent.z));
                if (dimension.getBlockFromRay(eye, ray, { maxDistance: Math.max(.01, distance - front) })) continue;
                visible.push(screenX, screenY, halfWidth, box.extent.y / z);
            }
            notifyNative(player, "heat_batch_" + visible.map(v => Math.round(v * 1000)).join("_"));
        } catch {}
    }
}, 4);

const WORKBENCH_META = {
    "tacz:gun_smith_table": {
        key: "gun",
        title: "Gun Smith Table",
        batchMax: 1,
    },
    "tacz:ammo_workbench": {
        key: "ammo",
        title: "Ammo Workbench",
        batchMax: 16,
    },
    "tacz:attachment_workbench": {
        key: "attachment",
        title: "Attachment Workbench",
        batchMax: 8,
    },
};

async function showFormSafe(player, form, maxTries = 10) {
    for (let attempt = 0; attempt < maxTries; attempt++) {
        if (!isEntityValid(player)) return undefined;
        try {
            const res = await form.show(player);
            if (res && res.canceled && res.cancelationReason === FormCancelationReason.UserBusy) {
                await new Promise((resolve) => system.runTimeout(resolve, 3));
                continue;
            }
            return res;
        } catch {
            return undefined;
        }
    }
    return undefined;
}

async function openWorkbenchRoot(player, wb) {
    if (!isEntityValid(player)) return;
    const list = TACZ_RECIPES[wb.key] || [];
    const inv = player.getComponent("minecraft:inventory")?.container;
    const creative = isCreativeOrSpec(player);

    const catMap = new Map();
    for (const r of list) {
        let arr = catMap.get(r.cat);
        if (!arr) {
            arr = [];
            catMap.set(r.cat, arr);
        }
        arr.push(r);
    }
    const cats = [...catMap.entries()];

    if (!isAtWorkbench(player, wb.key)) return;
    const form = new ActionFormData().title(wb.title).body("Choose a recipe.");
    form.button("Search", "textures/items/compass_item");
    form.button("Craftable now", "textures/items/emerald");
    for (const [cat, arr] of cats) {
        const ready = creative ? arr.length : (inv ? arr.filter((r) => canCraftRecipe(inv, r, 1)).length : 0);
        const badge = ready > 0 ? `§a${ready}/${arr.length} ready` : `§7${arr.length} items`;
        const lbl = CAT_LABELS[cat] || prettyItemName(cat);
        const icon = arr[0]?.icon;
        if (icon) form.button(`${lbl}\n${badge}`, icon);
        else form.button(`${lbl}\n${badge}`);
    }

    const res = await showFormSafe(player, form);
    if (!res || res.canceled || res.selection === undefined) return;

    if (res.selection === 0) {
        const sf = new ModalFormData()
            .title(`Search — ${wb.title}`)
            .textField("Item name or ID:", "e.g. ak47, 556, acog, suppressor");
        const sr = await showFormSafe(player, sf);
        if (!sr || sr.canceled) return openWorkbenchRoot(player, wb);
        const q = String(sr.formValues?.[0] || "").trim().toLowerCase();
        const filtered = q
            ? list.filter((r) => r.name.toLowerCase().includes(q) || r.id.toLowerCase().includes(q) || r.cat.toLowerCase().includes(q))
            : list;
        return openRecipeList(player, wb, q ? `Search: "${q}"` : "All Recipes", filtered, () => openWorkbenchRoot(player, wb));
    }

    if (res.selection === 1) {
        const readyList = creative ? list : (inv ? list.filter((r) => canCraftRecipe(inv, r, 1)) : []);
        return openRecipeList(player, wb, "Craftable Now", readyList, () => openWorkbenchRoot(player, wb));
    }

    const category = cats[res.selection - 2];
    if (!category) return;
    const [cat, arr] = category;
    const lbl = CAT_LABELS[cat] || prettyItemName(cat);
    return openRecipeList(player, wb, lbl, arr, () => openWorkbenchRoot(player, wb));
}

async function openRecipeList(player, wb, heading, recipes, onBack) {
    if (!isAtWorkbench(player, wb.key)) return;
    const inv = player.getComponent("minecraft:inventory")?.container;
    const creative = isCreativeOrSpec(player);

    const ordered = [...recipes];
    if (!creative && inv) {
        ordered.sort((a, b) => {
            const ca = canCraftRecipe(inv, a, 1) ? 0 : 1;
            const cb = canCraftRecipe(inv, b, 1) ? 0 : 1;
            return ca !== cb ? ca - cb : a.name.localeCompare(b.name);
        });
    }

    const form = new ActionFormData()
        .title(`§l${heading}`)
        .body(ordered.length === 0 ? "§cNo matching recipes found." : `§7Tap an item to inspect materials & craft (${ordered.length} items).`);

    form.button("§7← Back");
    for (const r of ordered) {
        const ok = creative || (inv ? canCraftRecipe(inv, r, 1) : false);
        const qty = r.cnt > 1 ? ` §7x${r.cnt}` : "";
        const st = creative ? "§bFREE" : (ok ? "§a✓ READY" : "§c✗ NEED MATS");
        if (r.icon) form.button(`${r.name}${qty}\n${st}`, r.icon);
        else form.button(`${r.name}${qty}\n${st}`);
    }

    const res = await showFormSafe(player, form);
    if (!res || res.canceled || res.selection === undefined) return;
    if (res.selection === 0) return onBack();

    const chosen = ordered[res.selection - 1];
    if (!chosen) return;
    return openRecipeDetail(player, wb, chosen, () => openRecipeList(player, wb, heading, recipes, onBack));
}

async function openRecipeDetail(player, wb, recipe, onBack) {
    if (!isAtWorkbench(player, wb.key)) return;
    const inv = player.getComponent("minecraft:inventory")?.container;
    const creative = isCreativeOrSpec(player);

    const lines = [
        `§fOutput: §e${recipe.name} §7x${recipe.cnt}`,
        "",
        "§lRequired Materials:",
    ];
    for (const m of recipe.m) {
        const have = inv ? countMaterial(inv, m) : 0;
        const ok = creative || have >= m.c;
        const mark = ok ? "§a✓" : "§c✗";
        lines.push(`${mark} §f${matLabel(m)}: ${ok ? "§a" : "§c"}${have}§7 / §f${m.c}`);
    }
    const maxBatch = creative ? wb.batchMax : (inv ? maxCraftableBatches(inv, recipe, wb.batchMax) : 0);
    if (!creative && maxBatch === 0) {
        lines.push("", "§cMissing materials — gather items in Survival to craft.");
    } else if (creative) {
        lines.push("", "§bCreative mode: crafting is free!");
    }

    const form = new ActionFormData()
        .title(`§l${recipe.name}`)
        .body(lines.join("\n"));

    if (maxBatch >= 1) {
        form.button(`§a⚒ Craft x${recipe.cnt}`, recipe.icon);
    }
    if (wb.batchMax > 1 && maxBatch >= 2) {
        form.button(`§2⚒ Craft Batch (up to ${maxBatch}x = ${maxBatch * recipe.cnt})`, recipe.icon);
    }
    form.button("§7← Back");

    const res = await showFormSafe(player, form);
    if (!res || res.canceled || res.selection === undefined) return;

    let idx = 0;
    const craftOneIdx = maxBatch >= 1 ? idx++ : -1;
    const craftBatchIdx = (wb.batchMax > 1 && maxBatch >= 2) ? idx++ : -1;
    const backIdx = idx;

    if (res.selection === backIdx) return onBack();

    let batches = 1;
    if (res.selection === craftBatchIdx) {
        const bf = new ModalFormData()
            .title(`Batch Craft — ${recipe.name}`)
            .slider(`Batches (each = ${recipe.cnt} items)`, 1, maxBatch, { valueStep: 1, defaultValue: Math.min(4, maxBatch) });
        const br = await showFormSafe(player, bf);
        if (!br || br.canceled) return openRecipeDetail(player, wb, recipe, onBack);
        batches = Math.max(1, Math.min(maxBatch, Math.trunc(Number(br.formValues?.[0]) || 1)));
    } else if (res.selection !== craftOneIdx) {
        return;
    }

    if (!isAtWorkbench(player, wb.key)) return;
    const invNow = player.getComponent("minecraft:inventory")?.container;
    if (!isCreativeOrSpec(player)) {
        if (!invNow || !canCraftRecipe(invNow, recipe, batches)) {
            safeActionBar(player, "§cNot enough materials!");
            return openRecipeDetail(player, wb, recipe, onBack);
        }
        for (const m of recipe.m) {
            consumeMaterial(invNow, m, m.c * batches);
        }
    }

    const totalGiven = recipe.cnt * batches;
    giveOrDropItem(player, recipe.id, totalGiven);
    try {
        player.playSound("smithing_table.use", { volume: 0.85, pitch: 1.0 + Math.random() * 0.1 });
    } catch {
        try {
            player.playSound("random.anvil_use", { volume: 0.55, pitch: 1.25 });
        } catch {

        }
    }
    safeActionBar(player, `§a⚒ Crafted §e${recipe.name} §fx${totalGiven}`);
    return openRecipeDetail(player, wb, recipe, onBack);
}

const AMMO_BOX_PROP = "tacz:ammo_box_v1";
const AMMO_BOX_MAX_PER_TYPE = 960;

function readAmmoBox(player) {
    try {
        const raw = player.getDynamicProperty(AMMO_BOX_PROP);
        if (typeof raw === "string" && raw.length > 0) {
            const parsed = JSON.parse(raw);
            if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
                return parsed;
            }
        }
    } catch {

    }
    return {};
}

function writeAmmoBox(player, data) {
    try {
        const cleaned = {};
        for (const [k, v] of Object.entries(data)) {
            const n = Math.max(0, Math.min(AMMO_BOX_MAX_PER_TYPE, Math.trunc(Number(v) || 0)));
            if (n > 0 && isStoredItem(k)) cleaned[k] = n;
        }
        player.setDynamicProperty(AMMO_BOX_PROP, JSON.stringify(cleaned));
    } catch {

    }
}

function findAmmoMeta(typeId) {
    const list = TACZ_RECIPES.ammo || [];
    for (const r of list) {
        if (r.id === typeId) return r;
    }
    return { id: typeId, name: prettyItemName(typeId.replace(/^tacz:ammo_/, "")), icon: undefined };
}

async function openAmmoBoxMenu(player) {
    if (!isEntityValid(player)) return;
    const store = readAmmoBox(player);
    const inv = player.getComponent("minecraft:inventory")?.container;
    const creative = isCreativeOrSpec(player);
    const storedEntries = Object.entries(store)
        .filter(([, c]) => Number(c) > 0)
        .sort((a, b) => a[0].localeCompare(b[0]));

    let totalStored = 0;
    for (const [, c] of storedEntries) totalStored += Number(c) || 0;

    let invAmmoTotal = 0;
    if (inv) {
        for (let s = 0; s < Math.min(36, inv.size); s++) {
            const it = inv.getItem(s);
            if (it && isAmmunition(it.typeId)) {
                invAmmoTotal += it.amount;
            }
        }
    }

    const form = new ActionFormData()
        .title("§lTaCZ Ammo Box")
        .body(
            `§fStored: §e${totalStored} §7rounds across §f${storedEntries.length} §7caliber(s)\n` +
            `§fInventory ammo: §a${invAmmoTotal} §7rounds · Cap: §f${AMMO_BOX_MAX_PER_TYPE}/caliber`
        );

    const actions = [];
    if (invAmmoTotal > 0) {
        form.button(`§a⬇ Deposit All Ammo\n§7Store ${invAmmoTotal} rounds from inventory`, "textures/items/hopper");
        actions.push({ kind: "deposit_all" });
    }
    if (creative) {
        form.button("§b✦ Creative Ammo Dispenser\n§7Grab x64 of any caliber", "textures/items/nether_star");
        actions.push({ kind: "creative_refill" });
    }
    for (const [id, cnt] of storedEntries) {
        const meta = findAmmoMeta(id);
        const take = Math.min(64, Number(cnt));
        if (meta.icon) form.button(`${meta.name}\n§e${cnt} stored §7· tap for x${take}`, meta.icon);
        else form.button(`${meta.name}\n§e${cnt} stored §7· tap for x${take}`);
        actions.push({ kind: "withdraw", id, cnt: Number(cnt) });
    }
    if (actions.length === 0) {
        form.button("§7Empty — carry TaCZ ammo to deposit");
        actions.push({ kind: "noop" });
    }

    const res = await showFormSafe(player, form);
    if (!res || res.canceled || res.selection === undefined) return;
    const act = actions[res.selection];
    if (!act || act.kind === "noop") return;

    if (act.kind === "deposit_all" && inv) {
        let moved = 0;
        for (let s = 0; s < Math.min(36, inv.size); s++) {
            const it = inv.getItem(s);
            if (!it || !isAmmunition(it.typeId)) continue;
            const cur = Number(store[it.typeId]) || 0;
            const room = Math.max(0, AMMO_BOX_MAX_PER_TYPE - cur);
            if (room <= 0) continue;
            const take = Math.min(room, it.amount);
            store[it.typeId] = cur + take;
            moved += take;
            if (it.amount - take <= 0) inv.setItem(s, undefined);
            else {
                it.amount -= take;
                inv.setItem(s, it);
            }
        }
        writeAmmoBox(player, store);
        safeActionBar(player, moved > 0 ? `§a⬇ Stored §e${moved} §arounds in Ammo Box` : "§eAmmo Box is full for carried calibers");
        try { player.playSound("random.pop", { volume: 0.7, pitch: 1.15 }); } catch {}
        return openAmmoBoxMenu(player);
    }

    if (act.kind === "creative_refill") {
        const list = TACZ_RECIPES.ammo || [];
        const cf = new ActionFormData()
            .title("§lCreative Ammo Dispenser")
            .body("§7Select any caliber to receive x64 rounds:");
        cf.button("§7← Back");
        for (const r of list) {
            if (r.icon) cf.button(`${r.name}\n§b+64 rounds`, r.icon);
            else cf.button(`${r.name}\n§b+64 rounds`);
        }
        const cr = await showFormSafe(player, cf);
        if (!cr || cr.canceled || cr.selection === undefined) return;
        if (cr.selection === 0) return openAmmoBoxMenu(player);
        const picked = list[cr.selection - 1];
        if (picked) {
            giveOrDropItem(player, picked.id, 64);
            safeActionBar(player, `§b+64 §f${picked.name}`);
            try { player.playSound("random.pop", { volume: 0.7, pitch: 1.3 }); } catch {}
        }
        return openAmmoBoxMenu(player);
    }

    if (act.kind === "withdraw") {
        const cur = Number(store[act.id]) || 0;
        if (cur <= 0) return openAmmoBoxMenu(player);
        const take = Math.min(64, cur);
        store[act.id] = cur - take;
        writeAmmoBox(player, store);
        giveOrDropItem(player, act.id, take);
        const meta = findAmmoMeta(act.id);
        safeActionBar(player, `§e⬆ Withdrew §fx${take} ${meta.name} §7(${cur - take} left)`);
        try { player.playSound("random.pop", { volume: 0.7, pitch: 0.95 }); } catch {}
        return openAmmoBoxMenu(player);
    }
}

function isAtWorkbench(player, kind) {
    if (!isEntityValid(player) || String(player.getGameMode()).toLowerCase() === "spectator") return false;
    const session = workbenchSessions.get(player.id);
    if (!session || kind !== session.kind || player.dimension.id !== session.dimension ||
        system.currentTick - session.tick > 6000) return false;
    const {x, y, z} = session.position;
    const current = player.location;
    if (Math.hypot(current.x - x - 0.5, current.y - y - 0.5, current.z - z - 0.5) > 8) return false;
    try { return player.dimension.getBlock(session.position)?.typeId === session.typeId; }
    catch { return false; }
}

function handleBlockInteract(player, block) {
    if (!isEntityValid(player) || !block) return false;
    const tid = block.typeId;
    const wb = WORKBENCH_META[tid];
    if (wb) {
        if (player.isSneaking) return false;
        const now = system.currentTick;
        const prev = lastInteractTick.get(player.id) ?? -100;
        if (now - prev < 6) return true;
        lastInteractTick.set(player.id, now);
        const {dimension, location} = block;
        system.run(() => {
            if (!isEntityValid(player)) return;
            workbenchSessions.set(player.id, {kind: wb.key, dimension: dimension.id, position: location,
                typeId: tid, tick: system.currentTick});
            if (!isAtWorkbench(player, wb.key)) return;
            const wbSignal = wb.key === "attachment" ? "att" : wb.key;
            if (!optionsFor(player).native || !notifyNative(player, "wb_open_" + wbSignal)) {
                void openWorkbenchRoot(player, wb);
            }
        });
        return true;
    }

    if (tid === "tacz:target") {
        const now = system.currentTick;
        const prev = lastInteractTick.get(player.id) ?? -100;
        if (now - prev < 6) return true;
        lastInteractTick.set(player.id, now);

        system.run(() => {
            if (!isEntityValid(player)) return;
            try {
                const result = toggleTarget(block);
                if (!result) return;
                targetStats.delete(result.key);
                player.playSound("random.click", { volume: 0.5, pitch: 1.4 });
            } catch {}
        });
        return true;
    }
    return false;
}

function handleAmmoBoxUse(player) {
    if (!isEntityValid(player)) return;
    const now = system.currentTick;
    const prev = lastInteractTick.get(player.id) ?? -100;
    if (now - prev < 6) return;
    lastInteractTick.set(player.id, now);
    system.run(() => {
        void openAmmoBoxMenu(player);
    });
}

try {
    system.beforeEvents.startup.subscribe((ev) => {
        try {
            if (ev.blockComponentRegistry) {
                registerWorkbenches(ev.blockComponentRegistry, ({player, block}) => handleBlockInteract(player, block));
            }
            if (ev.blockComponentRegistry) registerTarget(ev.blockComponentRegistry);
        } catch {

        }
        try {
            ev.itemComponentRegistry?.registerCustomComponent("tacz:ammo_box_item", {
                onUse(e) {
                    handleAmmoBoxUse(e.source);
                },
            });
            ev.itemComponentRegistry?.registerCustomComponent("tacz:creative_ammo_box_item", {
                onUse(e) {
                    selectedCreativeCaliber(e.source, e.itemStack, ammoIds);
                },
            });
        } catch {

        }
    });
} catch {

}

try {
    world.beforeEvents.playerInteractWithBlock.subscribe((ev) => {
        const player = ev.player;
        const block = ev.block;
        if (!isEntityValid(player) || !block) return;
        const tid = block.typeId;
        if (WORKBENCH_META[tid] && !player.isSneaking) {
            ev.cancel = true;
            handleBlockInteract(player, block);
        } else if (tid === "tacz:target" && !player.isSneaking) {
            ev.cancel = true;
            handleBlockInteract(player, block);
        }
    });
} catch {

}

try {
    world.afterEvents.playerInteractWithBlock.subscribe((ev) => {
        handleBlockInteract(ev.player, ev.block);
    });
} catch {

}

try {
    world.afterEvents.itemUse.subscribe((ev) => {
        if (ev.itemStack?.typeId === "tacz:ammo_box") {
            handleAmmoBoxUse(ev.source);
        }
    });
} catch {

}

try {
    world.afterEvents.playerInteractWithEntity.subscribe((ev) => {
        const player = ev.player;
        const target = ev.target;
        if (!isEntityValid(player) || !isEntityValid(target) || target.typeId !== "tacz:target_minecart") return;
        if (!player.isSneaking) {
            targetStats.delete(`cart:${target.id}`);
            safeActionBar(player, "§b◎ Target Cart counter reset §7(Sneak + Tap to pick up)");
            return;
        }
        try {
            targetStats.delete(`cart:${target.id}`);
            target.remove();
            if (!isCreativeOrSpec(player)) {
                giveOrDropItem(player, "tacz:target_minecart", 1);
            }
            player.playSound("random.pop", { volume: 0.7, pitch: 1.2 });
        } catch {

        }
    });
} catch {

}

function normalizeAttTypeId(token) {
    if (!token || token === "none") return "";
    const [ns, path] = (token.includes(":") ? token : "tacz:" + token).toLowerCase().split(":");
    if (!/^[a-z0-9_]+$/.test(ns) || !/^[a-z0-9_./-]+$/.test(path)) return "";
    return ns + ":" + (path.startsWith("att_") ? path : "att_" + path);
}

const loadedKey = "tacz:loaded";
const instanceKey = "tacz:gun_instance";

function magazineLimit(profile, slots) {
    const level = PACK_ATTACHMENTS[slots[5]]?.magLevel || 0;
    const capacity = profile.extendedCapacity?.[level - 1] ?? profile.capacity;
    return Math.max(1, Math.trunc(capacity || 30)) + (profile.chamber ? 1 : 0);
}

function loadedRounds(gun, limit) {
    const saved = gun.getDynamicProperty(loadedKey);
    if (saved === undefined) return limit;
    const value = Number(saved);
    return Number.isSafeInteger(value) && value > 0 ? Math.min(value, limit) : 0;
}

function identifyGun(player, gun) {
    if (!gun.getDynamicProperty(instanceKey)) {
        gun.setDynamicProperty(instanceKey, `${player.id}_${system.currentTick}_${++nextGunInstance}_${Math.random().toString(36).slice(2)}`);
    }
}

function saveRounds(player, inventory, gun, count) {
    const slot = player.selectedSlotIndex;
    if (gun.getDynamicProperty(instanceKey)) {
        inventory.getSlot(slot).setDynamicProperty(loadedKey, String(count));
    } else {
        identifyGun(player, gun);
        gun.setDynamicProperty(loadedKey, String(count));
        inventory.setItem(slot, gun);
    }
}

function takeReserve(player, inventory, profile, count, commit) {
    const id = itemForAmmo(profile.ammo);
    const creative = player.getGameMode() === MC.GameMode.Creative;
    if (!id || profile.infinite || (creative && (!optionsFor(player).creativeConsumeAmmo || hasCreativeAmmo(inventory, id)))) {
        commit(count);
        return true;
    }
    let remaining = count, hasBox = false;
    const changes = [];
    for (let slot = 0; remaining && slot < Math.min(inventory.size, 36); ++slot) {
        const stack = inventory.getItem(slot);
        if (!stack) continue;
        if (stack.typeId === "tacz:ammo_box") hasBox = true;
        if (stack.typeId !== id) continue;
        const used = Math.min(remaining, stack.amount);
        changes.push({slot, stack, used});
        remaining -= used;
    }
    const stored = hasBox && remaining ? readAmmoBox(player) : undefined;
    const boxed = Math.min(remaining, Math.max(0, Math.trunc(Number(stored?.[id]) || 0)));
    remaining -= boxed;
    if (remaining === count) return false;
    let applied = 0, boxChanged = false;
    try {
        for (const {slot, stack, used} of changes) {
            const rest = used < stack.amount ? stack.clone() : undefined;
            if (rest) rest.amount -= used;
            inventory.setItem(slot, rest);
            ++applied;
        }
        if (boxed) {
            player.setDynamicProperty(AMMO_BOX_PROP, JSON.stringify({...stored, [id]: stored[id] - boxed}));
            boxChanged = true;
        }
        commit(count - remaining);
        if (boxed) notifyNative(player, "box_" + (stored[id] - boxed) + "_" + profile.ammo);
        return true;
    } catch (error) {
        if (boxChanged) player.setDynamicProperty(AMMO_BOX_PROP, JSON.stringify(stored));
        for (let i = 0; i < applied; ++i) inventory.setItem(changes[i].slot, changes[i].stack);
        throw error;
    }
}

function feedGun(player, inventory, held, profile, requested) {
    if (profile.inventoryFeed || profile.infinite || !Number.isSafeInteger(requested) || requested <= 0) return;
    const limit = magazineLimit(profile, readInstalled(held));
    const loaded = loadedRounds(held, limit);
    const needed = Math.min(requested, limit - loaded);
    if (needed > 0) takeReserve(player, inventory, profile, needed,
        fed => saveRounds(player, inventory, held, loaded + fed));
}

function consumeShotRound(player, inventory, held, profile, slots) {
    if (profile.infinite) return true;
    if (profile.inventoryFeed) return takeReserve(player, inventory, profile, 1, () => {});
    const loaded = loadedRounds(held, magazineLimit(profile, slots));
    if (loaded <= 0) return false;
    saveRounds(player, inventory, held, loaded - 1);
    return true;
}

function shotDirection(server, pitch, yaw) {
    if (!Number.isFinite(pitch) || !Number.isFinite(yaw) || Math.abs(pitch) > 90 || Math.abs(yaw) > 360) return server;
    const p = pitch * DEG_TO_RAD;
    const y = yaw * DEG_TO_RAD;
    const cp = Math.cos(p);
    const client = {x: -Math.sin(y) * cp, y: -Math.sin(p), z: Math.cos(y) * cp};
    const agreement = client.x * server.x + client.y * server.y + client.z * server.z;
    return agreement >= 0.99756 ? client : server;
}

function muzzleForShot(dim, eye, view, rightOffset, upOffset, reach) {
    const flat = Math.hypot(view.x, view.z);
    const right = flat > 0.001 ? { x: -view.z / flat, z: view.x / flat } : { x: -1, z: 0 };
    const up = { x: -right.z * view.y, y: flat, z: right.x * view.y };
    const bounded = (v, def, min, max) => Number.isFinite(v) ? Math.max(min, Math.min(max, v)) : def;
    const transform = (x, y, z) => ({
        x: right.x * x + up.x * y + view.x * z,
        y: up.y * y + view.y * z,
        z: right.z * x + up.z * y + view.z * z
    });
    const offset = transform(bounded(rightOffset, 0.17, -0.6, 0.6),
        bounded(upOffset, -0.13, -0.7, 0.5), bounded(reach, 0.6, 0.1, 1.6));
    const length = Math.hypot(offset.x, offset.y, offset.z);
    let travel = length;
    if (length > 0.001) {
        const ray = normalize(offset);
        let hit;
        try { hit = dim.getBlockFromRay(eye, ray, { maxDistance: length }); }
        catch { travel = 0; }
        if (hit) {
            const xyz = hit.block.location, face = hit.faceLocation;
            if (face) travel = Math.max(0, Math.hypot(xyz.x + face.x - eye.x,
                xyz.y + face.y - eye.y, xyz.z + face.z - eye.z) - 0.015);
            else travel = 0;
        }
    }
    const scale = length > 0 ? Math.min(1, travel / length) : 0;
    return { pos: { x: eye.x + offset.x * scale, y: eye.y + offset.y * scale, z: eye.z + offset.z * scale } };
}

function fireGun(player, aim, requestedGun, pitch, yaw, mode, mx, my, mz, jitter, velocity, flash) {
    if (!isEntityValid(player) || player.getGameMode() === MC.GameMode.Spectator) return;
    const inventory = player.getComponent("minecraft:inventory")?.container;
    const held = inventory?.getItem(player.selectedSlotIndex);
    const profile = held?.typeId === requestedGun && gunProfile(requestedGun);
    if (!profile) return;
    const cfg = optionsFor(player);
    const modeId = mode === 2 ? "burst" : (mode === 1 ? "auto" : "semi");
    if (profile.fireModes && !profile.fireModes.includes(modeId)) return;
    const adjustment = profile.modes?.[modeId] ?? {};
    const slots = readInstalled(held);
    const attachments = slots.map(id => Object.hasOwn(PACK_ATTACHMENTS, id) ? PACK_ATTACHMENTS[id] : undefined);
    const value = (base, key) => {
        let addition = 0, percent = 0, multiplier = 1;
        for (const attachment of attachments) {
            const property = attachment?.stats?.[key];
            if (typeof property === "number") addition += property;
            else if (property) {
                addition += property.addend ?? 0;
                percent += property.percent ?? 0;
                multiplier *= property.multiplier ?? 1;
            }
        }
        return (base + addition) * (1 + percent) * multiplier;
    };
    if (!consumeShotRound(player, inventory, held, profile, slots)) return;
    playGunAction(player, "fire", requestedGun);

    const dim = player.dimension;
    const eye = player.getHeadLocation();
    const view = shotDirection(normalize(player.getViewDirection()), pitch, yaw);
    const origin = shotOrigin(player, eye);
    const sampled = Array.isArray(jitter) && jitter.length >= 3 && jitter.length <= 72 &&
        jitter.length % 3 === 0 && jitter.every(v => Number.isFinite(v) && Math.abs(v) <= 0.311);
    const count = sampled ? jitter.length / 3 : Math.max(1, Math.min(24, profile.pellets));
    const hip = value(profile.hip + (adjustment.hip ?? 0), "inaccuracy");
    const ads = value(profile.ads + (adjustment.ads ?? 0), "aim_inaccuracy");
    const spread = Math.min(18, hip + (ads - hip) * aim);
    const batch = new Map();
    const speed = sampled && Number.isFinite(velocity) && velocity > 0 && velocity <= 3600 ? velocity :
        Math.max(0.01, Math.min(3600, 2 * value(profile.speed + (adjustment.speed ?? 0), "ammo_speed")));
    const life = Math.max(1, Math.min(160, Math.floor(profile.life * 20)));
    const fuse = Math.max(1, Math.round((profile.fuse ?? 0) * 20));
    const muzzle = muzzleForShot(dim, eye, view, mx, my, mz);
    const installed = slots[1];
    const silenced = !!attachments[1]?.silenced || !!installed?.includes("silencer") ||
        !!profile.silenced;
    if (flash !== 0 && !silenced) safeParticle(dim, "tacz:muzzle_puff", muzzle.pos);
    if (cfg.soundAlertDistance > 0) {
        try {
            const sound = (silenced ? profile.silenceSound : profile.shotSound) ??
                `tacz.${silenced ? "silence" : "shoot"}.${held.typeId.slice(5)}`;
            for (const viewer of dim.getPlayers({ location: eye, maxDistance: cfg.soundAlertDistance })) {
                if (viewer.id !== player.id) viewer.playSound(sound, { location: muzzle.pos });
            }
        } catch {}
    }

    const damage = Math.max(0, value(profile.damage + (adjustment.damage ?? 0), "damage"));
    const pierce = Math.max(1, Math.min(12, Math.round(value(profile.pierce, "pierce"))));
    const headshot = value(profile.headshot + (adjustment.headshot ?? 0), "head_shot");
    const armorIgnore = Math.max(0, Math.min(1, value(profile.armor + (adjustment.armor ?? 0), "armor_ignore")));
    const knockback = value(profile.knockback + (adjustment.knockback ?? 0), "knockback");
    const igniteBlock = cfg.igniteBlock && (profile.igniteBlock === true || attachments.some(a => a?.igniteBlock === true));
    const igniteEntity = cfg.igniteEntity && (profile.igniteEntity === true || attachments.some(a => a?.igniteEntity === true));
    for (let i = 0; i < count; ++i) {
        const dir = sampled ? { x: view.x + jitter[3*i], y: view.y + jitter[3*i+1], z: view.z + jitter[3*i+2] }
            : applySpread(view, Math.max(0, spread));
        const bullet = {
            dim, shooter: player, shooterId: player.id, sweep: count === 1,
            pos: origin,
            vel: { x: dir.x * speed, y: dir.y * speed, z: dir.z * speed },
            dmg: damage / count, baseDamage: profile.damage, falloff: profile.falloff, distance: 0,
            grav: profile.gravity, friction: profile.friction, life, fuse, pierceLeft: pierce,
            hsMult: headshot,
            explRad: profile.radius, breaksBlocks: profile.breaks && cfg.explosiveBreaksBlocks,
            destroyGlass: cfg.destroyGlass,
            igniteBlock, igniteEntity,
            armorIgn: armorIgnore,
            kb: knockback, age: 0, hitIds: new Set()
        };
        if (stepBullet(bullet, batch)) {
            if (bullets.length >= MAX_ACTIVE_BULLETS) bullets.shift();
            bullets.push(bullet);
        }
    }
    flushHitBatch(batch);
}

const meleeLimiter = new Map();

function meleeWithGun(shooter, expected) {
    const held = shooter.getComponent("minecraft:inventory")?.container?.getItem(shooter.selectedSlotIndex);
    const data = held?.typeId === expected && gunProfile(held.typeId)?.melee;
    if (!data || system.currentTick - (meleeLimiter.get(shooter.id) ?? -100) < data.cooldown) return;
    meleeLimiter.set(shooter.id, system.currentTick);
    playGunAction(shooter, "melee", expected);
    const {dimension: dim} = shooter;
    const {damage: dmg, range, knockback: kb} = data;
        const eye = shooter.getHeadLocation();
        const dir = normalize(shooter.getViewDirection());
        try {
            const wall = dim.getBlockFromRay(eye, dir, {maxDistance: range});
            const hits = dim.getEntitiesFromRay(eye, dir, {maxDistance: range});
            const wallCenter = wall?.block.location;
            const reach = wallCenter
                ? Math.max(0, Math.hypot(wallCenter.x + .5 - eye.x, wallCenter.y + .5 - eye.y, wallCenter.z + .5 - eye.z) - .45)
                : range;
            if (!hits || hits.length === 0) return;
            hits.sort((a, c) => a.distance - c.distance);
            for (const h of hits) {
                const ent = h.entity;
                if (!ent || h.distance > reach || ent.id === shooter.id || !isDamageableTarget(ent)) continue;
                const hpPos = {
                    x: eye.x + dir.x * Math.min(range, h.distance),
                    y: eye.y + dir.y * Math.min(range, h.distance),
                    z: eye.z + dir.z * Math.min(range, h.distance),
                };
                if (ent.typeId === "tacz:target_minecart") {
                    recordTargetHit(`cart:${ent.id}`, "TARGET CART", dim, hpPos, shooter, dmg, false, 1.0);
                    break;
                }
                const hpBefore = readHealth(ent);
                let ok = ent.applyDamage(dmg, {
                    cause: EntityDamageCause.entityAttack,
                    damagingEntity: shooter,
                });
                if (!ok && (hpBefore === null || hpBefore > 0) && isEntityValid(ent)) {
                    ok = ent.applyDamage(dmg, {
                        cause: EntityDamageCause.override,
                        damagingEntity: shooter,
                    });
                }
                if (ok) {
                    const hpAfter = readHealth(ent);
                    const killed = !isEntityValid(ent) || (hpAfter !== null && hpAfter <= 0);
                    safeKnockback(ent, dir.x, dir.z, kb, 0.28);
                    safeParticle(dim, "minecraft:critical_hit_emitter", hpPos);
                    safeHitFeedback(shooter, false, killed);
                    break;
                }
            }
        } catch {

        }
}

const slotTags = ["scope", "muzzle", "stock", "grip", "laser", "extended_mag"];
const installedTags = "tacz:installed_attachments";
let nextGunInstance = 0;

function readInstalled(item) {
    const saved = item.getDynamicProperty(installedTags);
    if (typeof saved !== "string") return [];
    if (!saved.startsWith("{")) return saved.split(",", slotTags.length);
    try {
        const legacy = JSON.parse(saved);
        return slotTags.map((_, i) => typeof legacy[i] === "string" ? legacy[i] : "");
    } catch { return []; }
}

function changeAttachment(player, expectedGun, slot, token) {
    if (!Number.isInteger(slot) || !slotTags[slot]) return;
    const creative = player.getGameMode() === MC.GameMode.Creative;
    const inventory = player.getComponent("minecraft:inventory")?.container;
    const hand = player.selectedSlotIndex;
    const gun = inventory?.getItem(hand);
    if (!gun || gun.typeId !== expectedGun || !gunProfile(expectedGun)) return;
    const desired = normalizeAttTypeId(token);
    if (!desired && token !== "none") return;
    if (desired) {
        const def = MC.ItemTypes.get(desired);
        if (!def || !new ItemStack(def).hasTag("tacz:att_" + slotTags[slot])) return;
    }
    const slots = readInstalled(gun);
    const previous = slots[slot];
    if (previous === desired || (!previous && !desired)) return;

    let source = -1, part;
    if (desired && !creative) {
        for (let i = 0; i < Math.min(36, inventory.size); ++i) {
            const item = inventory.getItem(i);
            if (item?.typeId === desired && item.hasTag("tacz:att_" + slotTags[slot])) {
                source = i;
                part = item;
                break;
            }
        }
        if (!part) return;
    }
    const profile = gunProfile(expectedGun);
    const before = loadedRounds(gun, magazineLimit(profile, slots));
    slots[slot] = desired;

    const updated = gun.clone();
    updated.setDynamicProperty(installedTags, slots.join(","));
    identifyGun(player, updated);
    if (!profile.inventoryFeed && !profile.infinite) {
        updated.setDynamicProperty(loadedKey, String(Math.min(before, magazineLimit(profile, slots))));
    }
    if (part) {
        if (part.amount === 1) inventory.setItem(source, undefined);
        else {
            const remaining = part.clone();
            remaining.amount--;
            inventory.setItem(source, remaining);
        }
    }
    try { inventory.setItem(hand, updated); }
    catch (error) {
        if (part) inventory.setItem(source, part);
        throw error;
    }
    if (!creative && previous && MC.ItemTypes.get(previous)) giveOrDropItem(player, previous, 1);
}

function craftAtWorkbench(player, kind, result, batches) {
    if (!isAtWorkbench(player, kind)) return;
    const wb = Object.values(WORKBENCH_META).find(info => info.key === kind);
    const recipe = wb && TACZ_RECIPES[kind].find(recipe => recipe.id === result);
    if (!recipe || !Number.isInteger(batches) || batches < 1 || batches > wb.batchMax) return;
    const inv = player.getComponent("minecraft:inventory")?.container;
    if (!inv) return;
    if (!isCreativeOrSpec(player)) {
        if (!canCraftRecipe(inv, recipe, batches)) return;
        for (const m of recipe.m) consumeMaterial(inv, m, m.c * batches);
    }
    giveOrDropItem(player, recipe.id, (recipe.cnt || 1) * batches);
    player.playSound("smithing_table.use");
}

function setOptions(player, flags, sound, target, reset) {
    const arg = (value, low, high, fallback) => Number.isFinite(value) ? Math.max(low, Math.min(high, value)) : fallback;
    optionsByPlayer.set(player.id, {
        native: true,
        destroyGlass: !!(flags & 1), explosiveBreaksBlocks: !!(flags & 2),
        igniteBlock: !!(flags & 4), igniteEntity: !!(flags & 8), creativeConsumeAmmo: !!(flags & 16),
        hitMarkerEnable: !!(flags & 32), killAmountEnable: !!(flags & 64), thermalView: !!(flags & 128),
        soundAlertDistance: arg(sound, 0, 128, 64),
        targetSoundDistance: arg(target, 16, 256, 128),
        damageCounterResetSec: arg(reset, 1, 30, 5)
    });
}

function applyNativeAction(player, [action, args, expectedHeld]) {
    switch (action) {
        case "preferences": setOptions(player, ...args); return;
        case "craft": craftAtWorkbench(player, ...args); return;
        case "sling": toggleSling(player); return;
    }
    if (!expectedHeld) return;
    const [slot, gun, instance] = expectedHeld;
    if (player.selectedSlotIndex !== slot || !gunProfile(gun)) return;
    const inventory = player.getComponent("minecraft:inventory")?.container;
    const held = inventory?.getItem(slot);
    if (held?.typeId !== gun) return;
    if (instance && held.getDynamicProperty("tacz:gun_instance") !== instance) return;
    switch (action) {
        case "stance": {
            setGunStance(player, gun, ...args);
            const profile = gunProfile(gun);
            if (!profile.inventoryFeed && !profile.infinite && held.getDynamicProperty(loadedKey) === undefined) {
                saveRounds(player, inventory, held, magazineLimit(profile, readInstalled(held)));
            }
            if (profile.ammo) {
                const stored = readAmmoBox(player)[itemForAmmo(profile.ammo)] || 0;
                notifyNative(player, "box_" + stored + "_" + profile.ammo);
            }
            break;
        }
        case "fire": {
            const [aim, ...ballistics] = args;
            fireGun(player, Math.max(0, Math.min(1, Number(aim) || 0)), gun, ...ballistics);
            break;
        }
        case "feed": feedGun(player, inventory, held, gunProfile(gun), args[0]); break;
        case "unload": saveRounds(player, inventory, held, 0); break;
        case "reload": playGunAction(player, "reload", gun); break;
        case "melee": meleeWithGun(player, gun); break;
        case "refit": changeAttachment(player, gun, ...args); break;
    }
}

if (typeof nativeBridge === "function") system.runInterval(() => {
    const pending = nativeBridge();
    if (typeof pending !== "string") return;
    try {
        const [id, actions] = JSON.parse(pending);
        const player = world.getEntity(id);
        if (!isEntityValid(player) || player.typeId !== "minecraft:player" ||
            player.getGameMode() === MC.GameMode.Spectator) return;
        for (const action of actions) {
            try { applyNativeAction(player, action); }
            catch (error) { console.warn("TaCZ " + action[0] + ": " + error); }
        }
    } catch (error) { console.warn("TaCZ behavior bridge: " + error); }
}, 1);

world.afterEvents.playerLeave.subscribe(({playerId}) => {
    forgetHeldPresentation(playerId);
    meleeLimiter.delete(playerId);
    optionsByPlayer.delete(playerId);
    workbenchSessions.delete(playerId);
    lastInteractTick.delete(playerId);
});

system.runInterval(() => updateHeldPresentation(world.getPlayers(), gunProfile, optionsFor, notifyNative), 1);
