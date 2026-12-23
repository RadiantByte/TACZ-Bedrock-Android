import { system, world } from "@minecraft/server";

const normals = {
    down: [0, -1, 0, "horizontal"], up: [0, 1, 0, "horizontal"], north: [0, 0, -1, "front"],
    south: [0, 0, 1, "front"], west: [-1, 0, 0, "side"], east: [1, 0, 0, "side"]
};
const legacyMarks = new Set(["tacz:block_impact", "tacz:block_impact_horizontal", "tacz:block_impact_front", "tacz:block_impact_side"]);
const lastMarks = new Map();
let lastTick = -1;
let soundsThisTick = 0;

function digSound(type) {
    if (/log|wood|plank|craft|stem|hyphae|bamboo/.test(type)) return "dig.wood";
    if (/grass|dirt|podzol|mycelium|moss|leaves|farmland/.test(type)) return "dig.grass";
    if (/sand|gravel|snow|powder/.test(type)) return "dig.sand";
    if (/glass|ice|frosted/.test(type)) return "dig.glass";
    return "dig.stone";
}

export function emitBlockImpact(block, face, hit) {
    const normal = normals[face];
    if (!normal) return;
    const tick = system.currentTick;
    if (tick !== lastTick) {
        lastTick = tick;
        soundsThisTick = 0;
    }
    const [nx, ny, nz, plane] = normal;
    const {dimension, typeId} = block;
    const offset = 0.0015;
    const position = {x: hit.x + nx * offset, y: hit.y + ny * offset, z: hit.z + nz * offset};
    const key = `${dimension.id}:${face}:${Math.round(hit.x * 16)},${Math.round(hit.y * 16)},${Math.round(hit.z * 16)}`;
    try {
        if (soundsThisTick++ < 4) dimension.playSound(digSound(typeId), hit, {volume: 0.45});
        const last = lastMarks.get(key);
        if (last !== undefined && tick - last < 100) return;
        if (last !== undefined) lastMarks.delete(key);
        for (const [recent, time] of lastMarks) {
            if (tick - time < 180) break;
            lastMarks.delete(recent);
        }
        if (lastMarks.size >= 96) return;
        dimension.spawnParticle("tacz:mark_" + plane, position);
        lastMarks.set(key, tick);
    } catch {}
}

world.afterEvents.entityLoad.subscribe(({entity}) => {
    if (legacyMarks.has(entity.typeId)) {
        try { entity.remove(); } catch {}
    }
});
