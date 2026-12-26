import { GameMode, ItemTypes } from "@minecraft/server";
import { ActionFormData } from "@minecraft/server-ui";

const caliberBox = "tacz:creative_ammo";
const allCalibersBox = "tacz:creative_ammo_all";
const caliberProperty = "tacz:caliber";

export function hasCreativeAmmo(inventory, ammoId) {
    for (let slot = 0; slot < Math.min(inventory.size, 36); ++slot) {
        const item = inventory.getItem(slot);
        if (item?.typeId === allCalibersBox ||
            (item?.typeId === caliberBox && item.getDynamicProperty(caliberProperty) === ammoId)) return true;
    }
    return false;
}

export async function selectedCreativeCaliber(player, stack, ammoIds) {
    if (stack?.typeId !== caliberBox || player.getGameMode() !== GameMode.Creative) return;
    const slot = player.selectedSlotIndex;
    const types = [...new Set(ammoIds)].filter(id => ItemTypes.get(id)).sort();
    const form = new ActionFormData().title("Creative Ammo Box").body("Choose a caliber.");
    const label = id => id.split(":")[1].replace(/^ammo_/, "").replaceAll("_", " ").toUpperCase();
    for (const id of types) form.button(label(id));
    try {
        const result = await form.show(player);
        const id = types[result.selection];
        if (result.canceled || !id || player.selectedSlotIndex !== slot ||
            player.getGameMode() !== GameMode.Creative) return;
        const inventory = player.getComponent("minecraft:inventory")?.container;
        const held = inventory?.getItem(slot);
        if (held?.typeId !== caliberBox) return;
        held.setDynamicProperty(caliberProperty, id);
        held.setLore([label(id)]);
        inventory.setItem(slot, held);
    } catch {}
}
