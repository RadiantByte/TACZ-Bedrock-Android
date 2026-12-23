import { system, world } from "@minecraft/server";

const cartId = "tacz:target_minecart";
const rails = new Set(["minecraft:rail", "minecraft:golden_rail", "minecraft:detector_rail", "minecraft:activator_rail"]);
const railYaw = [90, 0, 0, 0, 90, 90, -45, 45, -45, 45];

world.beforeEvents.playerInteractWithBlock.subscribe(event => {
    const { block, player, itemStack } = event;
    if (itemStack?.typeId !== cartId || !rails.has(block.typeId)) return;
    event.cancel = true;
    if (event.isFirstEvent === false) return;
    const { dimension, location } = block;
    const slot = player.selectedSlotIndex;
    system.run(() => {
        try {
            if (!player.isValid || player.dimension.id !== dimension.id || player.selectedSlotIndex !== slot) return;
            const rail = dimension.getBlock(location);
            if (!rail || !rails.has(rail.typeId)) return;
            const mode = String(player.getGameMode()).toLowerCase();
            const inventory = player.getComponent("minecraft:inventory")?.container;
            const held = inventory?.getItem(slot);
            if (held?.typeId !== cartId || mode === "spectator") return;
            if (mode === "adventure" && !held.getCanPlaceOn().includes(rail.typeId)) return;
            const direction = Number(rail.permutation.getState("rail_direction") ?? 0);
            const position = { x: location.x + 0.5, y: location.y + 0.5, z: location.z + 0.5 };
            const nearby = dimension.getEntities({ families: ["minecart"], location: position, maxDistance: 0.9 });
            if (nearby.some(cart => Math.abs(cart.location.y - position.y) < 0.75)) return;
            if (direction >= 2 && direction <= 5) position.y += 0.5;
            const cart = dimension.spawnEntity(cartId, position, { initialRotation: railYaw[direction] ?? 0 });
            try {
                if (held.nameTag) cart.nameTag = held.nameTag;
                if (mode !== "creative") {
                    if (held.amount === 1) inventory.setItem(slot, undefined);
                    else {
                        --held.amount;
                        inventory.setItem(slot, held);
                    }
                }
            } catch {
                cart.remove();
            }
        } catch {}
    });
});

const activeCarts = new Map();
const slopes = { 2: -45, 3: 45, 4: 45, 5: -45 };

function monitorCart({entity}) {
    if (entity.typeId === cartId) activeCarts.set(entity.id, {entity});
}

world.afterEvents.entitySpawn.subscribe(monitorCart);
world.afterEvents.entityLoad.subscribe(monitorCart);
world.afterEvents.entityRemove.subscribe(({removedEntityId}) => activeCarts.delete(removedEntityId));

system.runInterval(() => {
    const tick = system.currentTick;
    for (const [id, entry] of activeCarts) {
        const {entity} = entry;
        if (!entity.isValid) {
            activeCarts.delete(id);
            continue;
        }
        try {
            const {x, y, z} = entity.location;
            const pos = {x: Math.floor(x), y: Math.floor(y + 0.1), z: Math.floor(z)};
            const yaw = entity.getRotation().y;
            if (entry.tick !== undefined && tick - entry.tick < 10 && entry.x === pos.x &&
                entry.y === pos.y && entry.z === pos.z && entry.yaw === yaw) continue;
            Object.assign(entry, pos, {yaw, tick});
            const dimension = entity.dimension;
            let rail = dimension.getBlock(pos);
            if (!rail || !rails.has(rail.typeId)) rail = dimension.getBlock({...pos, y: pos.y - 1});
            const direction = rail && rails.has(rail.typeId) ? rail.permutation.getState("rail_direction") : undefined;
            const reverse = ((yaw - (railYaw[direction] ?? 0) + 540) % 360) - 180;
            const slope = (slopes[direction] ?? 0) * (Math.abs(reverse) > 90 ? -1 : 1);
            if (entity.getProperty("tacz:rail_slope") !== slope) entity.setProperty("tacz:rail_slope", slope);
        } catch {}
    }
}, 2);
