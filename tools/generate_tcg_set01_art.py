#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Batch generator for PSBox TCG Set #01 ("Crônicas do Reino") card illustrations
using Cloudflare Workers AI REST API (@cf/black-forest-labs/flux-1-schnell or
@cf/leonardo/lucid-origin) in Pokémon TCG / TCG Card Shop Simulator cartoon style.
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

# Curated AI artworks already verified in-game
ALREADY_AI_GENERATED = {
    "fullart/s01_001.png",
    "fullart/s01_002.png",
    "fullart/s01_003.png",
    "fullart/s01_004.png",
    "fullart/s01_005.png",
    "fullart/s01_006.png",
    "cards/s01_001.png",
    "cards/s01_038.png",
    "cards/s01_096.png",
    "cards/s01_097.png",
    "cards/s01_098.png",
}

ELEMENT_SCENERY = {
    "fire": "glowing volcanic peaks, warm orange-red flames and golden sparks",
    "frost": "sparkling cyan glacier crystals, snowy peaks and northern aurora sky",
    "nature": "sunlit enchanted emerald forest, mossy ancient trees and glowing green fireflies",
    "light": "radiant golden dawn clouds, floating white-marble temple spires and sunbeams",
    "shadow": "mystical royal-purple twilight sky, giant crescent moon and gothic stone arches",
}

KIND_FALLBACK_SUBJECT = {
    "creature": "heroic fantasy guardian creature",
    "spell": "swirling magical arcane energy spell burst",
    "equipment": "legendary enchanted medieval relic item on a stone pedestal",
    "field": "epic panoramic fantasy sanctuary landscape",
    "trap": "glowing arcane rune magic ward circle bursting with energy",
    "energy": "minimalist glowing elemental emblem inside a radiant circle",
}

