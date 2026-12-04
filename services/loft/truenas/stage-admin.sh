#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    printf 'Uso: %s <diretório de preparação>\n' "$0" >&2
    exit 2
fi

repo=$(CDPATH='' cd -- "$(dirname -- "$0")/../../.." && pwd)
target=$1
mkdir -p "$target/truenas" "$target/admin-assets/sprites"
cp "$repo/services/loft/.dockerignore" "$target/.dockerignore"
cp "$repo/services/loft/"economy.py "$repo/services/loft/"catalog.json \
   "$repo/services/loft/"admin.py "$repo/services/loft/"admin_avatar.py "$repo/services/loft/"admin.css "$repo/services/loft/"admin_shop.js "$repo/services/loft/"admin_i18n.py "$target/"
cp "$repo/services/loft/truenas/"Dockerfile.admin "$repo/services/loft/truenas/"Dockerfile.admin.dockerignore \
   "$repo/services/loft/truenas/"compose.admin.yaml "$target/truenas/"
# TrueNAS stores pasted Compose YAML outside this directory and has no CLI env file.
sed -e 's|context: \.\.$|context: /mnt/NAS/psbox/loft/admin-stage|' \
    -e 's|${PSBOX_LOFT_ADMIN_PASSWORD:?[^"]*}|TROQUE_A_SENHA|' \
    -e 's|${PSBOX_LOFT_DATABASE_DIR:-/mnt/NAS/psbox/database}|/mnt/NAS/psbox/database|' \
    "$target/truenas/compose.admin.yaml" > "$target/truenas/compose.admin.truenas.yaml"
cp "$repo/assets/loft/tcg/set01/cards.json" "$target/admin-assets/cards.json"
python3 - "$repo" "$target/admin-assets" <<'PYLABELS'
import json
import re
import shutil
import sys
from pathlib import Path

from PIL import Image

repo, target = map(Path, sys.argv[1:])
source = (repo / "src/loft/loft_map.cpp").read_text().split("furnitureCatalog() {", 1)[1].split("return kCatalog;", 1)[0]
names = dict(re.findall(r'FurnitureSpec\{\s*"([^"]+)",\s*"([^"]+)"', source))
descriptions = dict(re.findall(r'FurnitureSpec\{\s*"([^"]+)",\s*"[^"]+",\s*"([^"]+)"', source))
catalog = json.loads((repo / "services/loft/catalog.json").read_text())["prices"]
(target / "shop.json").write_text(json.dumps({item: names[item] for item in catalog}, ensure_ascii=False))
(target / "shop-descriptions.json").write_text(
    json.dumps({item: descriptions[item] for item in catalog}, ensure_ascii=False))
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
        image.save(dest, optimize=True)
    else:
        key = aliases.get(item, item)
        if key not in sprites and item.startswith("sofa_"):
            key = item + "_h"
        if key not in sprites and item.startswith("chair_"):
            key = item + "_front"
        shutil.copyfile(sprites[key], dest)
PYLABELS
find "$repo/assets/loft/sprites/avatar" -type f -name '*_f_idle.png' \
    -exec cp {} "$target/admin-assets/sprites/" \;
