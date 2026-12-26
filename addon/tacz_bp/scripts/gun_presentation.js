import { EquipmentSlot, GameMode, system, world } from "@minecraft/server";
import { displayItems } from "./display_items.js";

const presentations = new Map();
const dropped = new Map();
const displayEntity = "tacz:display_item";
const portableProperty = "tacz:portable";
const animation = "animation.tacz.player.";
const hold = { controller: "controller.animation.tacz.hold", blendOutTime: 0.1 };
const actionController = "controller.animation.tacz.action";
const maxDropVisuals = 48;

function removeVisual(entry) {
    if (entry?.visual?.isValid) {
        try { entry.visual.remove(); } catch {}
    }
}

function updateDrop(entry, entity) {
    const model = displayItems[entry.item];
    const location = entity.location;
    if (!entry.visual?.isValid || entry.visual.dimension.id !== entity.dimension.id) {
        removeVisual(entry);
        entry.visual = entity.dimension.spawnEntity(displayEntity, location);
        entry.visual.setProperty(portableProperty, 1);
        entry.visual.setProperty("tacz:item", model);
        entry.position = location;
        return;
    }
    const previous = entry.position;
    if (!previous || Math.hypot(location.x - previous.x, location.y - previous.y,
        location.z - previous.z) > 0.025) {
        entry.visual.teleport(location);
        entry.position = location;
    }
}

const movementKey = "tacz:movement_restore";
let localPlayer, signal;
let lastSync = -100, lastDimension;
let dirty = false;

function stateFor(player) {
    let state = presentations.get(player.id);
    if (!state) {
        state = {};
        presentations.set(player.id, state);
        const saved = player.getDynamicProperty(movementKey);
        if (typeof saved === "string") {
            try { state.movement = JSON.parse(saved); } catch {}
        }
    }
    return state;
}

export function setGunStance(player, gun, flags, factor) {
    const state = stateFor(player);
    state.stance = { gun, slot: player.selectedSlotIndex, flags, factor, tick: system.currentTick };
}

function updateMovement(player, state, factor) {
    if (!state.movement && factor === 1) return;
    const attr = player.getComponent("minecraft:movement");
    if (!attr) return;
    const current = attr.currentValue;
    const prev = state.movement;
    const owned = prev && Math.abs(current - prev.applied) < 0.000001;
    if (owned && prev.factor === factor && factor !== 1) return;
    if (factor === 1) {
        if (owned) attr.setCurrentValue(prev.base);
        state.movement = undefined;
        player.setDynamicProperty(movementKey, undefined);
        return;
    }
    const base = owned ? prev.base : current;
    if (!Number.isFinite(base) || base <= 0) return;
    const value = base * factor;
    if (!attr.setCurrentValue(value)) return;
    state.movement = { base, applied: attr.currentValue, factor };
    player.setDynamicProperty(movementKey, JSON.stringify(state.movement));
}

export function shotOrigin(player, eye) {
    const last = presentations.get(player.id);
    const pos = player.location;
    const prev = last?.feet;
    if (!prev || last.dimension !== player.dimension.id || system.currentTick - last.tick !== 1 ||
        Math.hypot(pos.x - prev.x, pos.y - prev.y, pos.z - prev.z) > 1) return eye;
    return { x: eye.x + (prev.x - pos.x) * 0.5, y: eye.y + (prev.y - pos.y) * 0.5,
        z: eye.z + (prev.z - pos.z) * 0.5 };
}

export function updateHeldPresentation(players, gunProfile, optionsFor, notifyNative) {
    for (const player of players) {
        try {
            if (optionsFor(player).native) {
                localPlayer = player;
                signal = notifyNative;
            }
            const state = stateFor(player);
            const inventory = player.getComponent("minecraft:inventory")?.container;
            const id = inventory?.getItem(player.selectedSlotIndex)?.typeId;
            const alive = player.getGameMode() !== GameMode.Spectator &&
                player.getComponent("minecraft:health")?.currentValue > 0;
            const profile = alive && gunProfile(id);
            const active = profile && state.stance?.gun === id && state.stance.slot === player.selectedSlotIndex &&
                system.currentTick - state.stance.tick <= 18;
            if (!active) state.stance = undefined;
            const flags = active ? state.stance.flags : 0;
            let pose;
            if (profile && !player.isSleeping && !player.isSwimming && !player.isGliding) {
                if (profile.pose === "minigun") pose = "minigun";
                else if (active ? flags & 4 : player.isSprinting) pose = "sprint";
                else pose = (flags & 1) && profile.pose !== "hold" ? "aim" : "hold";
            }
            if (pose !== state.pose || (pose && (id !== state.poseGun || system.currentTick >= state.refreshPose))) {
                try {
                    player.playAnimation(animation + (pose ?? "release"), hold);
                    if (!pose) player.playAnimation(animation + "release", { controller: actionController, blendOutTime: 0.05 });
                    state.pose = pose;
                    state.poseGun = id;
                    state.refreshPose = system.currentTick + 20;
                } catch {}
            }
            state.feet = profile ? player.location : undefined;
            state.dimension = player.dimension.id;
            state.tick = system.currentTick;
            const factor = active && Number.isFinite(state.stance.factor) ? Math.max(0, Math.min(3, state.stance.factor)) : 1;
            updateMovement(player, state, factor);
        } catch {}
    }
}

