#!/usr/bin/env python3
"""Generate pixel-art 'hold', 'eat', 'sit_hold', and 'sit_eat' poses for the
64x64 modular chibi base body and all 6 outfits (tee, hoodie, jacket, cyber,
dress, kimono) across front (f), side (s), and back (b) views.

All generated sprites preserve exact SkinMask / FullTint color conventions so
they work with ANY custom skin tone and ANY custom outfit color.
"""

from pathlib import Path
from PIL import Image
import numpy as np

ROOT = Path(__file__).resolve().parent.parent
AV_DIR = ROOT / "assets" / "loft" / "sprites" / "avatar"
BASE_DIR = AV_DIR / "base"
OUTFIT_DIR = AV_DIR / "outfits"

INK_SKIN = (24, 15, 13, 255)
INK_CLOTH = (24, 22, 26, 255)

SKIN_HI = (252, 191, 149, 255)
SKIN_MID = (248, 182, 140, 255)
SKIN_SH = (216, 154, 118, 255)

# Neutral greyscales matching FullTint (baseLuma=175, white>224 preserved)
OUTFIT_PALETTES = {
    "tee":    {"hi": (200, 200, 200, 255), "mid": (178, 178, 178, 255), "sh": (132, 132, 132, 255), "cuff": (248, 248, 250, 255), "ink": INK_CLOTH},
    "dress":  {"hi": (212, 212, 212, 255), "mid": (184, 184, 184, 255), "sh": (134, 134, 134, 255), "cuff": (246, 246, 248, 255), "ink": INK_CLOTH},
    "hoodie": {"hi": (196, 200, 208, 255), "mid": (176, 180, 188, 255), "sh": (136, 140, 150, 255), "cuff": (126, 130, 140, 255), "ink": INK_SKIN},
    "jacket": {"hi": (196, 196, 196, 255), "mid": (174, 174, 174, 255), "sh": (112, 112, 112, 255), "cuff": (244, 244, 248, 255), "ink": INK_CLOTH},
    "cyber":  {"hi": (204, 204, 204, 255), "mid": (166, 166, 166, 255), "sh": (92, 92, 92, 255),    "cuff": (78, 78, 78, 255),    "ink": INK_CLOTH},
    "kimono": {"hi": (210, 210, 210, 255), "mid": (184, 184, 184, 255), "sh": (136, 136, 136, 255), "cuff": (118, 118, 118, 255), "ink": INK_CLOTH},
}

# ---------------------------------------------------------------------------
# Hand-crafted 64x64 arm pixel layouts (interior pixels, plus optional inner
# crease pixels). Outer 1px outline is added cleanly around exterior edges!
#
# Pixel tags:
#   'h' = hand (bare skin; always exposed even with long sleeves!)
#   'f' = forearm (covered by long sleeves; bare on short sleeves tee/dress)
#   'u' = upper arm / shoulder (covered by ALL sleeves)
#   'c' = wrist cuff (last sleeve row right next to hand on long sleeves)
#   'k' = extra wide kimono drape hanging below arm
#   'x' = crisp dark inner crease / elbow fold
# ---------------------------------------------------------------------------

# Front / Back active right arm (x >= 36)
ARM_F_HOLD = {
    # Shoulder / upper arm
    (38, 33): "u", (39, 33): "u",
    (38, 34): "u", (39, 34): "u", (40, 34): "u",
    (39, 35): "u", (40, 35): "u",
    # Bent elbow + forearm extending slightly out-forward
    (39, 36): "f", (40, 36): "f", (41, 36): "c",
    (39, 37): "f", (40, 37): "c", (41, 37): "c",
    (40, 38): "c",
    # Cupped chibi hand (center ~42.0, 37.5)
    (42, 36): "h",
    (42, 37): "h", (43, 37): "h",
    (41, 38): "h", (42, 38): "h", (43, 38): "h",
    (41, 39): "h", (42, 39): "h",
    # Kimono extra drape under elbow
    (39, 38): "k", (39, 39): "k", (40, 39): "k", (40, 40): "k",
    # Inner arm/torso crease
    (38, 36): "x", (38, 37): "x",
}

