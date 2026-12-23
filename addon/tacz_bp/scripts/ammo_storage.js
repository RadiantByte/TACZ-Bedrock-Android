import { ItemStack, ItemTypes, system, world } from "@minecraft/server";
import { ActionFormData, FormCancelationReason } from "@minecraft/server-ui";
import { ammoDetails, isAmmunition, isStoredItem } from "./ammunition.js";

const tiers = {
    "tacz:ammo_storage": { capacity: 216, upgrade: "minecraft:gold_ingot", next: "tacz:ammo_storage_gold" },
    "tacz:ammo_storage_gold": { capacity: 432, upgrade: "minecraft:diamond", next: "tacz:ammo_storage_diamond" },
    "tacz:ammo_storage_diamond": { capacity: 864 }
};
const packedProperty = "tacz:stored_ammo";
const openForms = new Set();
const empty = () => Object.create(null);
const key = (block) => `tacz:store:${block.dimension.id}:${block.x}:${block.y}:${block.z}`;
const maxAmount = (id) => new ItemStack(id).maxAmount;

function decode(raw) {
    const items = empty();
    try {
        if (typeof raw !== "string") return items;
        for (const [id, count] of Object.entries(JSON.parse(raw)).slice(0, 27)) {
            if (isStoredItem(id) && ItemTypes.get(id) && Number.isInteger(count) && count > 0) {
                items[id] = Math.min(55296, count);
            }
        }
    } catch {}
    return items;
}

const read = (block) => decode(world.getDynamicProperty(key(block)));
const write = (block, contents) => world.setDynamicProperty(key(block),
    Object.keys(contents).length ? JSON.stringify(contents) : undefined);
const used = (contents) => Object.entries(contents).reduce((sum, [id, count]) =>
    sum + Math.ceil(count / maxAmount(id)), 0);

function isNear(player, block) {
    const p = player.location, b = block.location;
    return player.isValid && player.dimension.id === block.dimension.id &&
        Math.hypot(p.x - b.x - 0.5, p.y - b.y - 0.5, p.z - b.z - 0.5) <= 8;
}

function depositFromInventory(inventory, items, capacity, heldSlot) {
    let usedStacks = used(items);
    const first = heldSlot ?? 0;
    const end = heldSlot === undefined ? Math.min(inventory.size, 36) : heldSlot + 1;
    for (let slot = first; slot < end; ++slot) {
        const stack = inventory.getItem(slot);
        if (!stack || !isAmmunition(stack.typeId)) continue;
        const id = stack.typeId;
        const count = items[id] ?? 0;
        if (!count && Object.keys(items).length >= 27) continue;
        const oldStacks = Math.ceil(count / stack.maxAmount);
        const space = (capacity - usedStacks + oldStacks) * stack.maxAmount - count;
        const moved = Math.min(space, stack.amount);
        if (moved <= 0) continue;
        if (moved === stack.amount) inventory.setItem(slot, undefined);
        else {
            stack.amount -= moved;
            inventory.setItem(slot, stack);
        }
        items[id] = count + moved;
        usedStacks += Math.ceil(items[id] / stack.maxAmount) - oldStacks;
    }
}

