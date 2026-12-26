from contextlib import ExitStack
from dataclasses import dataclass
from copy import deepcopy
from io import BytesIO
import json
import math
from pathlib import Path
import re
from zipfile import ZipFile, ZIP_DEFLATED, ZIP_STORED

COMMENT = re.compile(r'"(?:[^"\\]|\\.)*"|//[^\r\n]*|/\*[\s\S]*?\*/')
TRAILING_COMMA = re.compile(r'"(?:[^"\\]|\\.)*"|,(?=\s*[}\]])')
IDENTIFIER = re.compile(r"[a-z0-9_.-]+:[a-z0-9_./-]+\Z")


def read_jsonc(data):
    text = data.decode("utf-8-sig")
    text = COMMENT.sub(lambda match: "" if match[0].startswith("/") else match[0], text)
    return json.loads(TRAILING_COMMA.sub(lambda match: "" if match[0] == "," else match[0], text))


def canonical(value, default="tacz"):
    if not isinstance(value, str) or not value:
        return None
    if ":" not in value:
        value = default + ":" + value
    if not IDENTIFIER.fullmatch(value) or any(part in ("", ".", "..") for part in value.split(":")[1].split("/")):
        raise ValueError(f"Invalid TaCZ resource ID {value!r}")
    return value


def bedrock_id(kind, resource):
    ns, path = resource.split(":", 1)
    prefix = {"guns": "", "ammo": "ammo_", "attachments": "att_"}[kind]
    if "/" in path:
        raise ValueError(f"Nested item ID {resource!r} cannot be registered as a Bedrock item")
    return f"{ns}:{prefix}{path}"


def resource_path(resource, root, subdir, extension):
    if not resource:
        return None
    ns, path = resource.split(":", 1)
    return f"{root}/{ns}/{subdir}/{path}{extension}"


@dataclass
class JavaPack:
    name: str
    data: bytes


def read_pack(path):
    path = Path(path)
    stream = BytesIO()
    with ZipFile(stream, "w", ZIP_DEFLATED) as normalized:
        if path.is_dir():
            files = sorted(f for f in path.rglob("*") if f.is_file() and not f.is_symlink())
            if not (path / "gunpack.meta.json").is_file():
                raise ValueError(f"{path} has no gunpack.meta.json at its root")
            for file in files:
                if file.is_relative_to(path / ".git"):
                    continue
                normalized.write(file, file.relative_to(path).as_posix())
        else:
            with ZipFile(path) as original:
                names = original.namelist()
                if "gunpack.meta.json" in names:
                    return JavaPack(path.stem, path.read_bytes())
                roots = [name[:-len("gunpack.meta.json")] for name in names if name.endswith("/gunpack.meta.json")]
                if len(roots) != 1:
                    raise ValueError(f"{path} must contain exactly one Java TaCZ pack")
                root = roots[0]
                for name in names:
                    if name.startswith(root) and not name.endswith("/"):
                        normalized.writestr(name[len(root):], original.read(name))
    return JavaPack(path.stem, stream.getvalue())


def ignition(value):
    def enabled(key):
        return value is True or (isinstance(value, dict) and value.get(key) is True)
    return {"igniteBlock": enabled("block"), "igniteEntity": enabled("entity")}


def hand_scale(display):
    return display.get("transform", {}).get("scale", {}).get("thirdperson", [0.6] * 3)


_IDENTITY = ((1, 0, 0), (0, 1, 0), (0, 0, 1))


def _apply(matrix, point):
    x, y, z = point
    return tuple(a*x + b*y + c*z for a, b, c in matrix)


def _compose(a, b):
    return tuple(zip(*(_apply(a, column) for column in zip(*b))))


def _add(a, b):
    return tuple(x + y for x, y in zip(a, b))