ARM_F_EAT = {
    # Raised hand right in front of chin/mouth (mouth_f center is 31.5, 28.5)
    # Hand center ~(38.5, 31.5) — clear bent-elbow V silhouette!
    (38, 30): "h", (39, 30): "h",
    (37, 31): "h", (38, 31): "h", (39, 31): "h", (40, 31): "h",
    (38, 32): "h", (39, 32): "h", (40, 32): "h",
    # Wrist cuff + forearm angling down-out to bent elbow
    (39, 33): "c", (40, 33): "c", (41, 33): "c",
    (40, 34): "f", (41, 34): "f", (42, 34): "f",
    (40, 35): "f", (41, 35): "f", (42, 35): "f",
    # Shoulder + upper arm connecting torso to elbow
    (38, 34): "u",
    (38, 35): "u", (39, 35): "u",
    (38, 36): "u", (39, 36): "u", (40, 36): "u", (41, 36): "u",
    # Kimono sleeve graceful hanging drape beneath lifted elbow
    (39, 37): "k", (40, 37): "k", (41, 37): "k",
    (39, 38): "k", (40, 38): "k", (41, 38): "k",
    (40, 39): "k",
    # Connected V-notch inner elbow crease (meets upper outline at y=33, x=38..39)
    (38, 33): "x", (39, 34): "x",
}

# Side-left active front arm (x <= 26; flipped horizontally in renderer for Facing::Right!)
ARM_S_HOLD = {
    # Shoulder / upper arm
    (25, 33): "u",
    (24, 34): "u", (25, 34): "u",
    (23, 35): "u", (24, 35): "u", (25, 35): "u",
    # Forearm reaching forward in front of chest
    (22, 35): "f", (22, 36): "f", (23, 36): "f", (24, 36): "f",
    (21, 36): "c", (21, 37): "c", (22, 37): "c", (23, 37): "f",
    # Cupped outstretched hand (center ~20.0, 36.5)
    (19, 35): "h", (20, 35): "h",
    (19, 36): "h", (20, 36): "h",
    (19, 37): "h", (20, 37): "h",
    (20, 38): "h", (21, 38): "h",
    # Kimono wide drape hanging below forward arm
    (22, 38): "k", (23, 38): "k", (24, 38): "k",
    (23, 39): "k", (24, 39): "k",
}

ARM_S_EAT = {
    # Raised hand right in front of mouth_s (mouth_s at x=27..30, y=28..29; face edge x=24..25)
    # Hand center ~(21.5, 30.5)
    (21, 29): "h", (22, 29): "h",
    (20, 30): "h", (21, 30): "h", (22, 30): "h", (23, 30): "h",
    (20, 31): "h", (21, 31): "h", (22, 31): "h",
    # Wrist cuff + vertical/angled forearm rising from bent elbow
    (20, 32): "c", (21, 32): "c", (22, 32): "c",
    (20, 33): "f", (21, 33): "f", (22, 33): "f",
    (20, 34): "f", (21, 34): "f", (22, 34): "f",
    (21, 35): "f", (22, 35): "f",
    # Shoulder + upper arm connecting torso to elbow
    (24, 33): "u", (25, 33): "u",
    (24, 34): "u", (25, 34): "u",
    (23, 35): "u", (24, 35): "u", (25, 35): "u",
    (22, 36): "u", (23, 36): "u", (24, 36): "u",
    # Kimono drape beneath raised elbow
    (22, 37): "k", (23, 37): "k", (24, 37): "k",
    (23, 38): "k", (24, 38): "k",
    # Inner elbow crease separating shoulder from raised forearm
    (23, 33): "x", (23, 34): "x",
}

# Back-view (Facing::Up) subtle screen-LEFT arm poses (anatomically the SAME left arm as
# screen-right on Front view!). Keeps movement intentionally understated & natural from behind:
# - b_hold: left forearm gently angled forward/slightly higher so drink peeks subtly behind left hip
# - b_eat : left elbow subtly bends out & up as arm lifts forward toward the mouth on the far side
ARM_B_HOLD = {
    # Shoulder / upper arm on screen-LEFT (x <= 25)
    (24, 33): "u", (25, 33): "u",
    (23, 34): "u", (24, 34): "u", (25, 34): "u",
    (23, 35): "u", (24, 35): "u",
    # Subtle forward-curled forearm (2px higher than slack idle arm y=42..43)
    (22, 36): "f", (23, 36): "f", (24, 36): "f",
    (21, 37): "f", (22, 37): "f", (23, 37): "f",
    (21, 38): "c", (22, 38): "c", (23, 38): "c",
    # Subtle curled hand at wrist (drink tucks behind body right at x~23, y~39)
    (21, 39): "h", (22, 39): "h", (23, 39): "h",
    (22, 40): "h", (23, 40): "h",
    # Kimono drape
    (22, 39): "k", (23, 39): "k", (23, 40): "k", (24, 40): "k",
    (24, 37): "x", (24, 38): "x",
}

