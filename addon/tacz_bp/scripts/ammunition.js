import { TACZ_RECIPES } from "./recipes.js";

const ammunition = new Map(TACZ_RECIPES.ammo.map(recipe => [recipe.id, recipe]));
const legacyWorkbench = "tacz:ammo_workbench";

export const ammoDetails = (id) => ammunition.get(id);
export const isAmmunition = (id) => ammunition.has(id);
export const isStoredItem = (id) => isAmmunition(id) || id === legacyWorkbench;