def _sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def _rotation(x, y, z):
    sx, sy, sz = map(math.sin, map(math.radians, (x, y, z)))
    cx, cy, cz = map(math.cos, map(math.radians, (x, y, z)))
    return ((cz*cy, cz*sy*sx - sz*cx, cz*sy*cx + sz*sx),
            (sz*cy, sz*sy*sx + cz*cx, sz*sy*cx - cz*sx),
            (-sy, cy*sx, cy*cx))


def _local(part):
    x, y, z = part.get("rotation", (0, 0, 0))
    return _rotation(-x, y, -z)


def _angles(m):
    cy = math.hypot(m[0][0], m[1][0])
    y = math.atan2(-m[2][0], cy)
    if cy < 1e-7:
        x, z = 0, math.atan2(-m[0][1], m[1][1])
    else:
        x = math.atan2(m[2][1], m[2][2])
        z = math.atan2(m[1][0], m[0][0])
    return [round(math.degrees(v), 5) for v in (-x, y, -z)]


def _parts(source):
    bones = {b["name"]: b for b in source["bones"]}
    cache = {"tacz_gun_root": (_IDENTITY, (0, -24, 0))}

    def pose(name):
        if name not in cache:
            bone = bones[name]
            parent, shift = pose(bone["parent"])
            pivot = bone.get("pivot", (0, 0, 0))
            matrix = _compose(parent, _local(bone))
            cache[name] = matrix, _add(shift, _sub(_apply(parent, pivot), _apply(matrix, pivot)))
        return cache[name]

    for name, bone in bones.items():
        for cube in bone.get("cubes", []):
            matrix, shift = pose(name)
            center = _add(cube["origin"], [s / 2 for s in cube["size"]])
            pivot = cube.get("pivot", center)
            local = _local(cube)
            center = _add(pivot, _apply(local, _sub(center, pivot)))
            yield cube, _add(_apply(matrix, center), shift), _compose(matrix, local)


def _fit_held_mesh(source, parts, pistol):
    if not parts:
        return
    near, far = math.inf, -math.inf
    grip_depth = weight = 0.0
    for cube, (x, y, z), axes in parts:
        half = [s * 0.5 for s in cube["size"]]
        dx, dy, dz = (sum(abs(a)*h for a, h in zip(row, half)) for row in axes)
        near = min(near, z - dz)
        far = max(far, z + dz)
        if abs(x) > dx + 0.17 or not -0.4 <= z <= 4 or dz > 3:
            continue
        overlap = min(-0.9, y + dy) - max(-3.0, y - dy)
        if overlap > 0:
            volume = min(1, 2*dx) * min(2, 2*dz) * overlap
            grip_depth += z * volume
            weight += volume
    depth = grip_depth / weight if weight else 1.35
    scale = 1.0
    if pistol and far > near and not any(isinstance(c.get("uv"), list) for c, _, _ in parts):
        scale = min(1.5, max(1.0, 8.85 / (far - near)))
    lift = 2.15 if pistol else 1.9
    forward = min(2.45, max(0.85, depth)) * scale
    for bone in source["bones"]:
        if bone["name"] in ("tacz_gun_root", "tacz_hand"):
            continue
        for part in [bone, *bone.get("cubes", [])]:
            for key in ("origin", "pivot"):
                if key in part:
                    x, y, z = part[key]
                    part[key] = [round(x*scale, 5), round(24 + lift + (y-24)*scale, 5),
                                 round(z*scale - forward, 5)]
            if scale != 1.0 and "size" in part:
                part["size"] = [round(s*scale, 5) for s in part["size"]]
                if "inflate" in part:
                    part["inflate"] *= scale


