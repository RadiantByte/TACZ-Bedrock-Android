from io import BytesIO
import json
from pathlib import Path, PurePosixPath
import re
import sys
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist"
VERSION = "2.0.0"
NATIVE_PACK = ROOT / "addon/tacz_rp/gunpacks/tacz_default_gun.zip"
PRESETS = {"Light": 2, "Medium": 5, "Heavy": None}

JSON_TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|//[^\r\n]*|/\*[\s\S]*?\*/')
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


def read_jsonc(data):
    return json.loads(JSON_TOKEN.sub(lambda match: "" if match[0].startswith("/") else match[0],
                                     data.decode("utf-8-sig")))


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


def add_behavior_file(archive, pack, path, excluded):
    relative = path.relative_to(pack).as_posix()
    target = f"tacz_bp/{relative}"
    if relative.startswith("items/gun_") and path.stem.removeprefix("gun_") in excluded:
        return
    if relative == "scripts/recipes.js":
        source = path.read_text(encoding="utf-8")
        prefix = "export const TACZ_RECIPES = "
        data = json.loads(source.split(prefix, 1)[1].strip().removesuffix(";"))
        data["gun"] = [recipe for recipe in data["gun"] if recipe["id"].removeprefix("tacz:") not in excluded]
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


def add_shot_sounds(archive, gunpack, sound_file):
    definitions = json.loads(sound_file.read_bytes())
    target = definitions["sound_definitions"]
    with ZipFile(BytesIO(gunpack)) as source:
        names = set(source.namelist())
        indexes = sorted(name for name in names if name.startswith("data/tacz/index/guns/") and name.endswith(".json"))
        for index in indexes:
            gun = PurePosixPath(index).stem
            display_id = read_jsonc(source.read(index)).get("display", "").removeprefix("tacz:")
            display = f"assets/tacz/display/guns/{display_id}.json"
            if display not in names:
                continue
            sounds = read_jsonc(source.read(display)).get("sounds", {})
            for key, fallback in (("shoot", "shoot_3p"), ("silence", "silence_3p")):
                reference = sounds.get(fallback) or sounds.get(key)
                if not isinstance(reference, str) or not reference.startswith("tacz:"):
                    continue
                path = f"assets/tacz/tacz_sounds/{reference[5:]}.ogg"
                if path not in names:
                    continue
                sound_path = f"sounds/tacz/guns/{gun}_{key}"
                archive.writestr(f"tacz_rp/{sound_path}.ogg", source.read(path), compress_type=ZIP_STORED)
                target[f"tacz.{key}.{gun}"] = {"category": "player", "sounds": [{"name": sound_path, "stream": False}]}
    archive.writestr("tacz_rp/sounds/sound_definitions.json", json_text(definitions))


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


def package_addon(name, per_group):
    destination = DIST / f"TaCZ-Bedrock-Android-{VERSION}-{name}.mcaddon"
    gunpack, excluded = selected_gunpack(per_group)
    with ZipFile(destination, "w", compression=ZIP_DEFLATED) as archive:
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
                if folder == "tacz_rp" and path.relative_to(pack).as_posix() == "sounds/sound_definitions.json":
                    add_shot_sounds(archive, gunpack, path)
                elif path == NATIVE_PACK:
                    archive.writestr(f"{folder}/gunpacks/{path.name}", gunpack, compress_type=ZIP_STORED)
                elif folder == "tacz_bp" and excluded:
                    add_behavior_file(archive, pack, path, excluded)
                else:
                    archive.write(path, f"{folder}/{path.relative_to(pack).as_posix()}")


def main():
    DIST.mkdir(exist_ok=True)
    package_mod(Path(sys.argv[1]))
    for name, count in PRESETS.items():
        package_addon(name, count)


if __name__ == "__main__":
    main()
