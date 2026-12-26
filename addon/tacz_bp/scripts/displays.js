import { EntitySwingSource, ItemStack, system, world } from "@minecraft/server";
import { displayItems } from "./display_items.js";

const caseId = "tacz:gun_display_case";
const statueId = "tacz:statue";
const statueRenderId = "tacz:statue_render";
const itemId = "tacz:display_item";
const boards = new Set(["tacz:gun_pegboard", "tacz:glow_gun_pegboard"]);
const facings = ["north", "east", "south", "west"];
const steps = [[0, 0, -1], [1, 0, 0], [0, 0, 1], [-1, 0, 0]];
const facingState = "minecraft:cardinal_direction";
const connectedState = "tacz:case_edges";
const shapeState = "tacz:pegboard_shape";
const partState = "tacz:statue_part";
const lockState = "tacz:locked";
const ownerProperty = "tacz:display_owner";
const slotCount = 32;
const displayed = new Map();
const displayOwners = new Map();

const shift = (p, [x, y, z]) => ({ x: p.x + x, y: p.y + y, z: p.z + z });
const center = (p) => shift(p, [0.5, 0, 0.5]);
const positionKey = (p) => `${p.x},${p.y},${p.z}`;
const facing = (block) => Math.max(0, facings.indexOf(block.permutation.getState(facingState)));
const mode = (player) => String(player.getGameMode()).toLowerCase();
const isDisplay = (id) => id === caseId || id === statueId || boards.has(id);
const ownerKey = (dimension, tag) => dimension.id + ":" + tag;
const mountYaw = (face) => [180, -90, 0, 90][face];
const storage = (entity) => entity.getComponent("minecraft:inventory")?.container;

function setState(block, name, value) {
    const permutation = block.permutation;
    if (permutation.getState(name) !== value) block.setPermutation(permutation.withState(name, value));
}

function getBlock(dimension, position) {
    try { return dimension.getBlock(position); } catch { return undefined; }
}

function statueRoot(block) {
    if (!block.permutation.getState(partState)) return block;
    const root = getBlock(block.dimension, shift(block.location, [0, -1, 0]));
    return root?.typeId === statueId ? root : undefined;
}

function forgetDisplay(id) {
    const key = displayOwners.get(id);
    if (key === undefined) return;
    displayOwners.delete(id);
    const group = displayed.get(key);
    group.delete(id);
    if (!group.size) displayed.delete(key);
}

function trackDisplay(entity, tag) {
    const key = ownerKey(entity.dimension, tag);
    let group = displayed.get(key);
    if (!group) displayed.set(key, group = new Map());
    group.set(entity.id, entity);
    displayOwners.set(entity.id, key);
}

function localEntities(block, id) {
    const tag = positionKey(block.location);
    if (id === itemId) {
        const group = displayed.get(ownerKey(block.dimension, tag));
        if (group) return [...group.values()].filter(entity => entity.isValid);
    }
    const found = block.dimension.getEntities({type: id, location: center(block.location), maxDistance: 2.2})
        .filter(entity => entity.getDynamicProperty(ownerProperty) === tag);
    if (id === itemId) for (const entity of found) trackDisplay(entity, tag);
    return found;
}

function slotEntity(block, slot) {
    return localEntities(block, itemId).find(entity => entity.getProperty("tacz:slot") === slot);
}

function connectedNeighbors(block) {
    const face = facing(block);
    return [steps[(face + 1) % 4], steps[(face + 3) % 4], [0, 1, 0], [0, -1, 0]]
        .map(step => getBlock(block.dimension, shift(block.location, step)));
}

function updateCase(block) {
    const face = facing(block);
    const mask = connectedNeighbors(block).reduce((value, other, index) =>
        other?.typeId === caseId && facing(other) === face ? value | (8 >> index) : value, 0);
    setState(block, connectedState, mask);
}

