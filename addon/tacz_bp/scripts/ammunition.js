import { PACK_AMMO } from "./pack_profiles.js";
import { TACZ_RECIPES } from "./recipes.js";

const ammunition = new Map(TACZ_RECIPES.ammo.map(recipe => [recipe.id, recipe]));
const legacyWorkbench = "tacz:ammo_workbench";

export const ammoDetails = (id) => ammunition.get(id) ?? PACK_AMMO[id];
export const isAmmunition = (id) => ammunition.has(id) || Object.hasOwn(PACK_AMMO, id);
export const isStoredItem = (id) => isAmmunition(id) || id === legacyWorkbench;
