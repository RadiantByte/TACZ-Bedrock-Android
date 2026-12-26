import argparse
from io import BytesIO
import json
from pathlib import Path, PurePosixPath
import re
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

from gunpacks import PackCatalog, read_jsonc, read_pack

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist"
VERSION = "2.1.0"
NATIVE_PACK = ROOT / "addon/tacz_rp/gunpacks/tacz_default_gun.zip"
PRESETS = {"Light": 2, "Medium": 5, "Heavy": None}

SOUND_REF = re.compile(rb"""(?:tacz:|["'])([a-z0-9_.-]+)/[a-z0-9_./-]+""", re.IGNORECASE)

GUN_DEFINITIONS = (
    "data/tacz/index/guns/",
    "data/tacz/data/guns/",
    "data/tacz/recipes/gun/",
    "data/tacz/tacz_tags/attachments/allow_attachments/",
    "assets/tacz/display/guns/",
)


def json_text(data):
    return json.dumps(data, indent=2) + "\n"


def guns_for_variant(archive, per_group):
    categories = {}
    for path in archive.namelist():
        if not path.startswith(GUN_DEFINITIONS[0]) or not path.endswith(".json"):
            continue
        definition = read_jsonc(archive.read(path))
        gun = PurePosixPath(path).stem
        categories.setdefault(definition["type"], []).append((definition.get("sort", 1000), gun))
    available = {gun for entries in categories.values() for _, gun in entries}
    if per_group is None:
        return available, set()
    keep = {gun for entries in categories.values() for _, gun in sorted(entries)[:per_group]}
    return keep, available - keep


def selected_gunpack(per_group):
    if per_group is None:
        return NATIVE_PACK.read_bytes(), set()
    with ZipFile(NATIVE_PACK) as original:
        keep, excluded = guns_for_variant(original, per_group)
        names = [name for name in original.namelist() if not name.endswith("/")]
        removed_resources = set()
        kept_resources = set()
        drop = set()
        for path in names:
            if not path.startswith(GUN_DEFINITIONS[0]):
                continue
            content = read_jsonc(original.read(path))
            target = removed_resources if PurePosixPath(path).stem in excluded else kept_resources
            for key in ("data", "display"):
                ref = content.get(key, "").removeprefix("tacz:")
                if ref:
                    target.add(ref)
        removed_resources -= kept_resources
        for path in names:
            name = PurePosixPath(path).stem
            if path.startswith(GUN_DEFINITIONS) and name in excluded | removed_resources:
                drop.add(path)

        animation_use = {True: set(), False: set()}
        for path in names:
            if not path.startswith("assets/tacz/display/") or not path.endswith(".json"):
                continue
            animation = read_jsonc(original.read(path)).get("animation")
            if isinstance(animation, str) and animation.startswith("tacz:"):
                animation_use[path in drop].add(animation[5:])
        for animation in animation_use[True] - animation_use[False]:
            path = f"assets/tacz/animations/{animation}.animation.json"
            if path in names:
                drop.add(path)

        references = set()
        for path in names:
            if path not in drop and path.endswith((".json", ".lua")):
                references.update(ref.decode() for ref in SOUND_REF.findall(original.read(path)))
        sound_dirs = excluded - references - keep
        for path in names:
            for gun in sound_dirs:
                if path.startswith(f"assets/tacz/tacz_sounds/{gun}/"):
                    drop.add(path)
                    break

        output = BytesIO()
        with ZipFile(output, "w", compression=ZIP_DEFLATED) as archive:
            for path in names:
                if path not in drop:
                    archive.writestr(path, original.read(path))
        return output.getvalue(), excluded


