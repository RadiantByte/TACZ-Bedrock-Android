import { ItemStack, system, world } from "@minecraft/server";

const blockId = "tacz:target";
const visualId = "tacz:target_upper";
const ownerId = "tacz:target_owner";
const facings = ["north", "east", "south", "west"];
const powerTokens = new Map();
const resetTokens = new Map();

const keyFor = (dimension, p) => `blk:${dimension.id}:${p.x},${p.y},${p.z}`;
const offsetY = (p, dy) => ({ x: p.x, y: p.y + dy, z: p.z });
const center = (p) => ({ x: p.x + 0.5, y: p.y, z: p.z + 0.5 });
const partOf = (permutation) => Number(permutation.getState("tacz:part") === 1);
const isTarget = (block, part) => block?.typeId === blockId && partOf(block.permutation) === part;

function getParts(block) {
    const { dimension, location } = block;
    const position = offsetY(location, -partOf(block.permutation));
    const lower = dimension.getBlock(position);
    if (!isTarget(lower, 0)) return undefined;
    return { dimension, position, lower, upper: dimension.getBlock(offsetY(position, 1)),
        key: keyFor(dimension, position), facing: lower.permutation.getState("minecraft:cardinal_direction") };
}

function setState(part, name, value) {
    const permutation = part.permutation;
    if (permutation.getState(name) !== value) part.setPermutation(permutation.withState(name, value));
}

function setBoth(parts, name, value) {
    setState(parts.lower, name, value);
    if (isTarget(parts.upper, 1)) setState(parts.upper, name, value);
}

function visuals(parts) {
    return parts.dimension.getEntities({type: visualId, location: center(parts.position), maxDistance: 0.5})
        .filter(entity => entity.getDynamicProperty(ownerId) === parts.key);
}

function ensureVisual(parts) {
    if (!isTarget(parts.upper, 1)) return;
    let [entity, ...duplicates] = visuals(parts);
    for (const duplicate of duplicates) duplicate.remove();
    if (!entity) {
        const yaw = 180 + Math.max(0, facings.indexOf(parts.facing)) * 90;
        entity = parts.dimension.spawnEntity(visualId, center(parts.position), {
            initialRotation: yaw > 180 ? yaw - 360 : yaw, initialPersistence: true
        });
        try { entity.setDynamicProperty(ownerId, parts.key); }
        catch (error) { entity.remove(); throw error; }
    }
    const tilt = parts.lower.permutation.getState("tacz:stand") ? 0 : 90;
    if (entity.getProperty("tacz:tilt") !== tilt) entity.setProperty("tacz:tilt", tilt);
}

function setUpright(parts, stand) {
    if (parts.lower.permutation.getState("tacz:stand") === stand) return;
    setBoth(parts, "tacz:stand", stand);
    resetTokens.delete(parts.key);
    ensureVisual(parts);
}

export function toggleTarget(block) {
    const parts = getParts(block);
    if (!parts) return undefined;
    const stand = !parts.lower.permutation.getState("tacz:stand");
    setUpright(parts, stand);
    return { stand, key: parts.key };
}

export function hitTarget(block, face, location) {
    const parts = getParts(block);
    if (!parts) return undefined;
    const upper = partOf(block.permutation) === 1;
    const x = Math.abs(location.x - 0.5), y = Math.abs(location.y - 0.32), z = Math.abs(location.z - 0.5);
    const distance = face === "up" || face === "down" ? Math.max(x, z)
        : (face === "north" || face === "south" ? Math.max(x, y) : Math.max(y, z));
    const power = upper ? Math.max(1, Math.ceil(15 * Math.max(0, 1 - distance / 0.25))) : 1;
    setBoth(parts, "tacz:power", power);
    const token = {};
    powerTokens.set(parts.key, token);
    system.runTimeout(() => {
        if (powerTokens.get(parts.key) !== token) return;
        powerTokens.delete(parts.key);
        try {
            const lower = parts.dimension.getBlock(parts.position);
            if (isTarget(lower, 0)) setBoth(getParts(lower), "tacz:power", 0);
        } catch {}
    }, 8);
    if (face === parts.facing && parts.lower.permutation.getState("tacz:stand")) {
        setUpright(parts, false);
        const reset = {};
        resetTokens.set(parts.key, reset);
        system.runTimeout(() => {
            if (resetTokens.get(parts.key) !== reset) return;
            resetTokens.delete(parts.key);
            try {
                const live = parts.dimension.getBlock(parts.position);
                if (isTarget(live, 0)) setUpright(getParts(live), true);
            } catch {}
        }, 100);
    }
    return { key: parts.key, bullseye: power >= 8 };
}

function buildUpper(lower, upper) {
    const permutation = lower.permutation;
    if (!upper?.isAir) return;
    upper.setPermutation(permutation.withState("tacz:part", 1));
}

function updateTarget({block}) {
    if (!isTarget(block, 0)) return;
    try {
        const parts = getParts(block);
        buildUpper(block, parts.upper);
        ensureVisual(parts);
        if (block.permutation.getState("tacz:power") && !powerTokens.has(parts.key)) setBoth(parts, "tacz:power", 0);
    } catch {}
}

export function registerTarget(registry) {
    registry.registerCustomComponent("tacz:target", {
        beforeOnPlayerPlace(event) {
            try {
                if (!event.block.dimension.getBlock(offsetY(event.block.location, 1))?.isAir) event.cancel = true;
            } catch { event.cancel = true; }
        },
        onPlace: updateTarget,
        onTick: updateTarget
    });
}

world.afterEvents.playerPlaceBlock.subscribe(updateTarget);

function removeOther(block, permutation, player) {
    if (permutation.type.id !== blockId) return;
    const part = partOf(permutation);
    const {dimension, location} = block;
    const position = offsetY(location, -part);
    const other = dimension.getBlock(offsetY(location, part ? -1 : 1));
    if (isTarget(other, 1 - part)) other.setType("minecraft:air");
    if (part && player && String(player.getGameMode()).toLowerCase() !== "creative") {
        dimension.spawnItem(new ItemStack("tacz:target_item"), center(position));
    }
    const key = keyFor(dimension, position);
    for (const entity of visuals({key, dimension, position})) entity.remove();
    powerTokens.delete(key);
    resetTokens.delete(key);
}

world.afterEvents.playerBreakBlock.subscribe(({block, player, brokenBlockPermutation}) => {
    try { removeOther(block, brokenBlockPermutation, player); } catch {}
});
world.afterEvents.blockExplode.subscribe(({block, explodedBlockPermutation}) => {
    try { removeOther(block, explodedBlockPermutation); } catch {}
});

world.afterEvents.entityLoad.subscribe(({entity}) => {
    if (entity.typeId !== visualId) return;
    try {
        const {x, y, z} = entity.location;
        const position = {x: Math.floor(x), y: Math.floor(y + 0.001), z: Math.floor(z)};
        const block = entity.dimension.getBlock(position);
        if (entity.getDynamicProperty(ownerId) !== keyFor(entity.dimension, position) || (block && !isTarget(block, 0))) {
            entity.remove();
        }
    } catch {}
});