async function openStorage(player, block) {
    if (!isNear(player, block)) return;
    const tier = tiers[block.typeId];
    if (!tier) return;
    const snapshot = read(block);
    const types = Object.keys(snapshot).sort();
    const form = new ActionFormData().title("TaCZ Ammo Storage").body(`${used(snapshot)} / ${tier.capacity} stacks`);
    form.button("Store held ammo");
    form.button("Store all ammo");
    for (const id of types) {
        const ammo = ammoDetails(id);
        form.button(`Take ${ammo?.name ?? "Ammo Workbench (old save)"}  ×${snapshot[id]}`, ammo?.icon);
    }
    let result;
    for (let attempt = 0; attempt < 4 && isNear(player, block); ++attempt) {
        result = await form.show(player);
        if (result.cancelationReason !== FormCancelationReason.UserBusy) break;
        await new Promise(resolve => system.runTimeout(resolve, 3));
    }
    if (!result || result.canceled || !isNear(player, block) || tiers[block.typeId] !== tier) return;
    const inventory = player.getComponent("minecraft:inventory")?.container;
    if (!inventory) return;
    const live = read(block);
    if (result.selection === 0 || result.selection === 1) {
        depositFromInventory(inventory, live, tier.capacity, result.selection === 0 ? player.selectedSlotIndex : undefined);
    } else {
        const id = types[result.selection - 2];
        if (!id || !live[id]) return;
        const stack = new ItemStack(id, Math.min(live[id], maxAmount(id)));
        const requested = stack.amount;
        const leftover = inventory.addItem(stack);
        live[id] -= requested - (leftover?.amount ?? 0);
        if (live[id] <= 0) delete live[id];
    }
    write(block, live);
    player.playSound("random.click");
}

function interact(player, block) {
    if (!player || !isNear(player, block)) return;
    const tier = tiers[block.typeId];
    if (!tier) return;
    if (player.isSneaking && tier.next) {
        const inventory = player.getComponent("minecraft:inventory")?.container;
        const slot = player.selectedSlotIndex;
        const item = inventory?.getItem(slot);
        if (item?.typeId === tier.upgrade) {
            const facing = block.permutation.getState("minecraft:cardinal_direction");
            block.setType(tier.next);
            block.setPermutation(block.permutation.withState("minecraft:cardinal_direction", facing));
            if (String(player.getGameMode()).toLowerCase() !== "creative") {
                if (item.amount === 1) inventory.setItem(slot, undefined);
                else { item.amount--; inventory.setItem(slot, item); }
            }
            player.playSound("random.anvil_use");
            return;
        }
    }
    if (openForms.has(player.id)) return;
    openForms.add(player.id);
    void openStorage(player, block).catch(() => {}).finally(() => openForms.delete(player.id));
}

function dropStorage(block, oldType, shouldDrop) {
    if (!tiers[oldType]) return;
    const contents = read(block);
    if (shouldDrop || Object.keys(contents).length) {
        const carried = new ItemStack(Object.keys(contents).length ? oldType + "_item" : oldType);
        if (Object.keys(contents).length) carried.setDynamicProperty(packedProperty, JSON.stringify(contents));
        block.dimension.spawnItem(carried, { x: block.x + 0.5, y: block.y + 0.5, z: block.z + 0.5 });
    }
    write(block, empty());
}

system.beforeEvents.startup.subscribe(({ blockComponentRegistry }) => {
    blockComponentRegistry.registerCustomComponent("tacz:ammo_storage", {
        beforeOnPlayerPlace({ block, player, permutationToPlace }) {
            const id = permutationToPlace.type.id;
            if (!tiers[id] || !player) return;
            const inventory = player.getComponent("minecraft:inventory")?.container;
            const item = inventory?.getItem(player.selectedSlotIndex);
            if (!item || item.typeId !== id + "_item") return;
            const contents = decode(item.getDynamicProperty(packedProperty));
            const {dimension, location} = block;
            system.run(() => {
                try {
                    const placed = dimension.getBlock(location);
                    if (placed?.typeId === id) write(placed, contents);
                } catch {}
            });
        },
        onPlayerInteract({ player, block }) {
            system.run(() => { try { interact(player, block); } catch {} });
        }
    });
});
world.afterEvents.playerBreakBlock.subscribe(({ block, player, brokenBlockPermutation }) => {
    try { dropStorage(block, brokenBlockPermutation.type.id, String(player.getGameMode()).toLowerCase() !== "creative"); } catch {}
});
world.afterEvents.blockExplode.subscribe(({ block, explodedBlockPermutation }) => {
    try { dropStorage(block, explodedBlockPermutation.type.id, false); } catch {}
});
