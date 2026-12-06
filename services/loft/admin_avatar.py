"""Render a frontal Loft portrait from the synced avatar configuration (stdlib PNG, zero Pillow)."""
import base64
from functools import lru_cache
from pathlib import Path
import re
import struct
import zlib

SPRITES = Path(__file__).parent / "admin-assets" / "sprites"
_PNG_SIG = b"\x89PNG\r\n\x1a\n"


def _decode_png_rgba(data):
    if data[:8] != _PNG_SIG:
        raise ValueError("Invalid PNG signature")
    pos = 8
    width = height = color_type = 0
    palette = None
    trns = b""
    idat = bytearray()
    while pos < len(data):
        length, ctype = struct.unpack_from(">I4s", data, pos)
        pos += 8
        chunk = data[pos:pos + length]
        pos += length + 4
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, comp, filt, interlace = struct.unpack(">IIBBBBB", chunk)
            if bit_depth != 8 or comp != 0 or filt != 0 or interlace != 0:
                raise ValueError("Unsupported PNG format")
        elif ctype == b"PLTE":
            palette = chunk
        elif ctype == b"tRNS":
            trns = chunk
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break
    bpp = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color_type]
    stride = width * bpp
    raw = zlib.decompress(idat)
    recon = bytearray(height * stride)
    src = 0
    for y in range(height):
        ftype = raw[src]
        src += 1
        row_out = y * stride
        prev_out = (y - 1) * stride
        if ftype == 0:
            recon[row_out:row_out + stride] = raw[src:src + stride]
        elif ftype == 1:
            for x in range(stride):
                a = recon[row_out + x - bpp] if x >= bpp else 0
                recon[row_out + x] = (raw[src + x] + a) & 255
        elif ftype == 2:
            for x in range(stride):
                b = recon[prev_out + x] if y > 0 else 0
                recon[row_out + x] = (raw[src + x] + b) & 255
        elif ftype == 3:
            for x in range(stride):
                a = recon[row_out + x - bpp] if x >= bpp else 0
                b = recon[prev_out + x] if y > 0 else 0
                recon[row_out + x] = (raw[src + x] + ((a + b) >> 1)) & 255
        elif ftype == 4:
            for x in range(stride):
                a = recon[row_out + x - bpp] if x >= bpp else 0
                b = recon[prev_out + x] if y > 0 else 0
                c = recon[prev_out + x - bpp] if (y > 0 and x >= bpp) else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                recon[row_out + x] = (raw[src + x] + pr) & 255
        else:
            raise ValueError(f"Unsupported PNG filter: {ftype}")
        src += stride

    if color_type == 6:
        return (width, height), bytes(recon)
    rgba = bytearray(width * height * 4)
    out = 0
    if color_type == 2:
        tr_rgb = struct.unpack(">HHH", trns[:6]) if len(trns) >= 6 else None
        for i in range(0, len(recon), 3):
            r, g, b = recon[i], recon[i + 1], recon[i + 2]
            rgba[out:out + 4] = (r, g, b, 0 if tr_rgb == (r, g, b) else 255)
            out += 4
    elif color_type == 3:
        for idx in recon:
            p = idx * 3
            a = trns[idx] if idx < len(trns) else 255
            rgba[out:out + 4] = (palette[p], palette[p + 1], palette[p + 2], a)
            out += 4
    elif color_type == 4:
        for i in range(0, len(recon), 2):
            v = recon[i]
            rgba[out:out + 4] = (v, v, v, recon[i + 1])
            out += 4
    else:
        tr_g = struct.unpack(">H", trns[:2])[0] if len(trns) >= 2 else None
        for v in recon:
            rgba[out:out + 4] = (v, v, v, 0 if tr_g == v else 255)
            out += 4
    return (width, height), bytes(rgba)


def _encode_png_rgba(width, height, rgba):
    row_bytes = width * 4
    raw = bytearray(height * (row_bytes + 1))
    for y in range(height):
        dst = y * (row_bytes + 1)
        src = y * row_bytes
        raw[dst] = 0
        raw[dst + 1:dst + 1 + row_bytes] = rgba[src:src + row_bytes]

    def chunk(tag, payload):
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I4s", len(payload), tag) + payload + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return _PNG_SIG + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 3)) + chunk(b"IEND", b"")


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
    return _decode_png_rgba(path.read_bytes())


@lru_cache(maxsize=128)
def _active_pixels(rgba):
    return tuple(
        (offset, rgba[offset], rgba[offset + 1], rgba[offset + 2], rgba[offset + 3])
        for offset in range(0, len(rgba), 4)
        if rgba[offset + 3] > 18
    )


@lru_cache(maxsize=2048)
def render(layers):
    canvas = bytearray(64 * 64 * 4)
    for name, color, mode, clip in layers:
        loaded = sprite(name)
        if loaded is None or loaded[0] != (64, 64):
            continue
        active = _active_pixels(loaded[1])
        if not active:
            continue
        min_offset = clip * 256
        tr_c = color & 255
        tg_c = (color >> 8) & 255
        tb_c = (color >> 16) & 255
        inv_denom = 1.0 / 182.512 if mode == "skin" else (1.0 / 108.712 if mode == "eye" else 1.0 / 175.0)
        for offset, r, g, b, sa in active:
            if offset < min_offset:
                continue
            if mode == "none":
                sr, sg, sb = r, g, b
            elif mode == "skin" and not (r > b + 22 and r > g + 8):
                sr, sg, sb = r, g, b
            elif mode == "eye" and not (b > r + 20 and b > g + 8):
                sr, sg, sb = r, g, b
            else:
                luma = 0.299 * r + 0.587 * g + 0.114 * b
                if luma < 44 or (mode == "full" and r > 224 and g > 224 and b > 224):
                    sr, sg, sb = r, g, b
                else:
                    scale = luma * inv_denom
                    if scale > 1.05:
                        mix = (scale - 1.0) * 1.4
                        if mix > 0.45:
                            mix = 0.45
                        keep = 1.0 - mix
                        add = 255.0 * mix
                        sr = round(tr_c * keep + add)
                        sg = round(tg_c * keep + add)
                        sb = round(tb_c * keep + add)
                    else:
                        if scale < 0.92:
                            scale *= 0.92
                        sr = round(tr_c * scale)
                        sg = round(tg_c * scale)
                        sb = round(tb_c * scale)
                        if sr > 255:
                            sr = 255
                        if sg > 255:
                            sg = 255
                        if sb > 255:
                            sb = 255
            da = canvas[offset + 3]
            if sa == 255 or da == 0:
                canvas[offset] = sr
                canvas[offset + 1] = sg
                canvas[offset + 2] = sb
                canvas[offset + 3] = sa
            else:
                inv = 255 - sa
                oa255 = sa * 255 + da * inv
                half = oa255 >> 1
                canvas[offset] = (sr * sa * 255 + canvas[offset] * da * inv + half) // oa255
                canvas[offset + 1] = (sg * sa * 255 + canvas[offset + 1] * da * inv + half) // oa255
                canvas[offset + 2] = (sb * sa * 255 + canvas[offset + 2] * da * inv + half) // oa255
                canvas[offset + 3] = (oa255 + 127) // 255
    return _encode_png_rgba(64, 64, canvas)


@lru_cache(maxsize=1024)
def render_data_uri(layers, sprites_root=""):
    return "data:image/png;base64," + base64.b64encode(render(layers)).decode("ascii")


def portrait_layers(config):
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
    return tuple(layers)


def portrait(config):
    return render(portrait_layers(config))


def portrait_data_uri(config):
    return render_data_uri(portrait_layers(config), str(SPRITES))
