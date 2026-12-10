#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
PSBox TCG Set #01 — Round 3 Targeted AI Regeneration & Reference-Guided Editing
Uses Cloudflare Workers AI Black Forest Labs FLUX.2 (@cf/black-forest-labs/flux-2-klein-9b)
with native aspect-ratio generation (1024x752 / 768x1088) and multipart `input_image_0`
reference-preserving edits for cards where only a specific detail needed adjustment.
"""

import argparse
import base64
import io
import json
import math
import os
import shutil
import sys
import time
import urllib.error
import urllib.request
import uuid
from pathlib import Path
from PIL import Image, ImageDraw

DEFAULT_ACCOUNT_ID = "e81a286de08c2ef04f2a71426dab4965"
DEFAULT_MODEL = "@cf/black-forest-labs/flux-2-klein-9b"

BACKUP_V1 = Path(
    "/home/notebook-storm/.gemini/antigravity/brain/da07e567-8caf-4f89-a8df-7a5d5b67152d/scratch/tcg_backup_v1"
)
BACKUP_V2 = Path(
    "/home/notebook-storm/.gemini/antigravity/brain/da07e567-8caf-4f89-a8df-7a5d5b67152d/scratch/tcg_backup_v2"
)

# (rel_path, card_id, is_vertical_280x400, ref_source_or_none, prompt)
V3_QUEUE: list[tuple[str, str, bool, str | None, str]] = [
    # --- 5 Reference-Guided Edits (input_image_0 preserves existing approved art!) ---
    (
        "booster_pack.png",
        "booster_pack",
        True,
        "v1:booster_pack.png",
        (
            "Edit image 0 while keeping the exact same metallic royal-blue and crimson-gold foil trading card booster pack wrapper, "
            "the top and bottom gold crimped seals, the top arched golden ribbon reading 'PSBOX TCG', and the swirling fire-and-ice oak-leaf frame: "
            "replace ONLY the duplicate 'PSBOX TCG' text inside the central golden shield with a clean iconic golden royal crown and glowing elemental crystal emblem "
            "(with zero words inside the central shield), and remove the small English text lines near the bottom so 'PSBOX TCG' appears only once at the top."
        ),
    ),
    (
        "cards/s01_002.png",
        "s01_002",
        False,
        "v1_shifted:cards/s01_002.png",
        (
            "Seamlessly complete the top starry blue northern-aurora sky and the pointed tips of the blue sea-serpent leviathan's head horns in image 0, "
            "keeping the exact same wingless sapphire-blue coiled sea-serpent leviathan monster, open roaring jaws, crashing white waves, and icy cliffs from image 0 "
            "positioned lower in the frame with generous starry sky headroom above its head."
        ),
    ),
    (
        "cards/s01_012.png",
        "s01_012",
        False,
        "v2:cards/s01_012.png",
        (
            "Edit image 0 while keeping the exact same frost knight in ice-crystal plate armor, his raised right-hand glowing broadsword, "
            "his large left-hand ornate ice shield, and the aurora snowy mountains: remove ONLY the extra diagonal blue sword blade sticking out from the left side of his waist, "
            "showing clean white snowy mountain slopes behind his hip."
        ),
    ),
    (
        "cards/s01_024.png",
        "s01_024",
        False,
        "v2:cards/s01_024.png",
        (
            "Edit image 0 while keeping the exact same upright armored white polar bear mage holding glowing blue ice crystals in its paws, "
            "silver shoulder armor, red cape, and aurora mountains: remove ONLY the floating wooden staff sticking out of the snow in the bottom-left corner, "
            "leaving clean white snow slopes in the bottom-left."
        ),
    ),
    (
        "cards/s01_047.png",
        "s01_047",
        False,
        "v2:cards/s01_047.png",
        (
            "Edit image 0 while keeping the exact same blue water nymph spirit, her serene face, flowing blue water hair, snowy mountain lake, "
            "and floating white water lilies: remove ONLY the sharp pointed blue blade shape protruding on the far-left edge beside her hair, "
            "leaving smooth rounded flowing hair and calm icy water behind it."
        ),
    ),
    # --- 15 Native-Aspect-Ratio Fresh Generations ---
    (
        "cards/s01_010.png",
        "s01_010",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines, crisp five-finger hand anatomy: "
            "menacing skeletal undead lich archmage in ornate royal-purple necromancer robes standing before gothic moonlit arches, "
            "his right skeletal hand firmly gripping the thick sturdy gnarled dark-wood shaft of a vertical skull-topped wizard staff planted at his side, "
            "and his left skeletal hand raised open conjuring swirling violet necromantic fire."
        ),
    ),
    (
        "cards/s01_015.png",
        "s01_015",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines, crisp weapon geometry: "
            "agile hooded eclipse shadow assassin in sleek dark-purple rogue armor crouched on a moonlit castle roof with a clean uncluttered back, "
            "each gloved hand cleanly gripping the wrapped hilt of a matching sleek curved violet-glowing short dagger held out to her sides."
        ),
    ),
    (
        "cards/s01_026.png",
        "s01_026",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines: "
            "authentic classical Greek-mythology centaur warrior — a single living half-human half-horse creature where a muscular armored elven spearman's human waist "
            "grows directly out of the front shoulders of a four-legged chestnut horse body (four horse hooves, zero horse head, only one human warrior head), "
            "rearing up in a sunlit emerald forest glade and thrusting a long steel-tipped wooden spear."
        ),
    ),
    (
        "cards/s01_028.png",
        "s01_028",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines, accurate archery form: "
            "medium-wide side-angle shot of a nimble female elven forest huntress in a smooth green tunic among sunlit woodland trees, "
            "her outstretched left hand gripping the front handle of a curved wooden bow while her right hand draws the taut bowstring and feathered arrow "
            "right beside her cheek, sharp silver arrowhead aimed forward."
        ),
    ),
    (
        "cards/s01_031.png",
        "s01_031",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines: "
            "heroic medieval templar knight in gleaming silver-and-gold plate armor in a dynamic three-quarter combat stance in a sunlit citadel courtyard, "
            "left arm angled forward holding a crisp white heater shield blazoned with a symmetrical golden cross, "
            "right gauntleted hand raising a straight gleaming silver broadsword diagonally."
        ),
    ),
    (
        "cards/s01_035.png",
        "s01_035",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines: "
            "regal crowned champion paladin in ornate golden plate armor standing tall in a sunlit royal courtyard, "
            "leaning calmly with both armored hands resting on top of the hilt and pommel of a long straight silver greatsword "
            "whose blade points straight downward into the stone floor in front of him."
        ),
    ),
    (
        "cards/s01_036.png",
        "s01_036",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines: "
            "classic pale-skinned aristocratic gothic vampire nobleman with visible sharp white fangs, piercing glowing red eyes, pointed ears, "
            "swept-back silver-black hair, and high crimson-lined velvet collar under a giant full moon, "
            "right clawed hand raised conjuring dark violet mist while his left arm rests half-hidden under a dark bat-wing cloak, glowing purple crescent-moon belt buckle."
        ),
    ),
    (
        "cards/s01_042.png",
        "s01_042",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines: "
            "agile frost mountain ranger in fur-lined blue winter gear standing on an icy cliff dual-wielding two ice-climbing pickaxes with sturdy wooden shafts, "
            "held outward symmetrically so the left pickaxe's sharp cyan crystal blade points outward to the LEFT and the right pickaxe's sharp cyan crystal blade points outward to the RIGHT."
        ),
    ),
    (
        "cards/s01_043.png",
        "s01_043",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines, exact archery mechanics: "
            "medium-wide three-quarter profile of a blond male elven archer standing on an ancient forest branch aiming a complete curved wooden longbow to the right, "
            "a full wooden arrow nocked across the bow handle with the taut bowstring pulled back in a crisp V-shape to the rear nock of the arrow pinched by his right fingers at his cheek."
        ),
    ),
    (
        "cards/s01_044.png",
        "s01_044",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines: "
            "courageous sun paladin knight in shining white-and-gold plate armor standing in golden dawn sunbeams, "
            "right armored hand holding a glowing golden broadsword pointed diagonally downward toward the ground so the blade is clearly visible, "
            "and left hand firmly holding an ornate white-and-gold sun emblem shield at his side."
        ),
    ),
    (
        "cards/s01_046.png",
        "s01_046",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy illustration, bold clean dark ink outlines: "
            "muscular bearded dwarf war-blacksmith in heavy leather apron standing beside a glowing volcanic forge, "
            "both hands wrapped tightly and visibly around the thick straight oak handle of a massive iron blacksmith warhammer held diagonally across his chest, sparks flying."
        ),
    ),
    (
        "cards/s01_051.png",
        "s01_051",
        False,
        None,
        (
            "Vibrant cel-shaded anime dark-fantasy illustration, bold clean dark ink outlines: "
            "fierce menacing ugly green dungeon goblin raider with a wicked snarling fang-filled grin, hooked goblin nose, scarred pointed ears, "
            "narrowed glowing yellow eyes, and spiked scavenged leather armor, lunging through a torchlit stone cavern clutching a loot sack and a notched iron machete."
        ),
    ),
    (
        "cards/s01_078.png",
        "s01_078",
        False,
        None,
        (
            "Vibrant cel-shaded anime fantasy weapon illustration, bold clean dark ink outlines: "
            "diagonal close-up showcase of a single complete legendary elven recurve bow resting diagonally in a sunlit enchanted forest, "
            "featuring a distinct brown leather-wrapped central grip handle in the middle, two continuous solid curved golden-wood limbs with glowing emerald runes, "
            "and one taut glowing bowstring stretched straight from the exact top tip of the upper limb to the exact bottom tip of the lower limb."
        ),
    ),
    (
        "cards/s01_099.png",
        "s01_099",
        True,
        None,
        (
            "Painted cel-shaded anime fantasy Holy Light Energy illustration filling the vertical canvas, bold dark ink outlines: "
            "pure warm golden-amber radial light background in the middle with ONLY a single luminous glowing eight-pointed star-of-light energy symbol "
            "floating in the exact center (pure radiant light energy symbol, not a metal shield or compass, nothing floating above or below the center), "
            "framed exclusively along all four outer edges and corners by stylized golden light ribbons, radiant sunbeams, and sparkling light motes."
        ),
    ),
    (
        "fullart/s01_001.png",
        "s01_001",
        True,
        None,
        (
            "Masterpiece hand-painted Japanese anime fantasy illustration in the iconic Studio Ghibli feature-film style "
            "(inspired by Hayao Miyazaki, Tales from Earthsea, and Princess Mononoke anime cinematography), expressive hand-drawn ink linework and rich painterly gouache shading: "
            "imposing colossal ancient crimson-red fire dragon perched majestically atop a jagged smoking volcanic peak under dramatic towering sunset clouds, "
            "serious noble fierce golden eyes that command awe and respect, swirling painterly flames and glowing embers."
        ),
    ),
]


def load_token(repo_root: Path) -> str:
    tok = os.environ.get("CLOUDFLARE_API_TOKEN", "").strip()
    if tok:
        return tok
    token_file = repo_root / "docs" / "CLOUDFLARE_API_TOKEN"
    if token_file.exists():
        for line in token_file.read_text(encoding="utf-8").splitlines():
            s = line.strip()
            if not s or s.startswith("#"):
                continue
            if "=" in s and s.split("=", 1)[0].strip() in ("CLOUDFLARE_API_TOKEN", "TOKEN", "API_TOKEN"):
                s = s.split("=", 1)[1].strip()
            s = s.strip("\"' ")
            if s:
                return s
    return ""


def prepare_reference_png(set_dir: Path, ref_spec: str) -> bytes:
    kind, rel = ref_spec.split(":", 1)
    if kind == "v1":
        src = BACKUP_V1 / rel
    elif kind == "v2":
        src = BACKUP_V2 / rel if (BACKUP_V2 / rel).exists() else (set_dir / rel)
    elif kind == "v1_shifted":
        # Shift v1 Glacius down by 14% into a 512x376 reference canvas with dark aurora sky above so FLUX.2 completes top cleanly!
        im = Image.open(BACKUP_V1 / rel).convert("RGB").resize((512, 352), Image.Resampling.LANCZOS)
        canvas = Image.new("RGB", (512, 376), (16, 44, 96))
        # Seed upper 44px with top-row colors so FLUX.2 extends the exact sky palette
        top_strip = im.crop((0, 0, 512, 12)).resize((512, 48), Image.Resampling.BILINEAR)
        canvas.paste(top_strip, (0, 0))
        canvas.paste(im.crop((0, 0, 512, 332)), (0, 44))
        buf = io.BytesIO()
        canvas.save(buf, format="PNG")
        return buf.getvalue()
    else:
        raise ValueError(f"Unknown ref kind: {kind}")

    im = Image.open(src).convert("RGB")
    # FLUX.2 reference input works optimally around ~512px max side
    im.thumbnail((512, 512), Image.Resampling.LANCZOS)
    buf = io.BytesIO()
    im.save(buf, format="PNG")
    return buf.getvalue()


def encode_multipart(fields: dict[str, str], files: dict[str, tuple[str, bytes, str]]) -> tuple[bytes, str]:
    boundary = f"----PSBoxTCGFlux2Boundary{uuid.uuid4().hex}"
    chunks: list[bytes] = []
    for k, v in fields.items():
        chunks.append(f"--{boundary}\r\n".encode())
        chunks.append(f'Content-Disposition: form-data; name="{k}"\r\n\r\n'.encode())
        chunks.append(f"{v}\r\n".encode("utf-8"))
    for field_name, (filename, data, mime) in files.items():
        chunks.append(f"--{boundary}\r\n".encode())
        chunks.append(
            f'Content-Disposition: form-data; name="{field_name}"; filename="{filename}"\r\n'
            f"Content-Type: {mime}\r\n\r\n".encode()
        )
        chunks.append(data)
        chunks.append(b"\r\n")
    chunks.append(f"--{boundary}--\r\n".encode())
    return b"".join(chunks), f"multipart/form-data; boundary={boundary}"


def call_flux2(
    account_id: str,
    api_token: str,
    model: str,
    prompt: str,
    width: int,
    height: int,
    ref_png: bytes | None,
    seed: int = 42,
) -> bytes:
    url = f"https://api.cloudflare.com/client/v4/accounts/{account_id}/ai/run/{model}"
    fields = {
        "prompt": prompt,
        "width": str(width),
        "height": str(height),
        "seed": str(seed),
    }
    files = {}
    if ref_png is not None:
        files["input_image_0"] = ("reference.png", ref_png, "image/png")

    body_bytes, content_type = encode_multipart(fields, files)
    req = urllib.request.Request(
        url,
        data=body_bytes,
        headers={
            "Authorization": f"Bearer {api_token}",
            "Content-Type": content_type,
        },
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=120) as resp:
        ctype = resp.headers.get("Content-Type", "")
        raw = resp.read()
        if "application/json" in ctype:
            body = json.loads(raw.decode("utf-8"))
            if not body.get("success", True):
                raise RuntimeError(f"Cloudflare API error: {body.get('errors')}")
            b64 = body.get("result", {}).get("image")
            if not b64:
                raise RuntimeError(f"Unexpected JSON keys: {list(body.keys())}")
            return base64.b64decode(b64)
        return raw


def apply_booster_crimp_alpha(im: Image.Image) -> Image.Image:
    """Applies clean metallic crimped pouch RGBA silhouette to booster_pack.png."""
    rgb = im.convert("RGB")
    w, h = rgb.size
    ss = 4
    mw, mh = w * ss, h * ss
    mask = Image.new("L", (mw, mh), 0)
    md = ImageDraw.Draw(mask)

    lx, rx, ty, by = 14, w - 14, 10, h - 10
    tooth_w = 7 * ss
    tooth_h = 4 * ss
    pts = []
    x = lx * ss
    up = True
    while x <= rx * ss:
        pts.append((x, ty * ss if up else (ty * ss + tooth_h)))
        x += tooth_w // 2
        up = not up
    pts[-1] = (rx * ss, ty * ss)
    for i in range(1, 20):
        t = i / 20.0
        pinch = math.sin(t * math.pi) * (2.5 * ss)
        pts.append((rx * ss - pinch, int(ty * ss + t * (by - ty) * ss)))
    x = rx * ss
    up = True
    while x >= lx * ss:
        pts.append((x, by * ss if up else (by * ss - tooth_h)))
        x -= tooth_w // 2
        up = not up
    pts[-1] = (lx * ss, by * ss)
    for i in range(19, 0, -1):
        t = i / 20.0
        pinch = math.sin(t * math.pi) * (2.5 * ss)
        pts.append((lx * ss + pinch, int(ty * ss + t * (by - ty) * ss)))

    md.polygon(pts, fill=255)
    out = rgb.copy()
    out.putalpha(mask.resize((w, h), Image.Resampling.LANCZOS))
    return out


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    set_dir = repo_root / "assets" / "loft" / "tcg" / "set01"
    manifest_path = set_dir / ".ai_redo_v3_manifest.json"

    ap = argparse.ArgumentParser(description="Regenerate the 20 remaining Set #01 cards via FLUX.2.")
    ap.add_argument("--account-id", default=os.environ.get("CLOUDFLARE_ACCOUNT_ID", DEFAULT_ACCOUNT_ID))
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--only", default="", help="Comma-separated rel paths or card IDs")
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    only_set = {t.strip() for t in args.only.split(",") if t.strip()}
    done: set[str] = set()
    if manifest_path.exists() and not args.force and not only_set:
        try:
            done.update(json.loads(manifest_path.read_text(encoding="utf-8")).get("completed", []))
        except Exception:
            pass

    if only_set:
        if manifest_path.exists():
            try:
                done.update(json.loads(manifest_path.read_text(encoding="utf-8")).get("completed", []))
            except Exception:
                pass
        pending = [it for it in V3_QUEUE if it[0] in only_set or it[1] in only_set]
    else:
        pending = [it for it in V3_QUEUE if args.force or it[0] not in done]

    print(f"Redo v3 (FLUX.2) queue ready: {len(pending)}/{len(V3_QUEUE)} card(s) via {args.model}.")
    if args.dry_run:
        for i, (rel, cid, vert, ref, pr) in enumerate(pending[:6], 1):
            print(f"  [{i}] {rel} (vert={vert}, ref={ref}) -> {pr[:90]}...")
        return 0

    api_token = load_token(repo_root)
    if not api_token:
        print("ERROR: Missing docs/CLOUDFLARE_API_TOKEN", file=sys.stderr)
        return 1

    generated = 0
    for idx, (rel, cid, is_vert, ref_spec, prompt) in enumerate(pending, 1):
        gen_w, gen_h = (768, 1088) if is_vert else (1024, 752)
        out_sz = (280, 400) if is_vert else (280, 205)
        ref_png = prepare_reference_png(set_dir, ref_spec) if ref_spec else None
        dst = set_dir / rel

        try:
            img_bytes = None
            last_err = None
            for attempt in range(3):
                try:
                    img_bytes = call_flux2(
                        args.account_id,
                        api_token,
                        args.model,
                        prompt,
                        gen_w,
                        gen_h,
                        ref_png,
                        seed=args.seed + idx * 17 + attempt,
                    )
                    break
                except urllib.error.HTTPError as e:
                    err_body = e.read().decode("utf-8", errors="replace")
                    last_err = RuntimeError(f"HTTP {e.code}: {err_body[:300]}")
                    if e.code in (500, 502, 503, 504, 520, 522, 524) and attempt < 2:
                        time.sleep(2.0 * (attempt + 1))
                        continue
                    raise last_err from None
            assert img_bytes is not None

            # Backup v2 before overwriting
            bkp2 = BACKUP_V2 / rel
            if dst.exists() and not bkp2.exists():
                bkp2.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(dst, bkp2)

            im = Image.open(io.BytesIO(img_bytes)).convert("RGB")
            out = im.resize(out_sz, Image.Resampling.LANCZOS)
            if cid == "booster_pack":
                out = apply_booster_crimp_alpha(out)
            out.save(dst, format="PNG", optimize=True)
            done.add(rel)
            manifest_path.write_text(json.dumps({"completed": sorted(done)}, indent=2) + "\n", encoding="utf-8")
            generated += 1
            print(f"[{idx}/{len(pending)}] OK {rel} -> {dst.stat().st_size // 1024} KB", flush=True)
            time.sleep(0.25)
        except Exception as e:
            msg = str(e)
            if any(c in msg for c in ("HTTP 401", "HTTP 402", "HTTP 403", "HTTP 429")) or "4006" in msg:
                print(f"[{idx}/{len(pending)}] QUOTA/AUTH STOP on {rel}: {msg}", file=sys.stderr)
                return 2
            print(f"[{idx}/{len(pending)}] WARN skipped {rel}: {msg}", file=sys.stderr)

    print(f"Done: {generated}/{len(pending)} v3 card(s) saved.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
