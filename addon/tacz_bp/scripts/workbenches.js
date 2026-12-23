import { BlockVolume, ItemStack, system, world } from "@minecraft/server";

const vertical = "tacz:attachment_workbench";
const horizontal = "tacz:gun_smith_table";
const state = "tacz:bench_head";
const visualId = "tacz:attachment_workbench_render";
const ownerProperty = "tacz:workbench_owner";
const yawByFacing = {north: 180, east: -90, south: 0, west: 90};
const checkedSections = new Set();
const pendingSections = new Map();
const sectionWalk = [0, -1, 1];
const offsets = { north: [-1, 0, 0], east: [0, 0, -1], south: [1, 0, 0], west: [0, 0, 1] };
const hasHead = (id) => id === vertical || id === horizontal;

function partner(block, permutation) {
    const { id } = permutation.type;
    const offset = id === vertical ? [0, 1, 0] : offsets[permutation.getState("minecraft:cardinal_direction")];
    const direction = permutation.getState(state) ? -1 : 1;
    const { x, y, z } = block.location;
    try {
        return block.dimension.getBlock({
            x: x + direction * offset[0], y: y + direction * offset[1], z: z + direction * offset[2]
        });
    } catch {
        return undefined;
    }
}

function visualOrigin(location) {
    return {x: location.x + 0.5, y: location.y, z: location.z + 0.5};
}

function benchVisuals(dimension, location) {
    const {x, y, z} = location;
    const owner = `${x},${y},${z}`;
    return dimension.getEntities({type: visualId, location: visualOrigin(location), maxDistance: 0.25})
        .filter(entity => entity.getDynamicProperty(ownerProperty) === owner);
}

function ensureVisual(block) {
    const {dimension, location, permutation} = block;
    const [existing, ...duplicates] = benchVisuals(dimension, location);
    for (const duplicate of duplicates) duplicate.remove();
    if (existing) return;
    const yaw = yawByFacing[permutation.getState("minecraft:cardinal_direction")] ?? 180;
    const entity = dimension.spawnEntity(visualId, visualOrigin(location), {initialRotation: yaw, initialPersistence: true});
    try {
        entity.setDynamicProperty(ownerProperty, `${location.x},${location.y},${location.z}`);
    } catch (error) {
        entity.remove();
        throw error;
    }
}

function updateBench({block}) {
    const permutation = block.permutation;
    if (!hasHead(permutation.type.id) || permutation.getState(state)) return;
    try {
        const head = partner(block, permutation);
        if (head?.isAir) head.setPermutation(permutation.withState(state, true));
        if (permutation.type.id === vertical) ensureVisual(block);
    } catch {}
}

function queueWorkshopRepairs(dimension, location) {
    const bx = Math.floor(location.x / 16) * 16;
    const by = Math.floor(location.y / 16) * 16;
    const bz = Math.floor(location.z / 16) * 16;
    const height = dimension.heightRange;
    for (const dx of sectionWalk) {
        for (const dz of sectionWalk) {
            for (const dy of sectionWalk) {
                const x = bx + dx * 16;
                const y = by + dy * 16;
                const z = bz + dz * 16;
                if (y >= height.max || y + 16 <= height.min) continue;
                const key = `${dimension.id}:${x},${y},${z}`;
                if (checkedSections.has(key) || pendingSections.has(key) ||
                    !dimension.isChunkLoaded({x, y: Math.max(y, height.min), z})) continue;
                if (pendingSections.size >= 96) return;
                pendingSections.set(key, {
                    dimension, from: {x, y: Math.max(y, height.min), z},
                    to: {x: x + 15, y: Math.min(y + 15, height.max - 1), z: z + 15}
                });
            }
        }
    }
}

system.runInterval(() => {
    for (const player of world.getAllPlayers()) {
        queueWorkshopRepairs(player.dimension, player.location);
    }
}, 40);

system.runInterval(() => {
    const next = pendingSections.entries().next();
    if (next.done) return;
    const [key, {dimension, from, to}] = next.value;
    pendingSections.delete(key);
    try {
        const matches = dimension.getBlocks(new BlockVolume(from, to), {includeTypes: [vertical]});
        for (const location of matches.getBlockLocationIterator()) {
            const block = dimension.getBlock(location);
            if (block) updateBench({block});
        }
        if (checkedSections.size >= 1024) checkedSections.delete(checkedSections.values().next().value);
        checkedSections.add(key);
    } catch {}
}, 5);

export function registerWorkbenches(registry, onPlayerInteract) {
    registry.registerCustomComponent("tacz:workbench", {
        beforeOnPlayerPlace(event) {
            const permutation = event.permutationToPlace;
            if (!hasHead(permutation.type.id)) return;
            if (!partner(event.block, permutation)?.isAir) event.cancel = true;
        },
        onPlace: updateBench,
        onPlayerInteract
    });
    registry.registerCustomComponent("tacz:workbench_visual", {onTick: updateBench});
}

function removePartner(block, permutation, player) {
    const { id } = permutation.type;
    if (!hasHead(id)) return;
    const head = permutation.getState(state);
    if (head === undefined) return;
    const other = partner(block, permutation);
    if (id === vertical && (!head || other?.typeId === vertical)) {
        for (const entity of benchVisuals(block.dimension, head ? other.location : block.location)) entity.remove();
    }
    if (other?.typeId !== id || other.permutation.getState(state) === head) return;
    if (other.permutation.getState("minecraft:cardinal_direction") !== permutation.getState("minecraft:cardinal_direction")) return;
    other.setType("minecraft:air");
    if (head && player && String(player.getGameMode()).toLowerCase() !== "creative") {
        block.dimension.spawnItem(new ItemStack(id), block.location);
    }
}

world.afterEvents.playerPlaceBlock.subscribe(updateBench);
world.afterEvents.entityLoad.subscribe(({entity}) => {
    if (entity.typeId !== visualId) return;
    try {
        const value = entity.getDynamicProperty(ownerProperty);
        if (typeof value !== "string") {
            entity.remove();
            return;
        }
        const [x, y, z] = value.split(",").map(Number);
        const block = entity.dimension.getBlock({x, y, z});
        if (block && (block.typeId !== vertical || block.permutation.getState(state))) entity.remove();
    } catch {}
});
world.afterEvents.playerBreakBlock.subscribe(({block, player, brokenBlockPermutation}) => {
    try { removePartner(block, brokenBlockPermutation, player); } catch {}
});
world.afterEvents.blockExplode.subscribe(({block, explodedBlockPermutation}) => {
    try { removePartner(block, explodedBlockPermutation); } catch {}
});