def add_behavior_file(archive, pack, path, excluded, imported):
    relative = path.relative_to(pack).as_posix()
    target = f"tacz_bp/{relative}"
    if relative.startswith("items/gun_") and path.stem.removeprefix("gun_") in excluded:
        return
    if relative.startswith("items/gun_") and path.suffix == ".json":
        definition = json.loads(path.read_bytes())
        definition["minecraft:item"]["components"]["minecraft:allow_off_hand"] = True
        archive.writestr(target, json_text(definition))
        return
    if relative == "scripts/recipes.js":
        source = path.read_text(encoding="utf-8")
        prefix = "export const TACZ_RECIPES = "
        data = json.loads(source.split(prefix, 1)[1].strip().removesuffix(";"))
        data["gun"] = [recipe for recipe in data["gun"] if recipe["id"].removeprefix("tacz:") not in excluded]
        for group, recipes in imported.items():
            by_id = {r["id"]: r for r in data[group]}
            by_id.update({r["id"]: r for r in recipes})
            data[group] = list(by_id.values())
        archive.writestr(target, prefix + json_text(data).rstrip() + ";\n")
        return
    if relative == "item_catalog/crafting_item_catalog.json":
        data = json.loads(path.read_bytes())
        for category in data["minecraft:crafting_items_catalog"]["categories"]:
            for group in category["groups"]:
                group["items"] = [
                    item for item in group["items"] if item.removeprefix("tacz:") not in excluded
                ]
                if group["items"] and group["group_identifier"]["icon"] not in group["items"]:
                    group["group_identifier"]["icon"] = group["items"][0]
            category["groups"] = [group for group in category["groups"] if group["items"]]
        archive.writestr(target, json_text(data))
        return
    archive.write(path, target)


def write_portable_models(archive, models):
    rp = ROOT / "addon/tacz_rp"
    bp = ROOT / "addon/tacz_bp"
    client_path = "entity/display_item.entity.json"
    render_path = "render_controllers/display_item.render_controllers.json"
    actor_path = "entities/display_item.json"
    ids_path = "scripts/display_items.js"
    client = json.loads((rp / client_path).read_bytes())
    render = json.loads((rp / render_path).read_bytes())
    actor = json.loads((bp / actor_path).read_bytes())
    old_ids = (bp / ids_path).read_text(encoding="utf-8")
    desc = client["minecraft:client_entity"]["description"]
    arrays = render["render_controllers"]["controller.render.tacz.display_item"]["arrays"]
    geometries = arrays["geometries"]["Array.models"]
    skins = arrays["textures"]["Array.skins"]
    new_ids = {}
    for item, (slug, geometry, texture) in sorted(models.items()):
        alias = "import_" + slug.replace(".", "_").replace("-", "_")
        new_ids[item] = len(geometries)
        desc["geometry"][alias] = geometry
        desc["textures"][alias] = texture
        geometries.append("Geometry." + alias)
        skins.append("Texture." + alias)
    render["render_controllers"]["controller.render.tacz.display_item"]["geometry"] = "Array.models[q.property('tacz:item')]"
    desc["render_controllers"] = [{"controller.render.tacz.display_item": "q.property('tacz:portable') != 2"}]
    actor["minecraft:entity"]["description"]["properties"]["tacz:item"]["range"][1] = len(geometries) - 1
    for folder, path, obj in (("tacz_rp", client_path, client), ("tacz_rp", render_path, render),
                              ("tacz_bp", actor_path, actor)):
        archive.writestr(f"{folder}/{path}", json_text(obj))
    archive.writestr(f"tacz_bp/{ids_path}", old_ids + "\nObject.assign(displayItems, " + json.dumps(new_ids) + ");\n")


def package_mod(binary):
    destination = DIST / f"TaCZ-Bedrock-Android-{VERSION}-arm64.levipack"
    with ZipFile(destination, "w", compression=ZIP_DEFLATED) as archive:
        archive.write(binary, "libtacz_bedrock.so")
        archive.write(ROOT / "manifest.json", "manifest.json")
        archive.write(ROOT / "assets/icon.png", "icon.png")
        archive.write(ROOT / "NOTICE", "NOTICE")
        archive.write(ROOT / "LICENSE", "LICENSE")
        for license_file in sorted((ROOT / "licenses").glob("*.txt")):
            archive.write(license_file, f"licenses/{license_file.name}")