function lockGroup(first) {
    const face = facing(first);
    const locked = !first.permutation.getState(lockState);
    const queue = [first], visited = new Set([positionKey(first.location)]);
    for (let index = 0; index < queue.length && index < 512; ++index) {
        const block = queue[index];
        setState(block, lockState, locked);
        for (const other of connectedNeighbors(block)) {
            if (other?.typeId !== caseId || facing(other) !== face) continue;
            const key = positionKey(other.location);
            if (visited.has(key)) continue;
            visited.add(key);
            queue.push(other);
        }
    }
    first.dimension.playSound(locked ? "close.iron_door" : "open.iron_door", center(first.location));
}

function pegShape(block) {
    const face = facing(block);
    const {dimension, location} = block;
    const front = getBlock(dimension, shift(location, steps[face]));
    if (!front || !boards.has(front.typeId)) return 0;
    const left = (face + 3) % 4, right = (face + 1) % 4;
    const otherFacing = facing(front);
    if (otherFacing !== left && otherFacing !== right) return 0;
    const oppositeSide = getBlock(dimension, shift(location, steps[otherFacing === left ? right : left]));
    if (oppositeSide && boards.has(oppositeSide.typeId) && facing(oppositeSide) === face) return 0;
    return otherFacing === left ? 1 : 2;
}

function isActiveSlot(shape, slot) {
    if (slot < 0 || slot >= slotCount) return false;
    if (!shape) return slot < 16;
    const secondary = slot >= 16;
    return slot % 4 !== ((shape === 1) === secondary ? 0 : 3);
}

function dropDisplayed(entity, position) {
    const container = storage(entity);
    const stack = container?.getItem(0);
    if (stack) {
        entity.dimension.spawnItem(stack, position);
        container.setItem(0, undefined);
    }
    forgetDisplay(entity.id);
    entity.remove();
}

function updateBoard(block) {
    const oldShape = block.permutation.getState(shapeState);
    const shape = pegShape(block);
    if (oldShape === shape) return;
    for (const entity of localEntities(block, itemId)) {
        const slot = entity.getProperty("tacz:slot");
        if (!isActiveSlot(shape, slot) || (slot >= 16 && oldShape !== shape)) {
            dropDisplayed(entity, center(block.location));
        }
    }
    setState(block, shapeState, shape);
}

function refreshNeighbors(block) {
    const {dimension, location} = block;
    const adjacent = [...steps, [0, 1, 0], [0, -1, 0]]
        .map(step => getBlock(dimension, shift(location, step)));
    for (const current of [block, ...adjacent]) {
        if (current?.typeId === caseId) updateCase(current);
        else if (current && boards.has(current.typeId)) updateBoard(current);
    }
}

function slotAt(block, local, clickedFace) {
    if (block.typeId === statueId) return 0;
    const direction = facing(block);
    let face = direction, start = 0;
    const shape = boards.has(block.typeId) ? block.permutation.getState(shapeState) : 0;
    if (shape) {
        const other = (direction + (shape === 1 ? 3 : 1)) % 4;
        if (clickedFace === facings[other]) {
            face = other;
            start = 16;
        }
    }
    const lateral = [local.x, local.z, 1 - local.x, 1 - local.z][face];
    const cell = value => Math.min(3, Math.max(0, Math.floor(value * 4)));
    const slot = start + cell(local.y) * 4 + cell(lateral);
    return isActiveSlot(shape, slot) ? slot : -1;
}

function slotPlacement(block, slot) {
    const face = facing(block);
    const base = center(block.location);
    const [nx, , nz] = steps[face];
    if (block.typeId === statueId) return {position: shift(base, [nx * 0.6, 1.9375, nz * 0.6]), face};
    const shape = boards.has(block.typeId) ? block.permutation.getState(shapeState) : 0;
    const dir = slot < 16 ? face : (face + (shape === 1 ? 3 : 1)) % 4;
    const [fx, , fz] = steps[dir];
    const local = slot % 16;
    const u = ((local % 4) + 0.5) / 4 - 0.5;
    const y = (Math.floor(local / 4) + 0.5) / 4;
    const depth = block.typeId === caseId ? -0.05 : -0.23;
    return {position: shift(base, [-fz * u + fx * depth, y, fx * u + fz * depth]), face: dir};
}