ARM_B_EAT = {
    # Subtle bent-elbow lift on screen-LEFT (arm reaches forward/up toward mouth on far side;
    # NO awkward hand poking onto the back of the head!)
    (24, 33): "u", (25, 33): "u",
    (23, 34): "u", (24, 34): "u", (25, 34): "u",
    (21, 34): "c", (22, 34): "c",
    (20, 35): "f", (21, 35): "f", (22, 35): "f", (23, 35): "u", (24, 35): "u",
    (20, 36): "f", (21, 36): "f", (22, 36): "f", (23, 36): "u",
    (21, 37): "f", (22, 37): "f",
    # Subtle upper-forearm edge tucked behind left shoulder (hand itself is forward at mouth!)
    (21, 33): "f", (22, 33): "f",
    # Kimono hanging drape beneath subtly raised left elbow
    (21, 38): "k", (22, 38): "k", (23, 38): "k",
    (22, 39): "k", (23, 39): "k",
    # Subtle inner elbow crease
    (23, 34): "x",
}

def get_arm_layout(direction: str, action: str) -> dict:
    if direction == "f":
        return ARM_F_HOLD if action == "hold" else ARM_F_EAT
    if direction == "b":
        return ARM_B_HOLD if action == "hold" else ARM_B_EAT
    return ARM_S_HOLD if action == "hold" else ARM_S_EAT


def clear_old_arm_base(arr: np.ndarray, direction: str, is_sit: bool) -> None:
    """Erase hanging active arm from chibi_base and cleanly seal torso side outline."""
    SHORTS_DARK = (46, 52, 64, 255)
    SHORTS_MID = (64, 72, 86, 255)
    if direction == "f":
        # Erase old hanging screen-RIGHT arm x >= 38
        y_end = 42 if is_sit else 45
        arr[33:y_end, 38:46] = (0, 0, 0, 0)
        if is_sit:
            # Replace the active right hand that was resting on the right lap/thigh
            # (x=33..39, y=39..43) with clean seated shorts + dark outline so there is
            # no leftover "third hand" on the knee while the right arm is lifted!
            for y in range(39, 44):
                for x in range(33, 40):
                    r, g, b, a = arr[y, x]
                    if a > 20 and int(r) > int(b) + 22 and int(r) > int(g) + 8:
                        arr[y, x] = SHORTS_MID if y <= 41 else SHORTS_DARK
            arr[42, 38] = (0, 0, 0, 0)
            arr[42, 39] = (0, 0, 0, 0)
        for y in range(33, 43):
            if arr[y, 37, 3] > 20 and arr[y, 38, 3] <= 20:
                arr[y, 38] = INK_SKIN
    else:
        # Both Side-left ('s') AND Back ('b') use the screen-LEFT arm (x <= 25)!
        y_end = 41 if is_sit else 45
        arr[33:y_end, 18:26] = (0, 0, 0, 0)
        if is_sit and direction == "s":
            # Replace resting front-left hand on thigh (x=25..29, y=38..41) with shorts/outline
            for y in range(38, 42):
                for x in range(25, 30):
                    r, g, b, a = arr[y, x]
                    if a > 20 and int(r) > int(b) + 22 and int(r) > int(g) + 8:
                        arr[y, x] = SHORTS_MID if y <= 39 else SHORTS_DARK
        for y in range(33, min(y_end, 44)):
            if arr[y, 26, 3] > 20 and arr[y, 25, 3] <= 20:
                arr[y, 25] = INK_SKIN


