import re
import sys
from pathlib import Path


def raw_lit(text: str) -> str:
    return f'R"tacz_asset({text})tacz_asset"'


def main() -> int:
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} <tacz_src_root> <out_header>", file=sys.stderr)
        return 2
    src_root = Path(sys.argv[1])
    out_path = Path(sys.argv[2])
    res = src_root / "resources" / "tacz"
    if not res.is_dir():
        print(f"error: missing {res}", file=sys.stderr)
        return 1

    parts = [
        "#pragma once\n",
        "#include <cstddef>\n",
        "namespace tacz::pack::builtin {\n",
    ]

    for name in ("rifle_default", "pistol_default", "default_state_machine"):
        ext = ".lua" if name == "default_state_machine" else ".animation.json"
        txt = (res / f"{name}{ext}").read_text(encoding="utf-8")
        parts.append(f"inline constexpr char {name}[] = {raw_lit(txt)};\n")

    lang_files = sorted((res / "lang").glob("*.json"))
    for f in lang_files:
        ident = re.sub(r"[^A-Za-z0-9_]", "_", f.stem)
        txt = f.read_text(encoding="utf-8")
        parts.append(f"inline constexpr char lang_{ident}[] = {raw_lit(txt)};\n")
    parts.append(
        "struct LangAsset { char const* code; char const* path; char const* text; };\n"
        "inline constexpr LangAsset langs[] = {\n"
    )
    for f in lang_files:
        code = f.stem
        ident = re.sub(r"[^A-Za-z0-9_]", "_", code)
        parts.append(f'{{"{code}","assets/tacz/lang/{code}.json",lang_{ident}}},\n')
    parts.append("};\n")

    recipe_root = res / "data" / "recipes"
    recipe_files = sorted(recipe_root.rglob("*.json"))
    for i, f in enumerate(recipe_files, 1):
        txt = f.read_text(encoding="utf-8")
        parts.append(f"inline constexpr char recipe_{i}[] = {raw_lit(txt)};\n")
    parts.append(
        "struct RecipeAsset { char const* ns; char const* idPath; char const* path; char const* text; };\n"
        "inline constexpr RecipeAsset recipes[] = {\n"
    )
    for i, f in enumerate(recipe_files, 1):
        rel = f.relative_to(recipe_root).as_posix()
        rel = rel[:-5] if rel.endswith(".json") else rel
        parts.append(f'{{"tacz","{rel}","data/tacz/recipes/{rel}.json",recipe_{i}}},\n')
    parts.append("};\n")

    images = sorted((res / "textures").rglob("*.png"))
    for i, f in enumerate(images, 1):
        data = f.read_bytes()
        nums = ",".join(str(b) for b in data)
        parts.append(f"inline constexpr unsigned char image_{i}[] = {{{nums}}};\n")
    parts.append(
        "struct Image { char const* path; unsigned char const* data; std::size_t size; };\n"
        "inline constexpr Image images[] = {\n"
    )
    for i, f in enumerate(images, 1):
        rel = f.relative_to(res).as_posix()
        parts.append(f'{{"assets/tacz/{rel}",image_{i},sizeof(image_{i})}},\n')
    parts.append("};\n")

    models = sorted((res / "models").rglob("*.json"))
    for i, f in enumerate(models, 1):
        txt = f.read_text(encoding="utf-8")
        parts.append(f"inline constexpr char model_{i}[] = {raw_lit(txt)};\n")
    parts.append(
        "struct TextAsset { char const* path; char const* text; };\n"
        "inline constexpr TextAsset models[] = {\n"
    )
    for i, f in enumerate(models, 1):
        rel = f.relative_to(res).as_posix()
        parts.append(f'{{"assets/tacz/{rel}",model_{i}}},\n')
    parts.append("};\n")

    btn_dir = Path(__file__).resolve().parents[1] / "assets" / "buttons"
    btn_files = sorted(btn_dir.glob("*.png")) if btn_dir.is_dir() else []
    for i, f in enumerate(btn_files, 1):
        data = f.read_bytes()
        nums = ",".join(str(b) for b in data)
        parts.append(f"inline constexpr unsigned char btn_icon_{i}[] = {{{nums}}};\n")
    parts.append("inline constexpr Image buttonIcons[] = {\n")
    for i, f in enumerate(btn_files, 1):
        parts.append(f'{{"{f.stem}",btn_icon_{i},sizeof(btn_icon_{i})}},\n')
    parts.append("};\n")

    ing_dir = Path(__file__).resolve().parents[1] / "assets" / "ingredients"
    ing_files = sorted(ing_dir.glob("*.png")) if ing_dir.is_dir() else []
    for i, f in enumerate(ing_files, 1):
        data = f.read_bytes()
        nums = ",".join(str(b) for b in data)
        parts.append(f"inline constexpr unsigned char ing_icon_{i}[] = {{{nums}}};\n")
    parts.append("inline constexpr Image ingredientIcons[] = {\n")
    for i, f in enumerate(ing_files, 1):
        parts.append(f'{{"{f.stem}",ing_icon_{i},sizeof(ing_icon_{i})}},\n')
    parts.append("};\n")

    font_path = Path(__file__).resolve().parents[1] / "assets" / "fonts" / "Monocraft.ttf"
    if font_path.is_file():
        fdata = font_path.read_bytes()
        rows = [",".join(str(b) for b in fdata[i:i + 32]) for i in range(0, len(fdata), 32)]
        parts.append("inline constexpr unsigned char mojanglesFontData[] = {\n")
        parts.append(",\n".join(rows))
        parts.append("\n};\n")
        parts.append(f"inline constexpr std::size_t mojanglesFontSize = {len(fdata)}u;\n")
    else:
        parts.append("inline constexpr unsigned char mojanglesFontData[] = {0};\n")
        parts.append("inline constexpr std::size_t mojanglesFontSize = 0u;\n")
    parts.append("}\n")

    content = "".join(parts)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    if out_path.is_file() and out_path.read_text(encoding="utf-8") == content:
        return 0
    out_path.write_text(content, encoding="utf-8")
    print(
        f"Generated {out_path} ({len(content):,} B): "
        f"{len(lang_files)} langs, {len(recipe_files)} recipes, "
        f"{len(images)} images, {len(models)} models"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