function pinVisual(entity, position, face) {
    const yaw = mountYaw(face);
    const old = entity.location;
    const angles = entity.getRotation();
    const velocity = entity.getVelocity();
    if (Math.abs(velocity.x) + Math.abs(velocity.y) + Math.abs(velocity.z) > 0.001) entity.clearVelocity();
    const turn = ((angles.y - yaw + 540) % 360) - 180;
    if (Math.hypot(old.x - position.x, old.y - position.y, old.z - position.z) > 0.004 ||
        Math.abs(angles.x) > 0.1 || Math.abs(turn) > 0.1) {
        entity.teleport(position, {rotation: {x: 0, y: yaw}});
    }
}

function alignDisplay(entity, block) {
    const {position, face} = slotPlacement(block, entity.getProperty("tacz:slot"));
    pinVisual(entity, position, face);
    const set = (property, value) => {
        if (entity.getProperty(property) !== value) entity.setProperty(property, value);
    };
    set("tacz:statue_mount", block.typeId === statueId);
    set("tacz:case_mount", block.typeId === caseId);
}

function ensureStatue(block) {
    if (block.permutation.getState(partState)) return;
    const above = getBlock(block.dimension, shift(block.location, [0, 1, 0]));
    if (above?.isAir) {
        above.setPermutation(block.permutation.withState(partState, true));
    } else if (above?.typeId !== statueId || !above.permutation.getState(partState)) {
        return;
    }
    const position = center(block.location);
    const face = facing(block);
    if (above?.typeId === statueId) setState(above, facingState, facings[face]);
    const [existing] = localEntities(block, statueRenderId);
    if (existing) {
        pinVisual(existing, position, face);
        return;
    }
    const entity = block.dimension.spawnEntity(statueRenderId, position, {initialPersistence: true, initialRotation: mountYaw(face)});
    try {
        entity.setDynamicProperty(ownerProperty, positionKey(block.location));
    } catch {
        entity.remove();
    }
}

function addToDisplay(player, block, slot, hand, held, model) {
    const { position, face } = slotPlacement(block, slot);
    const visual = block.dimension.spawnEntity(itemId, position, {initialPersistence: true, initialRotation: mountYaw(face)});
    try {
        visual.setProperty("tacz:item", model);
        visual.setProperty("tacz:slot", slot);
        visual.setProperty("tacz:statue_mount", block.typeId === statueId);
        visual.setProperty("tacz:case_mount", block.typeId === caseId);
        visual.setDynamicProperty(ownerProperty, positionKey(block.location));
        const payload = held.clone();
        payload.amount = 1;
        const container = storage(visual);
        if (!container) throw new Error("Display storage missing");
        container.setItem(0, payload);
        if (mode(player) !== "creative") {
            const inventory = player.getComponent("minecraft:inventory")?.container;
            if (held.amount === 1) inventory.setItem(hand, undefined);
            else {
                --held.amount;
                inventory.setItem(hand, held);
            }
        }
    } catch {
        visual.remove();
        return;
    }
    trackDisplay(visual, positionKey(block.location));
    block.dimension.playSound("block.itemframe.add_item", position);
}