def _carry_parts(parts, display, anchors, show):
    _, y, z = show.get("pos", (3, 20, 3.5))
    rx, ry, rz = show.get("rotate", (0, 0, 60))
    hip = z < 0 and y <= 16
    fixed = display.get("transform", {}).get("scale", {}).get("fixed", [1.2]*3)
    layer = show.get("scale", [0.5]*3)
    scale = fixed[0] * layer[0] / max(0.001, hand_scale(display)[0])
    grip = anchors.get("thirdperson_hand", (0, 0, 0))
    offset = [d*s for d, s in zip(_sub(anchors.get("fixed", grip), grip), hand_scale(display))]
    if hip:
        rz = abs(rz)
    rotation = _compose(_rotation(rx, ry, rz), _rotation(0, 90, 0))
    placed = []
    lo, hi = [math.inf]*3, [-math.inf]*3
    for cube, center, axes in parts:
        point = _apply(rotation, _sub(center, offset))
        orient = _compose(rotation, axes)
        half = [s/2 + cube.get("inflate", 0) for s in cube["size"]]
        radii = [sum(abs(a)*h for a, h in zip(row, half)) for row in orient]
        for i, radius in enumerate(radii):
            lo[i], hi[i] = min(lo[i], point[i]-radius), max(hi[i], point[i]+radius)
        placed.append((cube, point, orient, radii))
    if not placed:
        return []
    if hip:
        y = 12.4 - (lo[1]+hi[1])*scale/2
        z = -(lo[2]+hi[2])*scale/2
        inner = -hi[0]*scale
        contact = min(((-p[0]-r[0])*scale for _, p, _, r in placed
                       if abs(z + p[2]*scale) < 2 + r[2]*scale
                       and abs(y + p[1]*scale - 13) < 3 + r[1]*scale), default=inner)
        x = min(contact, inner + 0.2) - 3.9
    else:
        scale = min(scale, 21.5 / max(0.001, hi[1]-lo[1]))
        x = -1.15 - (lo[0]+hi[0])*scale/2
        y = 18.0 - (lo[1]+hi[1])*scale/2
        z = max(z, 2.65-lo[2]*scale)
        for _, point, _, radius in placed:
            if (y + (point[1]+radius[1])*scale > 24 and
                    abs(x + point[0]*scale) < 4 + radius[0]*scale):
                z = max(z, 4.05 - (point[2]-radius[2])*scale)
    return [(cube, _add((x, y, z), [v*scale for v in point]), _angles(orient), scale)
            for cube, point, orient, _ in placed]


def _worn_mesh(source, parts):
    desc = dict(source["description"])
    desc["identifier"] += ".body"
    desc["visible_bounds_offset"] = [0, 1, 0]
    bone = {"name": "tacz_worn", "pivot": [0, 24, 0], "binding": "'body'", "cubes": []}
    for original, center, angles, scale in parts:
        cube = dict(original)
        cube["origin"] = [round(p - s*scale/2, 5) for p, s in zip(center, original["size"])]
        cube["size"] = [round(s*scale, 5) for s in original["size"]]
        cube["pivot"] = [round(p, 5) for p in center]
        cube["rotation"] = angles
        if "inflate" in cube:
            cube["inflate"] *= scale
        bone["cubes"].append(cube)
    return {"description": desc, "bones": [bone]}


def fit_hand(source, display):
    grip = next((bone.get("pivot") for bone in source["bones"] if bone["name"] == "thirdperson_hand"), None)
    scale = hand_scale(display)
    for bone in source["bones"]:
        for part in [bone, *bone.get("cubes", [])]:
            for key in ("pivot", "origin"):
                if key in part:
                    part[key] = [round((value - center) * factor + shift, 4) for value, center, factor, shift in
                                 zip(part[key], grip or [0, 0, 0], scale, [0, 24, 0])]
            if "size" in part:
                part["size"] = [round(a * b, 4) for a, b in zip(part["size"], scale)]
            if "inflate" in part:
                part["inflate"] *= scale[0]


