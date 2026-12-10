#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    printf 'Uso: %s <diretório de preparação>\n' "$0" >&2
    exit 2
fi

repo=$(CDPATH='' cd -- "$(dirname -- "$0")/../../.." && pwd)
target=$1
mkdir -p "$target/truenas" "$target/admin-assets/sprites"
for f in .dockerignore economy.py catalog.json admin.py admin_avatar.py admin.css admin_shop.js admin_i18n.py; do
    rm -f "$target/$f"
    cp "$repo/services/loft/$f" "$target/$f"
done
for f in Dockerfile.admin Dockerfile.admin.dockerignore compose.admin.yaml; do
    rm -f "$target/truenas/$f"
    cp "$repo/services/loft/truenas/$f" "$target/truenas/$f"
done
# TrueNAS stores pasted Compose YAML outside this directory and has no CLI env file.
rm -f "$target/truenas/compose.admin.truenas.yaml"
sed -e 's|context: \.\.$|context: /mnt/NAS/psbox/loft/admin-stage|' \
    -e 's|${PSBOX_LOFT_ADMIN_PASSWORD:?[^"]*}|TROQUE_A_SENHA|' \
    -e 's|${PSBOX_LOFT_DATABASE_DIR:-/mnt/NAS/psbox/database}|/mnt/NAS/psbox/database|' \
    "$target/truenas/compose.admin.yaml" > "$target/truenas/compose.admin.truenas.yaml"
rm -f "$target/admin-assets/cards.json"
cp "$repo/assets/loft/tcg/set01/cards.json" "$target/admin-assets/cards.json"
python3 - "$repo" "$target/admin-assets" <<'PYLABELS'
import io
import json
import re
import sys
from pathlib import Path

from PIL import Image

repo, target = map(Path, sys.argv[1:])
source = (repo / "src/loft/loft_map.cpp").read_text().split("furnitureCatalog() {", 1)[1].split("return kCatalog;", 1)[0]
names = dict(re.findall(r'FurnitureSpec\{\s*"([^"]+)",\s*"([^"]+)"', source))
descriptions = dict(re.findall(r'FurnitureSpec\{\s*"([^"]+)",\s*"[^"]+",\s*"([^"]+)"', source))
catalog = json.loads((repo / "services/loft/catalog.json").read_text())["prices"]
for name, content in (
    ("shop.json", json.dumps({item: names[item] for item in catalog}, ensure_ascii=False)),
    ("shop-descriptions.json", json.dumps({item: descriptions[item] for item in catalog}, ensure_ascii=False)),
):
    out_file = target / name
    encoded = content.encode("utf-8")
    if not out_file.exists() or out_file.read_bytes() != encoded:
        out_file.unlink(missing_ok=True)
        out_file.write_bytes(encoded)
sprites = {path.stem: path for path in sorted((repo / "assets/loft/sprites").rglob("*.png"))}
output = target / "shop-sprites"
output.mkdir(exist_ok=True)
aliases = {"tv_wall": "tv_oled", "plant": "plant_monstera", "sofa": "sofa_navy_h"}
for item in catalog:
    dest = output / (item + ".png")
    if item in ("game_uno", "game_poker", "game_tcg"):
        with Image.open(sprites[item + "_base"]) as base:
            image = base.convert("RGBA")
        sides = ("s", "n") if item == "game_tcg" else ("n", "s", "w", "e")
        for side in sides:
            with Image.open(sprites[item + "_" + side]) as layer:
                image.alpha_composite(layer.convert("RGBA"))
        buf = io.BytesIO()
        image.save(buf, format="PNG", optimize=True)
        raw = buf.getvalue()
    else:
        key = aliases.get(item, item)
        if key not in sprites and item.startswith("sofa_"):
            key = item + "_h"
        if key not in sprites and item.startswith("chair_"):
            key = item + "_front"
        raw = sprites[key].read_bytes()
    if not dest.exists() or dest.read_bytes() != raw:
        try:
            dest.unlink(missing_ok=True)
            dest.write_bytes(raw)
        except PermissionError:
            print(f"Aviso: sem permissão para sobrescrever {dest.name} (mantendo existente)", file=sys.stderr)
for variant in ("cards", "fullart"):
    folder = target / "tcg" / variant
    folder.mkdir(parents=True, exist_ok=True)
    for path in (repo / "assets/loft/tcg/set01" / variant).glob("*.png"):
        with Image.open(path) as img:
            img.thumbnail((100, 130), Image.Resampling.LANCZOS)
            img.save(folder / path.name)
PYLABELS
find "$repo/assets/loft/sprites/avatar" -type f -name '*_f_idle.png' | while IFS= read -r sprite; do
    base=$(basename "$sprite")
    dest="$target/admin-assets/sprites/$base"
    if ! cmp -s "$sprite" "$dest"; then
        rm -f "$dest" 2>/dev/null || true
        cp "$sprite" "$dest" 2>/dev/null || printf 'Aviso: sem permissão para sobrescrever %s\n' "$base" >&2
    fi
done