function useDisplay(player, block, local, clickedFace, inventorySlot) {
    if (!player.isValid || player.dimension.id !== block.dimension.id || mode(player) === "spectator") return;
    if (player.selectedSlotIndex !== inventorySlot || !isDisplay(block.typeId)) return;
    if (block.typeId === statueId) {
        block = statueRoot(block);
        if (!block || player.isSneaking) return;
    }
    const inventory = player.getComponent("minecraft:inventory")?.container;
    const held = inventory?.getItem(inventorySlot);
    if (block.typeId === caseId) {
        if (player.isSneaking && !held) {
            lockGroup(block);
            return;
        }
        if (block.permutation.getState(lockState)) return;
    }
    const index = slotAt(block, local, clickedFace);
    if (index < 0) return;
    const current = slotEntity(block, index);
    const id = held?.typeId;
    const entry = id && displayItems[id];
    if (block.typeId === statueId) {
        if (held && !held.hasTag("tacz:gun")) return;
        if (current) dropDisplayed(current, current.location);
    } else if (current) {
        if (boards.has(block.typeId) && player.isSneaking && !held) {
            dropDisplayed(current, current.location);
            return;
        }
        const turn = current.getProperty("tacz:rotation");
        current.setProperty("tacz:rotation", (turn + 1) % 8);
        block.dimension.playSound("block.itemframe.rotate_item", current.location);
        return;
    }
    if (entry) addToDisplay(player, block, index, inventorySlot, held, entry);
}

world.beforeEvents.playerInteractWithBlock.subscribe(event => {
    const { player, block, itemStack, faceLocation, blockFace } = event;
    if (!isDisplay(block.typeId) || (player.isSneaking && itemStack && !displayItems[itemStack.typeId])) return;
    event.cancel = true;
    if (event.isFirstEvent === false) return;
    const selectedSlot = player.selectedSlotIndex;
    system.run(() => {
        try { useDisplay(player, block, faceLocation, String(blockFace).toLowerCase(), selectedSlot); } catch {}
    });
});

function targetedDisplay(player, block, ray) {
    if (!ray || !isDisplay(block.typeId) || block.typeId === statueId || player.isSneaking) return;
    if (mode(player) === "spectator" || (block.typeId === caseId && block.permutation.getState(lockState))) return;
    if (positionKey(ray.block.location) !== positionKey(block.location)) return;
    const slot = slotAt(block, ray.faceLocation, String(ray.face).toLowerCase());
    return slot >= 0 ? slotEntity(block, slot) : undefined;
}

world.afterEvents.playerSwingStart.subscribe(({player, swingSource}) => {
    if (swingSource !== EntitySwingSource.Attack && swingSource !== EntitySwingSource.Mine) return;
    try {
        const ray = player.getBlockFromViewDirection({maxDistance: 5});
        if (!ray || !boards.has(ray.block.typeId)) return;
        const entity = targetedDisplay(player, ray.block, ray);
        if (entity?.isValid) dropDisplayed(entity, entity.location);
    } catch {}
});

world.beforeEvents.playerBreakBlock.subscribe(event => {
    const {block, player} = event;
    if (!isDisplay(block.typeId) || block.typeId === statueId || player.isSneaking) return;
    try {
        const entity = targetedDisplay(player, block, player.getBlockFromViewDirection({maxDistance: 6}));
        if (!entity) return;
        event.cancel = true;
        system.run(() => {
            if (entity.isValid) dropDisplayed(entity, entity.location);
        });
    } catch {}
});

function removeDisplay(block, permutation, player) {
    const id = permutation.type.id;
    if (!isDisplay(id)) return;
    let root = block;
    if (id === statueId) {
        const top = permutation.getState(partState);
        const other = getBlock(block.dimension, shift(block.location, [0, top ? -1 : 1, 0]));
        if (other?.typeId === statueId && other.permutation.getState(partState) !== top) {
            if (top) root = other;
            other.setType("minecraft:air");
        }
        if (top && player && mode(player) !== "creative") {
            block.dimension.spawnItem(new ItemStack(statueId), center(root.location));
        }
        for (const entity of localEntities(root, statueRenderId)) entity.remove();
    }
    for (const entity of localEntities(root, itemId)) dropDisplayed(entity, entity.location);
    refreshNeighbors(block);
}