# Exact English visual subject per card (positive-only phrasing for Flux, zero negative-token priming)
CARD_SUBJECTS = {
    "s01_001": "charismatic crimson-and-gold ancient fire dragon roaring with bright stylized flames",
    "s01_002": "majestic sapphire-and-cyan ice sea-serpent leviathan leaping from crashing icy waves",
    "s01_003": "towering friendly mossy forest guardian stag-colossus with glowing emerald crystal antlers",
    "s01_004": "radiant golden valkyrie archangel knight with giant white-gold feathered wings and shining sun spear",
    "s01_005": "regal obsidian-armored shadow overlord knight wielding a glowing purple crescent greatsword and dark crown",
    "s01_006": "blazing golden-crimson mythical fire phoenix bird soaring with trailing ember feathers",
    "s01_007": "wise bearded blue frost wizard in royal robes holding a glowing cyan ice crystal staff",
    "s01_008": "friendly ancient giant oak-tree guardian golem covered in emerald moss and leaves with glowing green eyes",
    "s01_009": "spirited solar valkyrie angel knight diving from golden clouds with a shining sun shield and spear",
    "s01_010": "hooded undead lich sorcerer king in royal purple robes raising a glowing violet crystal staff",
    "s01_011": "hearty bearded dwarf forge-master blacksmith slamming a glowing magma rune hammer onto an anvil",
    "s01_012": "noble frost knight in gleaming ice-crystal plate armor wielding a frozen broadsword",
    "s01_013": "wise elven forest druid in leaf-trimmed robes channeling green moon magic from a wooden antler staff",
    "s01_014": "benevolent high cleric sage in white-and-gold vestments casting a warm golden healing halo",
    "s01_015": "agile hooded shadow ninja scout leaping across moonlit rooftops with twin glowing purple blades",
    "s01_016": "valiant ash knight warrior in dark steel and crimson cape swinging a blazing flame broadsword",
    "s01_017": "energetic tower pyromancer fire mage in red robes hurling swirling fireballs from both hands",
    "s01_018": "cute fierce fiery red-and-yellow fire salamander lizard monster wreathed in stylized cartoon flames",
    "s01_019": "mighty red-cloaked mountain berserker warrior roaring while dual-wielding glowing magma battleaxes",
    "s01_020": "fierce stylized two-headed volcanic fire wolf beast with glowing orange lava markings and flame mane",
    "s01_021": "swirling living blizzard ice elemental golem made of sparkling blue snow and sharp frost crystals",
    "s01_022": "viking fjord guardian warrior in fur-lined blue armor holding a round frost-rune shield and battleaxe",
    "s01_023": "graceful ocean frost mystic mage in flowing blue robes surrounded by swirling ribbons of sparkling ice water",
    "s01_024": "mighty armored white polar bear guardian wearing silver shoulder armor with glowing cyan frost runes",
    "s01_025": "noble royal cryomancer ice mage in silver-blue court attire conjuring a crown of floating ice shards",
    "s01_026": "proud forest centaur lancer warrior galloping forward with a leaf-bladed wooden spear",
    "s01_027": "sturdy friendly moss stone golem giant covered in green vines, ferns and glowing forest runes",
    "s01_028": "nimble elven forest archer ranger in green cloak drawing a glowing wooden bow on a tree branch",
    "s01_029": "majestic giant golden eagle raptor soaring through sunlit mountain clouds with shining feathers",
    "s01_030": "mighty ancient brown forest bear spirit with glowing emerald markings roaring in the woods",
    "s01_031": "noble templar knight in shining silver-and-gold armor holding a large radiant sun-cross shield",
    "s01_032": "heroic royal griffin winged lion-eagle beast rearing up proudly with golden feathers and shining beak",
    "s01_033": "serene light priestess in modest flowing white-gold robes holding a chalice of bright white sacred flame",
    "s01_034": "celestial winged sentinel guardian in golden armor hovering with a glowing halo and halberd",
    "s01_035": "heroic crown champion paladin in ornate golden plate armor raising a gleaming ceremonial greatsword",
    "s01_036": "stylish cartoon gothic midnight nobleman mage in an ornate dark purple cloak standing before a castle moon",
    "s01_037": "spooky cool floating phantom spirit in glowing violet spectral cloak and tattered hood",
    "s01_038": "mysterious void warlock sorcerer casting swirling dark purple cosmic orbs from an ancient grimoire",
    "s01_039": "imposing dark knight warrior in spiked obsidian-purple armor riding through purple mist with a dark lance",
    "s01_040": "winged obsidian stone gargoyle guardian perched on a gothic castle parapet with glowing magenta eyes",
    "s01_041": "energetic young fire scout adventurer in a red scarf sprinting ahead holding two bright burning torches",
    "s01_042": "alert young glacial ranger scout in cozy blue winter furs holding an ice-tipped spear on snowy rocks",
    "s01_043": "focused elven archer ranger in green tunic aiming a glowing emerald arrow among forest leaves",
    "s01_044": "courageous young sun paladin knight in white-and-gold armor raising a radiant sun-crested shield and sword",
    "s01_045": "clever hooded guild scout in dark cloak peeking from moonlit alley shadows with a grappling hook",
    "s01_046": "stout battle dwarf blacksmith in leather apron holding a glowing forged sword and heavy warhammer",
    "s01_047": "magical crystal-water elemental spirit made of sparkling clear water waves and floating lily blossoms",
    "s01_048": "agile young treetop scout adventurer swinging across giant sunny forest branches on a vine",
    "s01_049": "cheerful martial-arts temple monk in saffron-and-white robes striking a dynamic glowing golden palm stance",
    "s01_050": "quirky night alchemist in goggles and purple coat holding a bubbling glowing violet potion flask",
    "s01_051": "cheeky playful green fantasy goblin explorer grinning while holding a wooden shield and a burning torch",
    "s01_052": "cute studious young ice mage apprentice in oversized blue wizard hat juggling tiny floating snowflakes",
    "s01_053": "sleek loyal emerald-eyed timber wolf beast standing alert on a mossy forest rock",
    "s01_054": "cute determined young royal squire in slightly oversized silver helmet holding a short sword and blue shield",
    "s01_055": "clever cartoon tavern rogue adventurer in leather vest flipping a shiny gold coin",
    "s01_056": "cute mischievous tiny red ember dragonling creature with wings juggling bright fire sparks",
    "s01_057": "adorable brave armored emperor penguin squire wearing a tiny steel helmet and holding an ice shield",
    "s01_058": "cute glowing green forest dewdrop fairy sprite with butterfly wings sitting on a giant emerald leaf",
    "s01_059": "cheerful temple light mage in white-and-gold robes holding up a magical glowing golden starlight lantern",
    "s01_060": "cute spooky giant purple cavern bat monster swooping with glowing yellow eyes and sonic rings",
    "s01_061": "swirling ribbon of bright orange-gold fire mana leaping from a brazier to empower a knight sword",
    "s01_062": "graceful stream of sparkling cyan water and frost mana flowing between two glowing ice crystals",
    "s01_063": "magical glowing emerald sprout bursting from mossy soil with swirling golden-green mana orbs",
    "s01_064": "warm radiant beam of golden-white healing sunlight and sparkles descending from parted clouds",
    "s01_065": "swirling vortex of violet-and-magenta shadow mana siphoning glowing energy orbs through the air",
    "s01_066": "giant dynamic blazing orange-and-yellow fireball meteor hurtling forward with stylized flame trails",
    "s01_067": "dazzling arcane beam of cyan freezing ice magic encasing a rock pillar in sparkling blue glacier crystal",
    "s01_068": "roaring emerald-green primal beast spirit aura surging upward with wild forest leaves and power",
    "s01_069": "glowing golden lantern shrine releasing a flock of radiant white light doves and sparkles",
    "s01_070": "spectral purple phantom claw magic spell bursting with violet lightning and dark wisps",
    "s01_071": "dramatic shower of multiple glowing volcanic fire meteors raining down from a fiery sky",
    "s01_072": "levitating open magical frost spellbook projecting glowing cyan arcane constellations and runes",
    "s01_073": "enchanted forest glade erupting with giant glowing green magical roots, blossoms and nature spirits",
    "s01_074": "colossal pillar of golden solar light striking down from a radiant sun sigil in the clouds",
    "s01_075": "glowing purple spirit magic circle on stone floor raising spectral violet knight armor",
    "s01_076": "gleaming dragon-forged spear weapon with a blazing magma-orange blade surrounded by fire sparks, close-up view",
    "s01_077": "ornate enchanted halberd polearm sculpted from translucent glowing cyan glacier ice crystal, close-up view",
    "s01_078": "legendary elven longbow carved from living golden wood with a glowing emerald energy bowstring, close-up view",
    "s01_079": "heroic paladin warhammer of dawn in gold and silver radiating bright holy sunbeams, close-up view",
    "s01_080": "legendary enchanted glowing violet crystal hero sword standing vertically in an ancient moonlit stone altar",
    "s01_081": "armored cloak crafted from glossy crimson dragon scales glowing with warm ember rim-light, close-up view",
    "s01_082": "gleaming breastplate armor forged from enchanted diamond-blue eternal ice crystals, close-up view",
    "s01_083": "sturdy enchanted medieval oak-wood shield reinforced with gold trim and living green leaves, close-up view",
    "s01_084": "shining golden winged paladin guardian helmet with radiant light sparkles on a stone pedestal, close-up view",
    "s01_085": "billowing mystical hooded cloak of midnight purple twilight dissolving into starry violet mist, close-up view",
    "s01_086": "cozy grand underground dwarven volcano forge hall with glowing lava channels, giant anvils and golden sparks, wide scenic landscape",
    "s01_087": "majestic towering citadel castle made of shining blue glacier spires under northern aurora lights, wide scenic landscape",
    "s01_088": "majestic ancient enchanted forest sanctuary with giant glowing world-trees and crystal waterfalls, wide scenic landscape",
    "s01_089": "grand sunlit gothic cathedral of dawn with stained-glass sunbeams and floating golden motes, wide scenic landscape",
    "s01_090": "ancient underground twilight temple cavern lit by glowing purple crystal lanterns and moonbeams, wide scenic landscape",
    "s01_091": "glowing fiery orange magic rune circle on dungeon flagstones erupting upward in a pillar of cartoon flames",
    "s01_092": "floating crystalline hexagonal ice mirror shield reflecting a bright beam in a burst of frost shards",
    "s01_093": "magical emerald-green thorny bramble vines bursting dynamically out of forest floor leaves with sparkles",
    "s01_094": "dazzling translucent golden hexagonal magic barrier dome deflecting dark projectiles with star bursts",
    "s01_095": "swirling purple twilight portal opening on cobblestones with glowing violet energy blades springing out",
    "s01_096": "Minimalist clean digital anime illustration filling the entire canvas, smooth warm orange-red radial glow background with a single clean bold dark-outlined cartoon flame emblem centered inside a glowing golden circle ring, tiny floating sparks",
    "s01_097": "Minimalist clean digital anime illustration filling the entire canvas, smooth sky-blue radial glow background with a single clean bold dark-outlined cartoon ice crystal emblem centered inside a glowing cyan circle ring, tiny floating sparks",
    "s01_098": "Minimalist clean digital anime illustration filling the entire canvas, smooth emerald-green radial glow background with a single clean bold dark-outlined cartoon leaf emblem centered inside a glowing green circle ring, tiny floating sparks",
    "s01_099": "Minimalist clean digital anime illustration filling the entire canvas, smooth warm golden-yellow radial glow background with a single clean bold dark-outlined cartoon 4-point star sunburst emblem centered inside a glowing golden circle ring, tiny floating light sparkles",
    "s01_100": "Minimalist clean digital anime illustration filling the entire canvas, smooth deep royal-purple radial glow background with a single clean bold dark-outlined cartoon violet crescent moon emblem centered inside a glowing purple circle ring, tiny floating starlight sparkles",
}