def clear_old_arm_outfit(arr: np.ndarray, style: str, direction: str, is_sit: bool) -> None:
    """Erase hanging active sleeve from outfit sprite without harming torso, collar, or skirt."""
    if direction == "f":
        if style == "dress":
            y_start, y_end = 32, 38  # Preserve flared skirt (y >= 38)!
        elif style == "cyber":
            y_start, y_end = 33, (44 if is_sit else 42)  # Preserve high collar (y <= 32)!
        elif style == "kimono":
            y_start, y_end = 32, (44 if is_sit else 41)  # Preserve lower kimono robe!
        else:
            y_start, y_end = 32, 44
        x_cut = 39 if style == "kimono" else 38
        arr[y_start:y_end, x_cut:46] = (0, 0, 0, 0)
        if is_sit and style == "kimono":
            arr[40:45, 40:46] = (0, 0, 0, 0)
        ink = OUTFIT_PALETTES[style]["ink"]
        for y in range(y_start, min(y_end, 43)):
            if arr[y, x_cut - 1, 3] > 20:
                r, g, b, _ = arr[y, x_cut - 1]
                if max(int(r), int(g), int(b)) >= 50:
                    arr[y, x_cut] = ink
    else:
        # Both Side-left ('s') AND Back ('b') clear screen-LEFT sleeve (x <= 25)!
        if style == "dress":
            y_start, y_end = 32, 38  # Preserve skirt!
        elif style == "cyber":
            y_start, y_end = 33, (44 if (direction == "b" and is_sit) else 41)  # Preserve high collar!
        elif style == "kimono":
            y_start, y_end = 32, (44 if (direction == "b" and is_sit) else 41)  # Preserve lower robe!
        else:
            y_start, y_end = 32, (42 if is_sit else 44)
        x_cut = 24 if (direction == "b" and style == "kimono") else 25
        arr[y_start:y_end, 18:x_cut + 1] = (0, 0, 0, 0)
        if direction == "b" and is_sit and style == "kimono":
            arr[40:45, 18:24] = (0, 0, 0, 0)
        ink = OUTFIT_PALETTES[style]["ink"]
        for y in range(y_start, min(y_end, 43)):
            if arr[y, x_cut + 1, 3] > 20:
                r, g, b, _ = arr[y, x_cut + 1]
                if max(int(r), int(g), int(b)) >= 50:
                    arr[y, x_cut] = ink


def paint_region_with_outline(arr: np.ndarray,
                              pixels: dict,
                              color_fn,
                              ink: tuple,
                              crease_coords: set,
                              overwrite_outline_only_if_empty: bool = False) -> None:
    """Paint shaded interior pixels + crisp 1px dark outline on 4-neighbors."""
    if not pixels:
        return
    # 1. Paint outer 1px ink border around every interior pixel (into transparent or arm-adjacent cells)
    for (x, y) in pixels:
        for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            nx, ny = x + dx, y + dy
            if (nx, ny) in pixels or (nx, ny) in crease_coords:
                continue
            if 0 <= nx < 64 and 0 <= ny < 64:
                if overwrite_outline_only_if_empty:
                    if arr[ny, nx, 3] <= 20:
                        arr[ny, nx] = ink
                else:
                    # Do not clobber existing face/body interior unless transparent or already dark outline
                    if arr[ny, nx, 3] <= 20:
                        arr[ny, nx] = ink
    # 2. Paint shaded interior pixels
    for (x, y), tag in pixels.items():
        if 0 <= x < 64 and 0 <= y < 64:
            arr[y, x] = color_fn(x, y, tag)
    # 3. Paint crisp dark inner creases
    for (x, y) in crease_coords:
        if 0 <= x < 64 and 0 <= y < 64:
            arr[y, x] = ink


def build_base_pose(direction: str, base_pose: str, action: str) -> Image.Image:
    is_sit = (base_pose == "sit")
    src = Image.open(BASE_DIR / f"chibi_base_{direction}_{base_pose}.png").convert("RGBA")
    arr = np.array(src, dtype=np.uint8)
    clear_old_arm_base(arr, direction, is_sit)

    layout = get_arm_layout(direction, action)
    # Base body renders skin for u, f, c, h (not kimono drape 'k')
    skin_px = {pt: tag for pt, tag in layout.items() if tag in ("u", "f", "c", "h")}
    creases = {pt for pt, tag in layout.items() if tag == "x"}

    # Back view is slightly shaded; front/side have top-left highlight & bottom-edge shadow
    ys = [y for (_, y) in skin_px]
    min_y, max_y = min(ys), max(ys)

    def skin_col(x, y, tag):
        if direction == "b":
            return SKIN_SH if (y >= max_y - 1 or (x, y + 1) not in skin_px) else SKIN_MID
        if (x, y - 1) not in skin_px and tag in ("h", "u", "f"):
            return SKIN_HI
        if (x, y + 1) not in skin_px or (direction == "f" and (x + 1, y) not in skin_px and y >= max_y - 2):
            return SKIN_SH
        return SKIN_MID

    paint_region_with_outline(arr, skin_px, skin_col, INK_SKIN, creases)

    # Extra polish for 'eat' front/side: ensure clear outline separating raised hand from cheek/jaw
    if action == "eat" and direction != "b":
        for (x, y), tag in skin_px.items():
            if tag == "h":
                nx = x - 1 if direction == "f" else x + 1
                if (nx, y) not in skin_px and 0 <= nx < 64:
                    arr[y, nx] = INK_SKIN
                if (x, y - 1) not in skin_px and y - 1 >= 0:
                    arr[y - 1, x] = INK_SKIN

    return Image.fromarray(arr, "RGBA")


