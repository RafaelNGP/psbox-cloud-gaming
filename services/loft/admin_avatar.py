"""Render a frontal Loft portrait from the synced avatar configuration."""
from functools import lru_cache
from io import BytesIO
from pathlib import Path
import re

from PIL import Image

SPRITES = Path(__file__).parent / "admin-assets" / "sprites"


def tint(pixel, target, mode):
    r, g, b, a = pixel
    if a <= 18:
        return (0, 0, 0, 0)
    if mode == "none" or (mode == "skin" and not (r > b + 22 and r > g + 8)):
        return pixel
    if mode == "eye" and not (b > r + 20 and b > g + 8):
        return pixel
    luma = 0.299 * r + 0.587 * g + 0.114 * b
    if luma < 44 or (mode == "full" and min(r, g, b) > 224):
        return pixel
    scale = luma / {"skin": 182.512, "eye": 108.712, "full": 175}[mode]
    if scale > 1.05:
        mix = min(0.45, (scale - 1) * 1.4)
        return (*(round(value * (1 - mix) + 255 * mix) for value in target), a)
    if scale < 0.92:
        scale *= 0.92
    return (*(min(255, round(value * scale)) for value in target), a)


@lru_cache(maxsize=96)
def sprite(name):
    path = SPRITES / (name + "_f_idle.png")
    if not path.is_file():
        return None
    with Image.open(path) as image:
        return image.convert("RGBA")


@lru_cache(maxsize=128)
def render(layers):
    image = Image.new("RGBA", (64, 64))
    for name, color, mode, clip in layers:
        source = sprite(name)
        if source is None or source.size != image.size:
            continue
        target = tuple((color >> shift) & 255 for shift in (0, 8, 16))
        layer = Image.new("RGBA", source.size)
        layer.putdata([(0, 0, 0, 0) if index < clip * 64 else tint(pixel, target, mode)
                       for index, pixel in enumerate(source.get_flattened_data())])
        image.alpha_composite(layer)
    out = BytesIO()
    image.save(out, format="PNG", compress_level=3)
    return out.getvalue()


def portrait(config):
    layers = []
    hair_clip = 18 if config.get("accessoryStyle") == "cap" else 0
    for prefix, field, suffix, color_field, mode, clip in (
        ("hair_", "hairStyle", "_back", "hairColor", "full", hair_clip),
        ("base", None, "", "skinColor", "skin", 0),
        ("eyes_", "eyeStyle", "", "eyeColor", "eye", 0),
        ("mouth_", "mouthStyle", "", None, "none", 0),
        ("pants_", "pantsStyle", "", "pantsColor", "full", 0),
        ("shoes_", "shoeStyle", "", "shoeColor", "full", 0),
        ("outfit_", "outfitStyle", "", "outfitColor", "full", 0),
        ("hair_", "hairStyle", "_front", "hairColor", "full", hair_clip),
        ("acc_", "accessoryStyle", "", "accessoryColor",
         "eye" if config.get("accessoryStyle") == "headset" else "full", 0),
    ):
        style = config.get(field) if field else ""
        if field and (not isinstance(style, str) or style in ("none", "bald")
                      or not re.fullmatch(r"[a-z0-9_]{1,32}", style)):
            continue
        color = config.get(color_field, 0)
        layers.append(("chibi_" + prefix + style + suffix, color if isinstance(color, int) else 0, mode, clip))
    return render(tuple(layers))