def build_prompt_candidates(card: dict, full_art: bool) -> list[str]:
    cid = card["id"]
    elem = card.get("element", "fire")
    kind = card.get("kind", "creature")
    scenery = ELEMENT_SCENERY.get(elem, ELEMENT_SCENERY["fire"])

    if kind == "energy":
        return [
            CARD_SUBJECTS[cid],
            f"Minimalist clean digital illustration filling the entire canvas, smooth vibrant {elem} radial gradient glow with a single clean bold cartoon elemental icon centered inside a glowing ring",
        ]

    subj = CARD_SUBJECTS.get(cid, f"cartoon fantasy {kind}")
    framing = (
        "seamless vertical panoramic full-canvas scene from top edge to bottom edge, "
        if full_art
        else "centered dynamic portrait scene filling the entire canvas from edge to edge, "
    )
    primary = (
        "Vibrant colorful anime cartoon digital illustration in modern monster-collector RPG style, "
        "bold clean dark ink outlines, expressive cel-shaded colors, glossy highlights, "
        f"{framing}{subj}, surrounded by {scenery}."
    )[:1950]

    fallback_1 = (
        "Cheerful family-friendly colorful cartoon fantasy illustration, bold clean dark outlines, "
        f"cel-shaded vibrant colors, {framing}a magical {elem} {KIND_FALLBACK_SUBJECT.get(kind, 'character')}, "
        f"surrounded by {scenery}."
    )[:1950]

    fallback_2 = (
        "Cute vibrant cel-shaded anime fantasy landscape and magical emblem illustration, "
        f"bright {elem} elemental magic sparkles and crystals, {scenery}."
    )[:1950]

    return [primary, fallback_1, fallback_2]