def gun_profile(resource, data, sound_ids, namespace):
    b = data.get("bullet", {})
    extra = b.get("extra_damage", {})
    explosion = b.get("explosion", {})
    inaccuracy = data.get("inaccuracy", {})
    damage = b.get("damage", 6)
    melee = data.get("melee", {}) or {}
    profile = {
        "rpm": data.get("rpm", 300), "ammo": canonical(data.get("ammo"), namespace),
        "infinite": data.get("reload", {}).get("infinite", False),
        "inventoryFeed": data.get("reload", {}).get("type") == "inventory",
        "capacity": data.get("ammo_amount", 30),
        "extendedCapacity": data.get("extended_mag_ammo_amount", []),
        "chamber": data.get("bolt") in ("closed_bolt", "manual_action"),
        "damage": damage, "speed": b.get("speed", 200), "gravity": b.get("gravity", .15),
        "friction": b.get("friction", .02), "life": b.get("life", .8),
        "pierce": b.get("pierce", 1), "pellets": b.get("bullet_amount", 1),
        "knockback": b.get("knockback", 0), "headshot": extra.get("head_shot_multiplier", 1.5),
        "armor": extra.get("armor_ignore", 0),
        "falloff": [[point["distance"], point["damage"]] for point in extra.get("damage_adjust", [])
                    if "distance" in point and "damage" in point],
        "hip": inaccuracy.get("stand", 2.0), "ads": inaccuracy.get("aim", .25),
        "radius": explosion.get("radius", 0) if explosion.get("explode") else 0,
        "breaks": explosion.get("explode", False) and resource != "tacz:m320", "fuse": explosion.get("delay", 0),
        **ignition(b.get("ignite")),
        "melee": {"damage": melee.get("damage", 5.5), "range": melee.get("distance", 2.8),
                  "knockback": melee.get("knockback", .65), "cooldown": 12},
        "fireModes": data.get("fire_mode", ["semi"]),
        **sound_ids
    }
    burst = data.get("burst_data", {})
    if "burst" in profile["fireModes"]:
        profile["burst"] = {"count": max(1, burst.get("count", 1)), "bpm": burst.get("bpm", 0),
                            "minInterval": burst.get("min_interval", 0)}
    mapping = {"damage": "damage", "rpm": "rpm", "speed": "speed", "knockback": "knockback",
               "armor_ignore": "armor", "head_shot_multiplier": "headshot",
               "aim_inaccuracy": "ads", "other_inaccuracy": "hip"}
    profile["modes"] = {mode: {mapping[k]: val for k, val in mods.items() if k in mapping}
                        for mode, mods in data.get("fire_mode_adjust", {}).items()}
    if resource == "tacz:hk_mk23" and profile["rpm"] == 50 and profile.get("burst", {}).get("count") == 1:
        profile["rpm"] = 300
        profile["burst"] = {"count": 3, "bpm": 900, "minInterval": .20}
        profile["modes"]["burst"].pop("rpm", None)
    return profile


