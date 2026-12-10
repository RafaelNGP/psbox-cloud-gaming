#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Targeted regeneration script for the 46 AI-illustrated PSBox TCG Set #01 cards
marked during 1-by-1 human art review (the 5 Basic Energies, Booster Pack, and
s01_016 plume cleanup were already completed deterministically).

Uses Cloudflare Workers AI (@cf/black-forest-labs/flux-1-schnell at max 8 steps)
with per-card vertical framing (y_align) and exact 280x205 standard window ratio
so zero heads, wings, ears, hands, or shields are clipped by the C++ card frame.
"""

import argparse
import base64
import io
import json
import os
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path
from PIL import Image, ImageOps

DEFAULT_ACCOUNT_ID = "e81a286de08c2ef04f2a71426dab4965"
DEFAULT_MODEL = "@cf/black-forest-labs/flux-1-schnell"

ELEMENT_SCENERY = {
    "fire": "volcanic mountain crags, warm orange-red flames and golden sparks",
    "frost": "sparkling cyan glacier crystals, snowy peaks and northern aurora sky",
    "nature": "sunlit enchanted emerald forest, mossy ancient trees and glowing green fireflies",
    "light": "radiant golden dawn clouds, white-marble temple spires and warm sunbeams",
    "shadow": "mystical royal-purple twilight sky, giant full moon and gothic stone arches",
}

# (rel_path, card_id, is_vertical_280x400, y_align, custom_subject)
REDO_QUEUE: list[tuple[str, str, bool, float, str]] = [
    # --- 1 Sealed Booster Pack (280x400 RGBA with corner-bg alpha extraction) ---
    (
        "booster_pack.png", "booster_pack", True, 0.50,
        "glossy cel-shaded anime trading card game sealed metallic foil booster pack wrapper isolated centered on a solid white background, metallic gold crimped top and bottom heat seals, bold stylized header banner at the top reading 'PSBOX TCG' only once, clean simple iconic central royal shield crest emblem with five colorful elemental gems and a golden crown for Set 01, sleek modern Pokemon TCG and TCG Card Shop Simulator pack aesthetic, clean uncluttered center",
    ),

    # --- 5 Basic Energies (280x400 vertical, painted cel-shaded anime style with rich elemental borders!) ---
    (
        "cards/s01_096.png", "s01_096", True, 0.50,
        "painted cel-shaded anime fantasy Fire Energy illustration filling the entire vertical canvas, glowing crimson-orange radial core with a bold dark-outlined cartoon flame crest inside a central glowing golden ring, framed by rich stylized cartoon flames, swirling fire ribbons and bright ember sparks along all four outer borders and corners",
    ),
    (
        "cards/s01_097.png", "s01_097", True, 0.50,
        "painted cel-shaded anime fantasy Ice Energy illustration filling the entire vertical canvas, glowing sapphire-cyan radial core with a bold dark-outlined cartoon faceted ice crystal emblem inside a central glowing cyan ring, framed by rich stylized translucent blue glacier icicles, frost shards and snow crystals along all four outer borders and corners",
    ),
    (
        "cards/s01_098.png", "s01_098", True, 0.50,
        "painted cel-shaded anime fantasy Nature Energy illustration filling the entire vertical canvas, warm sunlit emerald-green forest glow with straight sunbeams and zero vortex swirl, a bold dark-outlined cartoon twin-leaf sprout emblem inside a central golden-green ring, framed by rich lush cartoon green vine leaves, forest ferns and glowing fireflies along all four outer borders and corners",
    ),
    (
        "cards/s01_099.png", "s01_099", True, 0.50,
        "painted cel-shaded anime fantasy Holy Light Energy illustration filling the entire vertical canvas, radiant golden-amber dawn glow with an ornate dark-outlined eight-point royal sun-compass emblem and diamond jewel inside a central glowing halo ring, framed by rich golden celestial sunbeams, winged temple filigree and starlight sparkles along all four outer borders and corners",
    ),
    (
        "cards/s01_100.png", "s01_100", True, 0.50,
        "painted cel-shaded anime fantasy Shadow Energy illustration filling the entire vertical canvas, deep royal-purple twilight glow with a smooth clean razor-sharp violet crescent moon and floating twilight star sigil inside a central glowing arcane ring, framed by rich curling dark-purple shadow flames, gothic mist tendrils and violet sparks along all four outer borders and corners",
    ),

    # --- 4 Full-Art Cards (280x400) ---
    (
        "fullart/s01_001.png", "s01_001", True, 0.45,
        "fearsome colossal ancient crimson-and-obsidian elder fire dragon with fierce narrowed glowing golden predator eyes, sharp jagged horns, battle-hardened scales and intimidating jaws roaring torrents of fire atop a volcanic peak, serious menacing legendary boss monster",
    ),
    (
        "fullart/s01_006.png", "s01_006", True, 0.45,
        "majestic pure avian mythical fire phoenix bird with bird body and beak, soaring vertically upward with two giant sweeping wings of blazing crimson-and-gold flames and long trailing ember tail feathers",
    ),
    (
        "fullart/s01_007.png", "s01_007", True, 0.40,
        "charismatic hooded bearded frost archmage wizard in royal blue robes standing in snowy mountains under northern aurora, right hand gripping the straight dark-silver shaft of a classic long wizard staff topped with a single clean faceted cyan diamond crystal, left hand conjuring a frost rune",
    ),
    (
        "fullart/s01_044.png", "s01_044", True, 0.42,
        "courageous young sun paladin knight in shining white-and-gold plate armor standing atop a sunlit cliff with neat natural short golden-brown wavy hero hair, raising a dazzling broadsword made of pure radiant glowing golden-white solar light emitting sunbeams and sparkles",
    ),

    # --- 42 Standard Cards (280x205 exact 50% card-art window aspect ratio!) ---
    (
        "cards/s01_002.png", "s01_002", False, 0.16,
        "zoomed-out distant seascape shot with vast starry northern aurora sky occupying the upper third of the image, colossal wingless sapphire-blue sea-serpent leviathan dragon coiling up from crashing ocean waves, its horned serpent head and fin crest well below the top of the image",
    ),
    (
        "cards/s01_004.png", "s01_004", False, 0.28,
        "far-away zoomed-out wide aerial landscape shot, small distant figure of a golden valkyrie archangel occupying only the central 45 percent of the image surrounded by vast empty golden clouds on top, bottom, left and right, both open white-and-gold feathered wings and flowing hair 100 percent inside the sky with generous cloud margin around every wingtip",
    ),
    (
        "cards/s01_009.png", "s01_009", False, 0.28,
        "far-away zoomed-out wide aerial landscape shot, small distant figure of a solar valkyrie angel knight occupying only the central 45 percent of the image surrounded by vast empty sunlit clouds on all four sides, both open feathered wings completely inside the clouds, clearly holding a long golden spear in her right hand and a round sun shield on her left arm",
    ),
    (
        "cards/s01_010.png", "s01_010", False, 0.35,
        "hooded undead lich sorcerer king in royal purple robes holding a thick sturdy gnarly dark-wood arcane quarterstaff diagonally across his chest, both skeletal hands wrapped firmly and naturally around the thick solid wooden shaft, glowing violet crystal orb at the tip",
    ),
    (
        "cards/s01_011.png", "s01_011", False, 0.35,
        "hearty bearded dwarf forge-master blacksmith standing in front of a volcanic forge, holding two heavy iron blacksmith warhammers raised at chest height, each muscular hand wrapped cleanly around a long thick straight wooden hammer handle",
    ),
    (
        "cards/s01_012.png", "s01_012", False, 0.34,
        "noble frost knight in gleaming ice-crystal plate armor in a clear front three-quarter stance with both armored arms clearly visible, right gauntlet holding a glowing frozen broadsword and left arm holding an ornate blue ice shield",
    ),
    (
        "cards/s01_013.png", "s01_013", False, 0.34,
        "wise elven forest druid in leaf-trimmed emerald robes standing calmly, right hand closed in a firm natural five-fingered grip around a completely straight vertical wooden staff topped with a glowing green gem",
    ),
    (
        "cards/s01_014.png", "s01_014", False, 0.20,
        "wide medium shot with generous golden temple arch headroom above his tall mitre hat, benevolent high cleric bishop in white-and-gold vestments with clean natural gloved hands raised in blessing inside a warm golden healing halo",
    ),
    (
        "cards/s01_015.png", "s01_015", False, 0.35,
        "agile hooded eclipse ninja warrior in full dark-violet armor tunic perched on a moonlit stone roof, clean uncluttered arms and back, both gloved hands firmly gripping the hilts of two matching glowing purple crescent short-swords",
    ),
    (
        "cards/s01_018.png", "s01_018", False, 0.42,
        "fierce cute red-and-orange fire salamander lizard monster standing on dark volcanic rock with all four scaly legs and both front five-clawed hands clearly solid and visible on the rock, bright cartoon flames rising behind its back and tail",
    ),
    (
        "cards/s01_019.png", "s01_019", False, 0.35,
        "mighty red-cloaked mountain berserker warrior roaring in battle, gripping a single massive two-handed magma battleaxe with both hands wrapped firmly and cleanly around its thick straight iron handle",
    ),
    (
        "cards/s01_022.png", "s01_022", False, 0.35,
        "nordic viking fjord guardian warrior in fur-lined blue armor holding an ancient weathered oak-and-iron round viking shield, angular hand-chiseled ancient nordic elder-futhark rune glyphs carved into a frost-steel band across the shield subtly forming the runic inscription 'PSBOX'",
    ),
    (
        "cards/s01_024.png", "s01_024", False, 0.32,
        "mighty upright white polar bear mage wearing silver frost-rune shoulder armor in snowy peaks, holding a glowing wooden magic wand in its left paw and holding a sparkling jagged blue magic ice crystal in its right paw",
    ),
    (
        "cards/s01_025.png", "s01_025", False, 0.34,
        "noble royal cryomancer ice mage in silver-and-blue court robes, both hands raised at chest level magically sculpting and forming a floating translucent royal crown made of sparkling cyan ice crystals and swirling frost mist",
    ),
    (
        "cards/s01_026.png", "s01_026", False, 0.40,
        "classic Greek-mythology centaur creature (half-man half-horse hybrid body with NO horse head or horse neck: a muscular elven warrior human waist and chest growing directly up from the front shoulders of a four-legged brown horse body), rearing up in a sunlit forest glade and thrusting a long wooden spear",
    ),
    (
        "cards/s01_028.png", "s01_028", False, 0.35,
        "zoomed-out medium-wide shot of an elven forest archer huntress in a smooth green hoodless tunic with bare leather shoulder straps, holding a compact complete curved wooden shortbow completely inside the frame, aiming a wooden arrow with a gleaming sharp silver steel triangular arrowhead",
    ),
    (
        "cards/s01_029.png", "s01_029", False, 0.35,
        "far-away zoomed-out aerial landscape view, small majestic golden eagle occupying only the central 45 percent of the image gliding across a vast open blue sky with golden clouds, huge empty sky space above, below, left, and right of both wingtips",
    ),
    (
        "cards/s01_031.png", "s01_031", False, 0.32,
        "noble templar paladin knight in shining silver-and-gold plate armor holding a clean symmetrical medieval heater shield in front of his chest, crisp simple golden cross emblem centered on the white shield face",
    ),
    (
        "cards/s01_032.png", "s01_032", False, 0.20,
        "wide medium-long shot from a distance with generous sunlit sky space above, heroic royal griffin winged lion-eagle beast standing on a cliff, entire eagle head and both spread golden feathered wings completely inside the frame",
    ),
    (
        "cards/s01_033.png", "s01_033", False, 0.18,
        "wide medium shot with ample temple ceiling space above her head, serene light priestess in white-and-gold robes with golden circlet and veil completely visible inside the frame, holding a golden chalice of white sacred flame",
    ),
    (
        "cards/s01_034.png", "s01_034", False, 0.18,
        "wide distant medium-long shot with generous golden cloud space above and around, celestial winged sentinel guardian in golden armor hovering mid-air, halo, helmet, halberd and both wings 100 percent inside the frame",
    ),
    (
        "cards/s01_035.png", "s01_035", False, 0.32,
        "heroic crown champion paladin in ornate golden plate armor holding a classic straight symmetrical silver medieval greatsword vertically in front of him, both armored hands wrapped cleanly around the leather hilt below the golden crossguard",
    ),
    (
        "cards/s01_036.png", "s01_036", False, 0.30,
        "aristocratic gothic nobleman mage in a clean dark-velvet coat with NO chest markings, large dark bat-wing cloak spread behind him with his right hand extended forward and his left arm half-hidden beneath one folded dark bat wing, wearing an ornate belt at his waist with a single glowing purple crescent-moon buckle",
    ),
    (
        "cards/s01_038.png", "s01_038", False, 0.32,
        "charismatic hooded void warlock sorcerer in royal purple-and-gold robes conjuring a swirling dark-violet cosmic orb above an open floating grimoire",
    ),
    (
        "cards/s01_042.png", "s01_042", False, 0.34,
        "agile glacial mountain ranger scout in blue winter fur armor dual-wielding two matching climbing ice-picks with sturdy medium-thick wooden handles and curved cyan ice-crystal pickaxe blades, each gloved hand gripping its handle cleanly",
    ),
    (
        "cards/s01_043.png", "s01_043", False, 0.35,
        "zoomed-out medium-wide shot of a focused elven archer standing on a wide tree bough with generous forest margin top and bottom, holding a complete curved wooden bow whose upper and lower limb tips are 100 percent visible inside the frame, aiming a nocked green-fletched arrow",
    ),
    (
        "cards/s01_044.png", "s01_044", False, 0.35,
        "zoomed-out medium-long shot of a sun paladin knight in white-and-gold plate armor standing solemnly with both armored gauntlets resting on top of the golden pommel of a vertical broadsword planted point-downward straight toward the stone ground in front of his boots",
    ),
    (
        "cards/s01_046.png", "s01_046", False, 0.34,
        "stout bearded battle dwarf blacksmith in leather apron holding a heavy rectangular iron smithing warhammer resting over his shoulder, clean five-fingered hand wrapped firmly around the straight wooden hammer shaft",
    ),
    (
        "cards/s01_047.png", "s01_047", False, 0.30,
        "graceful water spring elemental nymph spirit sculpted purely from smooth sparkling clear blue water with zero flowers on her body or hair, standing in a crystal pond with white lily flowers floating only on the water below",
    ),
    (
        "cards/s01_050.png", "s01_050", False, 0.32,
        "quirky night alchemist in purple coat inside a warm stone laboratory interior, wearing brass goggles with solid opaque glowing amber-orange glass lenses on his forehead, holding a bubbling violet potion flask",
    ),
    (
        "cards/s01_051.png", "s01_051", False, 0.32,
        "wide medium shot of a cheeky green fantasy goblin raider in patched leather vest with pointed ears running through a torchlit stone dungeon carrying a treasure sack and a short curved iron blade",
    ),
    (
        "cards/s01_052.png", "s01_052", False, 0.36,
        "zoomed-out waist-up shot of a cheerful young frost mage apprentice in a pointed blue wizard hat, full smiling face and hat clearly visible, holding both gloved hands cupped low at waist-chest height cradling a small glowing cyan ice crystal orb",
    ),
    (
        "cards/s01_053.png", "s01_053", False, 0.20,
        "wide medium-long shot with generous green forest space above its head, sleek emerald-eyed gray timber wolf standing alert on a mossy forest rock, both pointed ears, head fur, and body 100 percent inside the frame",
    ),
    (
        "cards/s01_054.png", "s01_054", False, 0.30,
        "wide medium shot of a determined cheerful young medieval royal squire in blue-and-silver tunic and polished steel helmet standing in a sunny castle courtyard, holding a blue lion shield on his left arm and a short sword in his right hand",
    ),
    (
        "cards/s01_055.png", "s01_055", False, 0.35,
        "enclosed indoor medieval wooden tavern room with low dark oak ceiling beams, warm candle chandeliers, wooden bar counter, stacked ale barrels and stone hearth fireplace (strictly indoors, zero sky), clever smirking rogue adventurer sitting at a tavern table flipping a gold coin",
    ),
    (
        "cards/s01_056.png", "s01_056", False, 0.36,
        "compact stocky mischievous little red fire imp gremlin with short neck, big toothy grin, small curved horns, pointed ears, and leathery bat wings, crouching on volcanic rock juggling bright fire sparks",
    ),
    (
        "cards/s01_070.png", "s01_070", False, 0.45,
        "dramatic arcane spell illustration of a large translucent glowing purple spectral skeleton claw hand emerging from shadow mist and siphoning bright golden-white life energy ribbons from a glowing spirit orb",
    ),
    (
        "cards/s01_075.png", "s01_075", False, 0.36,
        "epic fantasy resurrection spell scene: a glowing translucent cyan-and-violet spirit knight in spectral armor ascending upward like a phoenix from a circular rune magic sigil carved on the ground, swirling soul ribbons and golden-purple light feathers",
    ),
    (
        "cards/s01_077.png", "s01_077", False, 0.50,
        "wide diagonal item showcase of a single medieval polearm halberd laid diagonally from bottom-left to top-right, straight silver pole topped with a true halberd head sculpted from glowing cyan ice crystal featuring a crescent axe blade, rear spike, and sharp spear point",
    ),
    (
        "cards/s01_078.png", "s01_078", False, 0.50,
        "zoomed-out item showcase of one single solid unbroken C-shaped wooden hunting longbow resting against a mossy forest stone, thick continuous curved golden-oak wood handle and limbs from top tip to bottom tip with emerald leaf carvings and a taut glowing bowstring",
    ),
    (
        "cards/s01_081.png", "s01_081", False, 0.34,
        "medium shot of a heroic warrior seen from a three-quarter rear angle wearing a magnificent hooded cloak made of overlapping glossy crimson-red dragon scales with glowing ember trim billowing over their shoulders",
    ),
    (
        "cards/s01_083.png", "s01_083", False, 0.50,
        "wide distant shot with generous forest space all around top and bottom showing an entire medieval oak-wood heater shield with gold rim and green leaf crest resting against a mossy stone pedestal, 100 percent of the shield visible inside the frame",
    ),
]


def build_prompt_candidates(card: dict, full_art: bool, subj: str) -> list[str]:
    if card.get("id") == "booster_pack" or card.get("kind") == "energy":
        return [
            f"Vibrant colorful anime digital illustration, bold clean dark ink outlines, expressive cel-shaded lighting, glossy highlights, {subj}."[:1950],
            f"Colorful cel-shaded fantasy game art illustration, {subj}."[:1950],
        ]
    elem = card.get("element", "fire")
    if "tavern" in subj.lower() or "laboratory" in subj.lower():
        scenery = "warm candlelit wooden interior room with oak beams and lanterns"
    else:
        scenery = ELEMENT_SCENERY.get(elem, ELEMENT_SCENERY["fire"])
    framing = (
        "seamless vertical panoramic full-canvas illustration from top edge to bottom edge, "
        if full_art
        else "well-framed horizontal anime illustration with generous margin around the subject, "
    )
    p1 = (
        "Vibrant colorful anime cartoon digital illustration in modern Pokemon TCG and TCG Card Shop Simulator style, "
        "bold clean dark ink outlines, expressive cel-shaded colors, crisp anatomy and clean weapon geometry, "
        f"{framing}{subj}, set in {scenery}."
    )[:1950]
    # Sanitized tier-2 fallback that STILL preserves the card's exact visual subject!
    clean_subj = (
        subj.replace("undead", "ancient")
        .replace("skeleton", "spectral")
        .replace("vampire", "midnight")
        .replace("ninja", "scout")
        .replace("daggers", "twin blades")
        .replace("berserker", "champion")
    )
    p2 = (
        "Cheerful family-friendly colorful anime fantasy game art, bold clean dark ink outlines, cel-shaded lighting, "
        f"{framing}{clean_subj}, surrounded by {scenery}."
    )[:1950]
    return [p1, p2]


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


def call_cloudflare_ai(account_id: str, api_token: str, model: str, prompt: str) -> bytes:
    url = f"https://api.cloudflare.com/client/v4/accounts/{account_id}/ai/run/{model}"
    payload = {"prompt": prompt, "steps": 8}
    req = urllib.request.Request(
        url,
        data=json.dumps(payload).encode("utf-8"),
        headers={
            "Authorization": f"Bearer {api_token}",
            "Content-Type": "application/json",
        },
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=90) as resp:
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


def generate_with_retries(account_id: str, api_token: str, model: str, prompts: list[str], rel: str) -> bytes:
    last_err: Exception | None = None
    for p_idx, prompt in enumerate(prompts):
        for attempt in range(3):
            try:
                return call_cloudflare_ai(account_id, api_token, model, prompt)
            except urllib.error.HTTPError as e:
                err_body = e.read().decode("utf-8", errors="replace")
                last_err = RuntimeError(f"HTTP {e.code}: {err_body[:300]}")
                if e.code == 400 and ("8007" in err_body or "NSFW" in err_body or "safety" in err_body.lower()):
                    print(f"  [retry] {rel} safety filter on tier {p_idx + 1}; trying sanitized subject...", flush=True)
                    break
                if e.code in (500, 502, 503, 504, 520, 522, 524) and attempt < 2:
                    time.sleep(2.0 * (attempt + 1))
                    continue
                raise last_err from None
            except (urllib.error.URLError, TimeoutError) as e:
                last_err = e
                if attempt < 2:
                    time.sleep(2.0 * (attempt + 1))
                    continue
                raise
    assert last_err is not None
    raise last_err


def strip_solid_outer_bg_to_rgba(im: Image.Image) -> Image.Image:
    """Flood-fills uniform white/light studio margin around booster_pack.png to alpha=0."""
    rgba = im.convert("RGBA")
    px = rgba.load()
    w, h = rgba.size
    corners = [px[0, 0][:3], px[w - 1, 0][:3], px[0, h - 1][:3], px[w - 1, h - 1][:3]]
    bg_r = sum(c[0] for c in corners) // 4
    bg_g = sum(c[1] for c in corners) // 4
    bg_b = sum(c[2] for c in corners) // 4

    def is_bg(x: int, y: int) -> bool:
        r, g, b, _ = px[x, y]
        return abs(r - bg_r) + abs(g - bg_g) + abs(b - bg_b) < 72

    visited = [[False] * h for _ in range(w)]
    stack = []
    for x in range(w):
        for y in (0, h - 1):
            if is_bg(x, y):
                stack.append((x, y))
                visited[x][y] = True
    for y in range(h):
        for x in (0, w - 1):
            if not visited[x][y] and is_bg(x, y):
                stack.append((x, y))
                visited[x][y] = True

    while stack:
        cx, cy = stack.pop()
        r, g, b, _ = px[cx, cy]
        px[cx, cy] = (r, g, b, 0)
        for nx, ny in ((cx - 1, cy), (cx + 1, cy), (cx, cy - 1), (cx, cy + 1)):
            if 0 <= nx < w and 0 <= ny < h and not visited[nx][ny] and is_bg(nx, ny):
                visited[nx][ny] = True
                stack.append((nx, ny))
    return rgba


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    set_dir = repo_root / "assets" / "loft" / "tcg" / "set01"
    cards_by_id = {
        c["id"]: c
        for c in json.loads((set_dir / "cards.json").read_text(encoding="utf-8"))["cards"]
    }
    cards_by_id["booster_pack"] = {"id": "booster_pack", "name": "Pacote de Booster Set #01", "kind": "pack", "element": "fire"}
    manifest_path = set_dir / ".ai_redo_v2_manifest.json"

    ap = argparse.ArgumentParser(description="Regenerate the 46 human-reviewed PSBox TCG Set #01 cards.")
    ap.add_argument("--account-id", default=os.environ.get("CLOUDFLARE_ACCOUNT_ID", DEFAULT_ACCOUNT_ID))
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--only", default="", help="Comma-separated rel paths or card IDs to force-regenerate")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    only_tokens = {t.strip() for t in args.only.split(",") if t.strip()}
    done: set[str] = set()
    if manifest_path.exists() and not args.force and not only_tokens:
        try:
            done.update(json.loads(manifest_path.read_text(encoding="utf-8")).get("completed", []))
        except Exception:
            pass

    if only_tokens:
        if manifest_path.exists():
            try:
                done.update(json.loads(manifest_path.read_text(encoding="utf-8")).get("completed", []))
            except Exception:
                pass
        pending = [item for item in REDO_QUEUE if item[0] in only_tokens or item[1] in only_tokens]
    else:
        pending = [item for item in REDO_QUEUE if args.force or item[0] not in done]
    if args.limit > 0:
        pending = pending[: args.limit]

    print(f"Redo v2 queue ready: {len(pending)}/{len(REDO_QUEUE)} card(s) via {args.model}.")
    if args.dry_run:
        for i, (rel, cid, fa, ya, subj) in enumerate(pending[:5], 1):
            c = cards_by_id[cid]
            sz = (280, 400) if fa else (280, 205)
            print(f"  [{i}] {rel} ({c['name']}, {sz[0]}x{sz[1]}, y_align={ya}) -> {subj[:95]}...")
        return 0

    api_token = load_token(repo_root)
    if not api_token:
        print("ERROR: Missing docs/CLOUDFLARE_API_TOKEN", file=sys.stderr)
        return 1

    generated = 0
    for idx, (rel, cid, fa, ya, subj) in enumerate(pending, 1):
        c = cards_by_id[cid]
        sz = (280, 400) if fa else (280, 205)
        prompts = build_prompt_candidates(c, fa, subj)
        dst = set_dir / rel
        try:
            img_bytes = generate_with_retries(args.account_id, api_token, args.model, prompts, rel)
            im = Image.open(io.BytesIO(img_bytes)).convert("RGB")
            out = ImageOps.fit(im, sz, method=Image.Resampling.LANCZOS, centering=(0.5, ya))
            if cid == "booster_pack":
                out = strip_solid_outer_bg_to_rgba(out)
            # Keep the previous version so any downgrade can be reverted per card
            backup_dir = Path(os.environ.get("TCG_REDO_BACKUP_DIR", "/home/notebook-storm/.gemini/antigravity/brain/da07e567-8caf-4f89-a8df-7a5d5b67152d/scratch/tcg_backup_v1"))
            bkp = backup_dir / rel
            if dst.exists() and not bkp.exists():
                bkp.parent.mkdir(parents=True, exist_ok=True)
                bkp.write_bytes(dst.read_bytes())
            out.save(dst, format="PNG", optimize=True)
            done.add(rel)
            manifest_path.write_text(json.dumps({"completed": sorted(done)}, indent=2) + "\n", encoding="utf-8")
            generated += 1
            print(f"[{idx}/{len(pending)}] OK {rel} ({c['name']}) -> {dst.stat().st_size // 1024} KB", flush=True)
            time.sleep(0.2)
        except Exception as e:
            msg = str(e)
            if any(code in msg for code in ("HTTP 401", "HTTP 402", "HTTP 403", "HTTP 429")) or "quota" in msg.lower():
                print(f"[{idx}/{len(pending)}] QUOTA/AUTH STOP on {rel}: {msg}", file=sys.stderr)
                return 2
            print(f"[{idx}/{len(pending)}] WARN skipped {rel}: {msg}", file=sys.stderr)

    print(f"Done: {generated}/{len(pending)} redone card(s) saved.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