def package_addon(name, per_group, extras=()):
    destination = DIST / f"TaCZ-Bedrock-Android-{VERSION}-{name}.mcaddon"
    gunpack, excluded = selected_gunpack(per_group)
    with PackCatalog(gunpack, extras) as catalog, ZipFile(destination, "w", compression=ZIP_DEFLATED) as archive:
        atlas = json.loads((ROOT / "addon/tacz_rp/textures/item_texture.json").read_bytes())
        sounds = json.loads((ROOT / "addon/tacz_rp/sounds/sound_definitions.json").read_bytes())
        portable = {}
        imported = catalog.write(archive, atlas, sounds, portable, json_text)
        for order, extra in enumerate(extras, 1):
            archive.writestr(f"tacz_rp/gunpacks/{order:03d}_{extra.name}.zip", extra.data,
                             compress_type=ZIP_STORED)
        archive.write(ROOT / "LICENSE", "tacz_bp/LICENSE")
        for folder in ("tacz_bp", "tacz_rp"):
            pack = ROOT / "addon" / folder
            data = json.loads((pack / "manifest.json").read_bytes())
            data["header"]["name"] = f"TaCZ Bedrock Android ({name})"
            archive.writestr(f"{folder}/manifest.json", json_text(data))
            archive.write(ROOT / "NOTICE", f"{folder}/NOTICE")
            for path in sorted(pack.rglob("*")):
                if not path.is_file() or path.name == "manifest.json":
                    continue
                relative = path.relative_to(pack).as_posix()
                if (folder, relative) in {("tacz_rp", "textures/item_texture.json"),
                                           ("tacz_rp", "sounds/sound_definitions.json"),
                                           ("tacz_bp", "scripts/pack_profiles.js")}:
                    continue
                if (folder, relative) in {
                    ("tacz_rp", "entity/display_item.entity.json"),
                    ("tacz_rp", "render_controllers/display_item.render_controllers.json"),
                    ("tacz_bp", "entities/display_item.json"),
                    ("tacz_bp", "scripts/display_items.js")
                }:
                    continue
                if path == NATIVE_PACK:
                    archive.writestr(f"{folder}/gunpacks/{path.name}", gunpack, compress_type=ZIP_STORED)
                elif folder == "tacz_bp":
                    add_behavior_file(archive, pack, path, excluded, imported)
                elif relative.startswith("models/entity/tacz_gun_") and relative.endswith(".geo.json"):
                    data = json.loads(path.read_bytes())
                    name = path.name.removeprefix("tacz_gun_").removesuffix(".geo.json")
                    if "tacz:" + name in catalog.displays:
                        catalog.add_carry_models(data, "tacz:" + name)
                    archive.writestr(f"{folder}/{relative}", json.dumps(data, separators=(",", ":")))
                elif relative.startswith("attachables/gun_") and relative.endswith(".attachable.json"):
                    archive.writestr(f"{folder}/{relative}", json_text(catalog.equip(json.loads(path.read_bytes()))))
                else:
                    archive.write(path, f"{folder}/{relative}")
        write_portable_models(archive, portable)
        archive.writestr("tacz_rp/render_controllers/tacz_worn.render_controllers.json", json_text({
            "format_version": "1.10.0", "render_controllers": {"controller.render.tacz.worn": {
                "geometry": "Geometry.worn", "materials": [{"*": "Material.default"}],
                "textures": ["Texture.default"]
            }}
        }))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path, nargs="?", help="ARM64 library for the LeviPack")
    parser.add_argument("--gunpack", type=Path, action="append", default=[], help="Additional Java TaCZ ZIP or directory")
    parser.add_argument("--edition", choices=PRESETS, help="Build only this MCAddon edition")
    args = parser.parse_args()
    extras = [read_pack(path) for path in args.gunpack]
    DIST.mkdir(exist_ok=True)
    if args.binary:
        package_mod(args.binary)
    for name, count in PRESETS.items():
        if args.edition is None or args.edition == name:
            package_addon(name, count, extras)


if __name__ == "__main__":
    main()