class PackCatalog:
    def __init__(self, builtin, extras):
        self.stack = ExitStack()
        self.files = {}
        self.indexes = {}
        self.recipes = {}
        self.localized = {}
        self.builtin_items = set()
        try:
            self._read(JavaPack("tacz_default_gun", builtin), built_in=True)
            for extra in extras:
                self._read(extra, built_in=False)
        except BaseException:
            self.stack.close()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.stack.close()

    def _read(self, pack, built_in):
        archive = self.stack.enter_context(ZipFile(BytesIO(pack.data)))
        meta = read_jsonc(archive.read("gunpack.meta.json"))
        if not isinstance(meta, dict):
            raise ValueError(f"Invalid metadata in {pack.name}")
        for name in archive.namelist():
            if name.endswith("/"):
                continue
            self.files[name] = archive
            index = re.fullmatch(r"data/([^/]+)/index/(guns|attachments|ammo)/(.+)\.json", name)
            recipe = re.fullmatch(r"data/([^/]+)/recipes/(?:gun|attachments|ammo)/(.+)\.json", name)
            if index:
                ns, kind, path = index.groups()
                rid = canonical(f"{ns}:{path}")
                item = bedrock_id(kind, rid)
                self.indexes[item] = kind, rid, name
                if built_in:
                    self.builtin_items.add(item)
            elif recipe and not built_in:
                self.recipes[name] = recipe[1]
            if re.fullmatch(r"assets/[^/]+/lang/en_us\.json", name, flags=re.IGNORECASE):
                self.localized.update(read_jsonc(archive.read(name)))

    def bytes(self, path):
        return self.files[path].read(path) if path in self.files else None

    def json(self, path):
        data = self.bytes(path)
        return read_jsonc(data) if data is not None else {}

    def write(self, out, item_atlas, sounds, portable, json_text):
        profiles, attachments, ammo, meta = {}, {}, {}, {}
        self.displays = {}
        self.anchors = {}
        self.pistols = set()
        written_assets = set()

        def asset(resource, kind, extension, dest):
            path = resource_path(resource, "assets", kind, extension)
            content = self.bytes(path)
            if content is not None:
                output = f"tacz_rp/{dest}{extension}"
                if output not in written_assets:
                    out.writestr(output, content, compress_type=ZIP_STORED)
                    written_assets.add(output)
                return dest
            return None

        for item, (kind, rid, index_path) in sorted(self.indexes.items()):
            ns, path = rid.split(":", 1)
            index = self.json(index_path)
            data = self.json(resource_path(canonical(index.get("data"), ns), "data", "data/" + kind, ".json"))
            display = self.json(resource_path(canonical(index.get("display"), ns), "assets", "display/" + kind, ".json"))
            label_key = index.get("name", path)
            label = self.localized.get(label_key, path.replace("_", " ").title() if "." in label_key else label_key)
            category = index.get("type", "misc")
            slug = f"{ns}_{item.split(':')[1]}"
            icon_name = "tacz_import_" + slug.replace(".", "_").replace("-", "_")
            icon_path = asset(canonical(display.get("slot"), ns), "textures", ".png", f"textures/tacz_pack/import/{slug}")
            meta[item] = (label, category, icon_path)
            if kind == "guns":
                sound_ids = {}
                for action in ("shoot", "silence"):
                    aliases = display.get("sounds", {})
                    source = canonical(aliases.get(action + "_3p") or aliases.get(action), ns)
                    stem = asset(source, "tacz_sounds", ".ogg", f"sounds/tacz/guns/{slug}_{action}")
                    if stem:
                        sound_id = f"tacz.{action}.{ns}.{path}"
                        sounds["sound_definitions"][sound_id] = {"category": "player", "sounds": [{"name": stem, "stream": False}]}
                        sound_ids["shotSound" if action == "shoot" else "silenceSound"] = sound_id
                if not data:
                    raise ValueError(f"{rid} has no gun data configuration")
                profiles[item] = gun_profile(rid, data, sound_ids, ns)
                if category == "pistol":
                    self.pistols.add(item)
                self.displays[item] = display
                self.anchors[item] = self.carry_anchors(display, ns)
                profiles[item]["pose"] = display.get("third_person_animation", "default")
                builtin_muzzle = data.get("builtin_attachments", {}).get("muzzle")
                profiles[item]["builtinMuzzle"] = canonical(builtin_muzzle, ns) if isinstance(builtin_muzzle, str) else None
            elif kind == "attachments":
                stats = {key: data[key] for key in ("rpm", "damage", "ammo_speed", "pierce", "head_shot",
                         "armor_ignore", "knockback", "inaccuracy", "aim_inaccuracy") if key in data}
                attachments[item] = {"silenced": bool(data.get("silence", {}).get("use_silence_sound")),
                                     "magLevel": data.get("extended_mag_level", 0),
                                     "slot": category, "stats": stats, **ignition(data.get("ignite"))}
            elif kind == "ammo":
                ammo[item] = {"name": label, "icon": icon_path}
            if item in self.builtin_items:
                continue

            if icon_path:
                item_atlas["texture_data"][icon_name] = {"textures": icon_path}
            else:
                icon_name = "tacz_ammo_box"
            tags = [f"tacz:gun", f"tacz:gun_{category}"] if kind == "guns" else [
                f"tacz:att_{category}" if kind == "attachments" else "tacz:ammo"]
            components = {"minecraft:max_stack_size": min(64, max(1, index.get("stack_size", 64))) if kind == "ammo" else 1,
                          "minecraft:display_name": {"value": label}, "minecraft:icon": icon_name,
                          "minecraft:allow_off_hand": kind == "guns", "minecraft:tags": {"tags": tags}}
            if kind == "guns":
                components.update({"minecraft:hand_equipped": True, "minecraft:can_destroy_in_creative": False})
                self._write_attachable(out, display, item, slug, ns, asset, portable, json_text)
            out.writestr(f"tacz_bp/items/import_{slug}.json", json_text({
                "format_version": "1.26.70", "minecraft:item": {"description": {
                    "identifier": item, "menu_category": {"category": "equipment" if kind != "ammo" else "items"}
                }, "components": components}}))

        for item, profile in profiles.items():
            muzzle = profile.pop("builtinMuzzle", None)
            if muzzle:
                profile["silenced"] = bool(attachments.get(bedrock_id("attachments", muzzle), {}).get("silenced"))

        for file, obj in (("item_texture.json", item_atlas), ("sound_definitions.json", sounds)):
            sub = "textures" if file == "item_texture.json" else "sounds"
            out.writestr(f"tacz_rp/{sub}/{file}", json_text(obj))
        out.writestr("tacz_bp/scripts/pack_profiles.js", "\n".join(
            "export const " + name + " = Object.assign(Object.create(null), " +
            json.dumps(data, separators=(",", ":")) + ");"
            for name, data in (("PACK_GUNS", profiles), ("PACK_ATTACHMENTS", attachments), ("PACK_AMMO", ammo))) + "\n")
        return self.imported_recipes(meta)

    def imported_recipes(self, items):
        groups = {"gun": [], "ammo": [], "attachment": []}
        seen = set()
        for path, ns in self.recipes.items():
            recipe = self.json(path)
            result = recipe.get("result", {})
            kind = result.get("type", "").rstrip("s")
            result_id = result.get("id")
            if kind not in groups or not result_id:
                continue
            item = bedrock_id({"gun": "guns", "ammo": "ammo", "attachment": "attachments"}[kind],
                              canonical(result_id, ns))
            if item not in items or item in seen:
                continue
            materials = []
            for entry in recipe.get("materials", []):
                part = entry.get("item", {})
                if "item" in part:
                    materials.append({"i": part["item"], "c": entry.get("count", 1)})
                elif "tag" in part:
                    materials.append({"t": part["tag"], "c": entry.get("count", 1)})
                else:
                    break
            else:
                if materials:
                    name, cat, icon = items[item]
                    groups[kind].append({"id": item, "cat": cat, "cnt": result.get("count", 1),
                                         "icon": icon, "name": name, "m": materials})
                    seen.add(item)
        return groups

    def carry_anchors(self, display, namespace):
        for entry in (display.get("lod", {}), display):
            model = canonical(entry.get("model"), namespace)
            if not model:
                continue
            geo = self.json(resource_path(model, "assets", "geo_models", ".json"))
            if not geo:
                geo = self.json(resource_path(model, "assets", "models", ".geo.json"))
            for mesh in geo.get("minecraft:geometry", []):
                anchors = {b["name"]: b["pivot"] for b in mesh.get("bones", [])
                           if b.get("name") in ("thirdperson_hand", "fixed") and "pivot" in b}
                if len(anchors) == 2:
                    return anchors
        return {}

    def add_carry_models(self, geometry, item):
        source = geometry["minecraft:geometry"][0]
        display = self.displays.get(item, {})
        anchors = self.anchors.get(item, {})
        parts = list(_parts(source))
        primary = display.get("offhand_show") or {}
        worn = _carry_parts(parts, display, anchors, primary)
        geometry["minecraft:geometry"].append(_worn_mesh(source, worn))
        if display.get("third_person_animation") != "minigun":
            _fit_held_mesh(source, parts, item in self.pistols)

    def equip(self, attachable):
        desc = attachable["minecraft:attachable"]["description"]
        if desc["identifier"] not in self.displays:
            return attachable
        desc["geometry"]["worn"] = desc["geometry"]["default"] + ".body"
        desc["animations"] = {"hide": "animation.tacz.gun_hide_1p", "hand": "animation.tacz.gun_show_3p"}
        desc["scripts"]["animate"] = [{"hide": "c.is_first_person"},
                                      {"hand": "!c.is_first_person && c.item_slot != 'off_hand'"}]
        desc["render_controllers"] = [
            {"controller.render.item_default": "c.item_slot != 'off_hand'"},
            {"controller.render.tacz.worn": "!c.is_first_person && c.item_slot == 'off_hand'"}
        ]
        return attachable

    def _write_attachable(self, out, display, item, slug, ns, asset, portable, json_text):
        lod = display.get("lod", {})
        model = canonical(lod.get("model") or display.get("model"), ns)
        texture = canonical(lod.get("texture") or display.get("texture"), ns)
        geometry = self.json(resource_path(model, "assets", "geo_models", ".json"))
        if not geometry:
            geometry = self.json(resource_path(model, "assets", "models", ".geo.json"))
        texture_path = asset(texture, "textures", ".png", f"textures/tacz_pack/import/{slug}_lod")
        if not geometry.get("minecraft:geometry") or not texture_path:
            return
        source = geometry["minecraft:geometry"][0]
        geom_name = f"geometry.tacz.import.{slug}"
        source["description"].update(identifier=geom_name, visible_bounds_width=4, visible_bounds_height=3,
                                     visible_bounds_offset=[0, 1.5, 0])
        fit_hand(source, display)
        root = {"name": "tacz_gun_root", "pivot": [0, 0, 0]}
        for bone in source["bones"]:
            bone.pop("binding", None)
            if not bone.get("parent"):
                bone["parent"] = root["name"]
        source["bones"].insert(0, root)
        world = deepcopy(source)
        world["description"].update(identifier=geom_name + ".world", visible_bounds_offset=[0, 0, 0])
        world["bones"][0]["parent"] = "mount"
        world["bones"][:0] = [{"name": "world_facing", "pivot": [0, 0, 0]},
                              {"name": "turn", "pivot": [0, 0, 0], "parent": "world_facing"},
                              {"name": "mount", "pivot": [0, 0, 0], "parent": "turn", "rotation": [0, 90, 0]}]
        for bone in world["bones"][4:]:
            for part in [bone, *bone.get("cubes", [])]:
                for key in ("pivot", "origin"):
                    if key in part:
                        part[key][1] -= 24
        root.update({"parent": "tacz_hand", "rotation": [90, 0, 0], "pivot": [0, 24, 0]})
        source["bones"].insert(0, {"name": "tacz_hand", "pivot": [0, 24, 0]})
        source["bones"][0]["binding"] = "q.item_slot_to_bone_name(c.item_slot)"
        geometry["minecraft:geometry"].append(world)
        self.add_carry_models(geometry, item)
        portable[item] = (slug, geom_name + ".world", texture_path)
        out.writestr(f"tacz_rp/models/entity/import_{slug}.geo.json", json_text(geometry))
        out.writestr(f"tacz_rp/attachables/import_{slug}.attachable.json", json_text(self.equip({
            "format_version": "1.10.0", "minecraft:attachable": {"description": {"identifier": item,
                "materials": {"default": "entity_alphatest"}, "textures": {"default": texture_path},
                "geometry": {"default": geom_name}, "render_controllers": ["controller.render.item_default"],
                "scripts": {}
            }}})))