export function toggleSling(player) {
    const equipment = player.getComponent("minecraft:equippable");
    const inventory = player.getComponent("minecraft:inventory")?.container;
    if (!equipment || !inventory) return;
    const slot = EquipmentSlot.Offhand;
    const worn = equipment.getEquipment(slot);
    const message = text => player.onScreenDisplay.setActionBar(text);
    if (worn && !worn.hasTag("tacz:gun")) return message("Offhand is occupied");
    let index = player.selectedSlotIndex;
    if (worn) {
        if (inventory.getItem(index)) {
            index = 0;
            while (index < inventory.size && inventory.getItem(index)) ++index;
            if (index >= inventory.size) return message("Inventory is full");
        }
        if (!equipment.setEquipment(slot, undefined)) return;
        try { inventory.setItem(index, worn); }
        catch (error) { equipment.setEquipment(slot, worn); throw error; }
        return;
    }
    const gun = inventory.getItem(index);
    if (!gun?.hasTag("tacz:gun")) return message("Select a gun to sling");
    inventory.setItem(index, undefined);
    try {
        if (!equipment.setEquipment(slot, gun)) inventory.setItem(index, gun);
    } catch (error) { inventory.setItem(index, gun); throw error; }
}

export function playGunAction(player, action, gun) {
    if (!gun || !["fire", "reload", "melee"].includes(action)) return;
    const state = presentations.get(player.id);
    if (state?.action === action && system.currentTick - state.actionTick < (action === "fire" ? 2 : 6)) return;
    try { player.playAnimation(animation + action, { controller: actionController, blendOutTime: 0.08 }); } catch {}
    if (state) {
        state.action = action;
        state.actionTick = system.currentTick;
    }
}

export function forgetHeldPresentation(playerId) {
    presentations.delete(playerId);
    if (localPlayer && (!localPlayer.isValid || localPlayer.id === playerId)) {
        localPlayer = undefined;
        for (const entry of dropped.values()) removeVisual(entry);
        dirty = true;
    }
}

function syncDrops() {
    if (!localPlayer?.isValid || !signal) return false;
    const ids = [];
    for (const [id, entry] of dropped) {
        if (entry.entity.isValid && entry.entity.dimension.id === localPlayer.dimension.id) ids.push(id);
    }
    const accepted = signal(localPlayer, "drop_batch_" + ids.join("_"));
    if (accepted) {
        lastSync = system.currentTick;
        dirty = false;
    }
    return accepted;
}

function rememberDrop(entity) {
    if (entity.typeId !== "minecraft:item" || dropped.size >= maxDropVisuals || dropped.has(entity.id)) return;
    try {
        const item = entity.getComponent("minecraft:item")?.itemStack;
        if (!item?.hasTag("tacz:gun") || !Number.isInteger(displayItems[item.typeId]) || !/^-?[0-9]{1,19}$/.test(entity.id)) return;
        const entry = { entity, item: item.typeId };
        dropped.set(entity.id, entry);
        dirty = true;
        if (localPlayer?.isValid && entity.dimension.id === localPlayer.dimension.id && syncDrops())
            updateDrop(entry, entity);
    } catch { dirty = true; }
}

world.afterEvents.entitySpawn.subscribe(({entity}) => rememberDrop(entity));
world.afterEvents.entityLoad.subscribe(({entity}) => rememberDrop(entity));
world.afterEvents.entityRemove.subscribe(({removedEntityId}) => {
    const entry = dropped.get(removedEntityId);
    if (!entry) return;
    removeVisual(entry);
    dropped.delete(removedEntityId);
    dirty = true;
});

system.runInterval(() => {
    if (!localPlayer?.isValid || (!dirty && !dropped.size)) return;
    const dimension = localPlayer.dimension.id;
    if (dimension !== lastDimension) {
        lastDimension = dimension;
        dirty = true;
    }
    const accepted = (!dirty && system.currentTick - lastSync < 8) || syncDrops();
    for (const [id, entry] of dropped) {
        try {
            if (entry.entity.isValid) {
                if (accepted && entry.entity.dimension.id === dimension)
                    updateDrop(entry, entry.entity);
                else removeVisual(entry);
                continue;
            }
        } catch {}
        removeVisual(entry);
        dropped.delete(id);
        dirty = true;
    }
}, 1);