def build_outfit_pose(style: str, direction: str, base_pose: str, action: str) -> Image.Image:
    is_sit = (base_pose == "sit")
    src = Image.open(OUTFIT_DIR / f"chibi_outfit_{style}_{direction}_{base_pose}.png").convert("RGBA")
    arr = np.array(src, dtype=np.uint8)
    clear_old_arm_outfit(arr, style, direction, is_sit)

    layout = get_arm_layout(direction, action)
    pal = OUTFIT_PALETTES[style]
    short_sleeve = style in ("tee", "dress")

    if short_sleeve:
        # Only upper arm/shoulder 'u' is covered by short sleeve; mark its outermost edge as cuff
        sleeve_px = {pt: tag for pt, tag in layout.items() if tag == "u"}
        creases = set()
    elif style == "kimono":
        # Wide kimono sleeve covers u, f, c, and graceful hanging drape k
        sleeve_px = {pt: tag for pt, tag in layout.items() if tag in ("u", "f", "c", "k")}
        creases = {pt for pt, tag in layout.items() if tag == "x"}
    else:
        # Long fitted sleeves (hoodie, jacket, cyber) cover u, f, c (leaving hand 'h' exposed!)
        sleeve_px = {pt: tag for pt, tag in layout.items() if tag in ("u", "f", "c")}
        creases = {pt for pt, tag in layout.items() if tag == "x"}

    ys = [y for (_, y) in sleeve_px]
    min_y, max_y = min(ys), max(ys)

    def cloth_col(x, y, tag):
        if tag == "c":
            return pal["cuff"]
        if short_sleeve and style == "tee":
            # Crisp white sleeve hem only along the outer sleeve opening
            if action == "hold" and ((x, y + 1) not in sleeve_px and y >= min_y + 1):
                return pal["cuff"]
            if action == "eat":
                is_outer = ((x + 1, y) not in sleeve_px) if direction == "f" else ((x - 1, y) not in sleeve_px)
                if is_outer and y >= min_y + 1:
                    return pal["cuff"]
        if tag == "k":
            # Kimono hanging drape: soft mid-tone with deeper fold shadow at bottom
            return pal["sh"] if (x, y + 1) not in sleeve_px else pal["mid"]
        if style == "cyber" and tag == "u" and (x, y - 1) not in sleeve_px:
            return pal["hi"]
        if direction == "b":
            return pal["sh"] if (x, y + 1) not in sleeve_px else pal["mid"]
        if (x, y - 1) not in sleeve_px:
            return pal["hi"]
        if (x, y + 1) not in sleeve_px:
            return pal["sh"]
        return pal["mid"]

    paint_region_with_outline(arr, sleeve_px, cloth_col, pal["ink"], creases)

    # On long sleeves, add a crisp 1px dark sleeve-opening edge right next to the bare hand 'h'
    if not short_sleeve:
        hand_pts = {pt for pt, tag in layout.items() if tag == "h"}
        for (x, y) in list(sleeve_px.keys()):
            for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                if (x + dx, y + dy) in hand_pts and layout.get((x, y)) == "c":
                    # Keep cuff vivid; boundary between cuff and bare hand already reads cleanly
                    pass

    return Image.fromarray(arr, "RGBA")


def main() -> None:
    count = 0
    for direction in ("f", "s", "b"):
        for base_pose, suffix_prefix in (("idle", ""), ("sit", "sit_")):
            for action in ("hold", "eat"):
                out_pose = f"{suffix_prefix}{action}"
                im_base = build_base_pose(direction, base_pose, action)
                im_base.save(BASE_DIR / f"chibi_base_{direction}_{out_pose}.png")
                count += 1
                for style in OUTFIT_PALETTES:
                    im_out = build_outfit_pose(style, direction, base_pose, action)
                    im_out.save(OUTFIT_DIR / f"chibi_outfit_{style}_{direction}_{out_pose}.png")
                    count += 1
    print(f"Generated {count} hold/eat/sit_hold/sit_eat chibi sprites (front, side, subtle left-arm back).")


if __name__ == "__main__":
    main()