function onDisplayPlaced({block}) {
    try {
        if (block.typeId === statueId) ensureStatue(block);
        else if (isDisplay(block.typeId)) refreshNeighbors(block);
    } catch {}
}

system.beforeEvents.startup.subscribe(({blockComponentRegistry}) => {
    blockComponentRegistry.registerCustomComponent("tacz:display", {
        beforeOnPlayerPlace(event) {
            if (!boards.has(event.permutationToPlace.type.id)) return;
            const face = String(event.face).toLowerCase();
            if (facings.includes(face)) event.permutationToPlace = event.permutationToPlace.withState(facingState, face);
        },
        onPlace: onDisplayPlaced
    });
    blockComponentRegistry.registerCustomComponent("tacz:statue", {
        beforeOnPlayerPlace(event) {
            if (!getBlock(event.block.dimension, shift(event.block.location, [0, 1, 0]))?.isAir) {
                event.cancel = true;
                return;
            }
            const player = event.player;
            if (player) {
                const face = (Math.round(player.getRotation().y / 90) + 4) % 4;
                event.permutationToPlace = event.permutationToPlace.withState(facingState, facings[face]);
            }
        },
        onPlace: onDisplayPlaced,
        onTick: onDisplayPlaced
    });
});

world.afterEvents.playerPlaceBlock.subscribe(onDisplayPlaced);
world.afterEvents.playerBreakBlock.subscribe(({block, player, brokenBlockPermutation}) => {
    try { removeDisplay(block, brokenBlockPermutation, player); } catch {}
});
world.afterEvents.blockExplode.subscribe(({block, explodedBlockPermutation}) => {
    try { removeDisplay(block, explodedBlockPermutation); } catch {}
});
function restoreDisplay(entity) {
    if (!entity.isValid) return;
    if (entity.typeId === itemId && entity.getProperty("tacz:portable") > 0) {
        return;
    }
    const tag = entity.getDynamicProperty(ownerProperty);
    if (typeof tag !== "string") {
        entity.remove();
        return;
    }
    const [x, y, z] = tag.split(",").map(Number);
    const block = getBlock(entity.dimension, {x, y, z});
    if (entity.typeId === itemId) trackDisplay(entity, tag);
    if (!block) return;
    if (entity.typeId === statueRenderId) {
        if (block.typeId === statueId && !block.permutation.getState(partState)) pinVisual(entity, center(block.location), facing(block));
        else entity.remove();
    } else if (isDisplay(block.typeId) && (block.typeId !== statueId || !block.permutation.getState(partState))) {
        const shape = boards.has(block.typeId) ? block.permutation.getState(shapeState) : 0;
        if (isActiveSlot(shape, entity.getProperty("tacz:slot"))) alignDisplay(entity, block);
        else dropDisplayed(entity, center(block.location));
    } else {
        dropDisplayed(entity, center(block.location));
    }
}

world.afterEvents.entityLoad.subscribe(({entity}) => {
    if (entity.typeId === itemId || entity.typeId === statueRenderId) {
        try {
            if (entity.typeId === itemId && entity.getProperty("tacz:portable") > 0) entity.remove();
            else restoreDisplay(entity);
        } catch {}
    }
});

world.afterEvents.entityRemove.subscribe(({removedEntityId}) => forgetDisplay(removedEntityId));

world.beforeEvents.entityHurt.subscribe(event => {
    const entity = event.hurtEntity;
    if (entity.typeId !== itemId && entity.typeId !== statueRenderId && entity.typeId !== "tacz:target_upper") return;
    event.cancel = true;
});

world.afterEvents.entityHitEntity.subscribe(({hitEntity}) => {
    if (hitEntity.typeId === itemId || hitEntity.typeId === statueRenderId) {
        try { restoreDisplay(hitEntity); } catch {}
    }
});