def call_cloudflare_ai(account_id: str, api_token: str, model: str, prompt: str, size: tuple[int, int]) -> bytes:
    url = f"https://api.cloudflare.com/client/v4/accounts/{account_id}/ai/run/{model}"
    if "flux-1-schnell" in model:
        payload = {"prompt": prompt, "steps": 6}
    else:
        w, h = (768, 1120) if size[1] > size[0] else (1120, 768)
        payload = {"prompt": prompt, "width": w, "height": h, "steps": 20}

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
                raise RuntimeError(f"Unexpected JSON response keys: {list(body.keys())}")
            return base64.b64decode(b64)
        return raw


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


def generate_with_retries(
    account_id: str,
    api_token: str,
    model: str,
    prompts: list[str],
    size: tuple[int, int],
    rel: str,
) -> bytes:
    last_err: Exception | None = None
    for p_idx, prompt in enumerate(prompts):
        for attempt in range(3):
            try:
                return call_cloudflare_ai(account_id, api_token, model, prompt, size)
            except urllib.error.HTTPError as e:
                err_body = e.read().decode("utf-8", errors="replace")
                last_err = RuntimeError(f"HTTP {e.code}: {err_body[:300]}")
                # Safety classifier false positive (HTTP 400 code 8007 / 3030) -> switch to cleaner fallback prompt
                if e.code == 400 and ("8007" in err_body or "NSFW" in err_body or "safety" in err_body.lower()):
                    print(
                        f"  [retry] {rel} hit safety filter on prompt tier {p_idx + 1}; switching to cleaner fallback...",
                        flush=True,
                    )
                    break
                # Transient gateway/server error -> backoff and retry same prompt
                if e.code in (500, 502, 503, 504, 520, 522, 524) and attempt < 2:
                    time.sleep(2.0 * (attempt + 1))
                    continue
                # Auth or quota errors (401, 402, 403, 429) -> fatal, bubble up immediately
                raise last_err from None
            except (urllib.error.URLError, TimeoutError) as e:
                last_err = e
                if attempt < 2:
                    time.sleep(2.0 * (attempt + 1))
                    continue
                raise
    assert last_err is not None
    raise last_err


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    set_dir = repo_root / "assets" / "loft" / "tcg" / "set01"
    cards_json = set_dir / "cards.json"
    manifest_path = set_dir / ".ai_art_manifest.json"

    ap = argparse.ArgumentParser(description="Generate PSBox TCG Set #01 cartoon art via Cloudflare Workers AI.")
    ap.add_argument("--account-id", default=os.environ.get("CLOUDFLARE_ACCOUNT_ID", DEFAULT_ACCOUNT_ID))
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--limit", type=int, default=0, help="Max images to generate in this run (0 = all remaining)")
    ap.add_argument("--force", action="store_true", help="Regenerate even already AI-generated files")
    ap.add_argument("--dry-run", action="store_true", help="Print planned queue and sample prompts without calling API")
    args = ap.parse_args()

    cards = json.loads(cards_json.read_text(encoding="utf-8"))["cards"]
    done_set = set(ALREADY_AI_GENERATED)
    if manifest_path.exists() and not args.force:
        try:
            done_set.update(json.loads(manifest_path.read_text(encoding="utf-8")).get("completed", []))
        except Exception:
            pass

    starter_and_high = {
        "s01_002", "s01_003", "s01_004", "s01_005",
        "s01_006", "s01_007", "s01_008", "s01_009", "s01_010",
        "s01_011", "s01_012", "s01_013", "s01_014", "s01_015",
        "s01_016", "s01_031", "s01_041", "s01_044", "s01_051",
        "s01_054", "s01_059", "s01_061", "s01_064", "s01_066",
        "s01_076", "s01_080", "s01_083", "s01_084", "s01_086",
        "s01_091", "s01_092", "s01_093", "s01_094",
    }

    tasks = []
    for c in cards:
        if c.get("hasFullArt") and c["kind"] != "energy":
            rel = f"fullart/{c['id']}.png"
            if args.force or rel not in done_set:
                tasks.append((0, rel, c, True, (280, 400)))
    for c in cards:
        if c["kind"] == "energy":
            rel = f"cards/{c['id']}.png"
            if args.force or rel not in done_set:
                tasks.append((1, rel, c, False, (280, 400)))
    for c in cards:
        if c["kind"] != "energy":
            rel = f"cards/{c['id']}.png"
            if args.force or rel not in done_set:
                prio = 2 if c["id"] in starter_and_high else 3
                tasks.append((prio, rel, c, False, (256, 176)))

    tasks.sort(key=lambda x: (x[0], x[1]))
    if args.limit > 0:
        tasks = tasks[: args.limit]

    print(f"Queue ready: {len(tasks)} image(s) to generate via {args.model}.")
    if args.dry_run:
        for i, (_, rel, c, fa, sz) in enumerate(tasks[:6], 1):
            print(f"  [{i}] {rel} ({sz[0]}x{sz[1]}) -> {build_prompt_candidates(c, fa)[0]}")
        return 0

    api_token = load_token(repo_root)
    if not api_token:
        print("ERROR: Set CLOUDFLARE_API_TOKEN or place token in docs/CLOUDFLARE_API_TOKEN.", file=sys.stderr)
        return 1

    generated = 0
    skipped = 0
    for idx, (_, rel, c, fa, sz) in enumerate(tasks, 1):
        prompts = build_prompt_candidates(c, fa)
        dst = set_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        try:
            img_bytes = generate_with_retries(args.account_id, api_token, args.model, prompts, sz, rel)
            im = Image.open(io.BytesIO(img_bytes)).convert("RGB")
            out = ImageOps.fit(im, sz, method=Image.Resampling.LANCZOS)
            out.save(dst, format="PNG", optimize=True)
            done_set.add(rel)
            manifest_path.write_text(
                json.dumps({"completed": sorted(done_set)}, indent=2) + "\n",
                encoding="utf-8",
            )
            generated += 1
            print(f"[{idx}/{len(tasks)}] OK {rel} ({c['name']}) -> {dst.stat().st_size // 1024} KB", flush=True)
            time.sleep(0.2)
        except Exception as e:
            msg = str(e)
            if any(code in msg for code in ("HTTP 401", "HTTP 402", "HTTP 403", "HTTP 429")) or "quota" in msg.lower():
                print(f"[{idx}/{len(tasks)}] FATAL AUTH/QUOTA on {rel}: {msg}", file=sys.stderr)
                break
            skipped += 1
            print(f"[{idx}/{len(tasks)}] WARN skipped {rel} after retries: {msg}", file=sys.stderr)
            continue

    print(f"Done: {generated}/{len(tasks)} illustration(s) saved ({skipped} skipped).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
