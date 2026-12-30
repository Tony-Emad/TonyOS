#!/usr/bin/env python3
"""Draw the TonyOS app icons (src/fonts/appicon_*.c + app_icons.h).

Each icon is artwork drawn with Pillow: a rounded-square tile with a
gradient, then the app's symbol in layers. Drawn at 4x and scaled down for
smooth edges. Output is RGB565A8 (16-bit color + 8-bit alpha), like the logo.

Needs: python3 with Pillow (`pip install pillow`). Run from the repo root:
    python3 tools/gen_app_icons.py            (writes the C files)
    python3 tools/gen_app_icons.py --preview  (also writes shots/app-icons.png)
"""

import math
import os
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "src", "fonts")
SIZE = 58          # on screen, px (home grid, dock, drawer)
SS = 4             # supersampling
S = SIZE * SS      # drawing canvas
FONT_BOLD = os.path.join(ROOT, "tools", ".fonts-src", "inter_700.ttf")


def hexc(h, a=255):
    return ((h >> 16) & 255, (h >> 8) & 255, h & 255, a)


def gradient(top, bottom, w=S, h=S):
    img = Image.new("RGBA", (w, h))
    px = img.load()
    t, b = hexc(top), hexc(bottom)
    for y in range(h):
        f = y / (h - 1)
        c = tuple(round(t[i] + (b[i] - t[i]) * f) for i in range(4))
        for x in range(w):
            px[x, y] = c
    return img


def tile(top, bottom):
    """A saturated, matte tile; color comes from the app, not a chrome effect."""
    # Keep the gradients smooth and unadorned. No top rails, bevels, shine or
    # outlines: the illustration is the identity, while the tile family stays
    # coherent across the system.
    return gradient(top, bottom)


def mask_rounded(img):
    m = Image.new("L", (S, S), 0)
    # The OS icon language is circular. Keep the original artwork, but crop it
    # into a clean circle so icons feel like one modern system family.
    ImageDraw.Draw(m).ellipse([0, 0, S - 1, S - 1], fill=255)
    img.putalpha(Image.composite(img.getchannel("A"), m, m))
    return img


def layer():
    return Image.new("RGBA", (S, S), (0, 0, 0, 0))


def thick_line(d, pts, width, fill):
    d.line(pts, fill=fill, width=width, joint="curve")
    r = width / 2
    for x, y in (pts[0], pts[-1]):
        d.ellipse([x - r, y - r, x + r, y + r], fill=fill)


def u(v):  # fraction of the tile -> canvas px
    return v * S


# ---------- Icons ----------

# One icon grammar for TonyOS's own apps: a vivid two-tone gradient tile and a
# flat white glyph (at most one detail color). No faces, bevels or 3D parts.
# Brand icons (TonyX, About) keep their own artwork.
WHITE = (255, 255, 255, 255)
SOFT = (255, 255, 255, 150)   # secondary strokes of a glyph


def clock():
    img = tile(0xFFB23E, 0xF0641E)
    l = layer()
    d = ImageDraw.Draw(l)
    c, r = u(0.5), u(0.30)
    d.ellipse([c - r, c - r, c + r, c + r], outline=WHITE, width=round(u(0.055)))
    def hand(angle, length, width):
        a = math.radians(angle)
        thick_line(d, [(c, c), (c + length * math.sin(a), c - length * math.cos(a))], width, WHITE)
    hand(0, r * 0.62, round(u(0.055)))    # 12
    hand(110, r * 0.48, round(u(0.055)))  # ~3:40: hands apart, reads as a clock
    return Image.alpha_composite(img, l)


def photos():
    img = tile(0xFFB347, 0xFF4F7B)
    l = layer()
    d = ImageDraw.Draw(l)
    sx, sy, sr = u(0.64), u(0.36), u(0.13)
    d.ellipse([sx - sr * 1.6, sy - sr * 1.6, sx + sr * 1.6, sy + sr * 1.6], fill=(255, 240, 200, 70))
    d.ellipse([sx - sr, sy - sr, sx + sr, sy + sr], fill=hexc(0xFFF4D6))
    d.polygon([(0, u(0.80)), (u(0.30), u(0.48)), (u(0.55), u(0.74)), (u(0.72), u(0.60)), (S, u(0.86)), (S, S), (0, S)],
              fill=hexc(0x8E3A8C))
    d.polygon([(0, u(0.92)), (u(0.22), u(0.70)), (u(0.45), u(0.86)), (u(0.62), u(0.74)), (S, S), (0, S)],
              fill=hexc(0x5B2167))
    return Image.alpha_composite(img, l)


def settings():
    img = tile(0x9AA7B8, 0x4E5B6E)
    l = layer()
    d = ImageDraw.Draw(l)
    c = u(0.5)
    ro, ri, teeth = u(0.34), u(0.26), 8
    pts = []
    for i in range(teeth * 4):
        a = i * 2 * math.pi / (teeth * 4) + math.pi / (teeth * 4)
        rr = ro if (i % 4) in (1, 2) else ri
        pts.append((c + rr * math.cos(a), c + rr * math.sin(a)))
    d.polygon(pts, fill=WHITE)
    hole = u(0.11)
    d.ellipse([c - hole, c - hole, c + hole, c + hole], fill=(0, 0, 0, 0))
    img = Image.alpha_composite(img, l)
    return img


def todo():
    img = tile(0x8C7BFF, 0x5338E0)
    l = layer()
    d = ImageDraw.Draw(l)
    for i in range(3):
        y = u(0.30 + i * 0.20)
        x, r = u(0.27), u(0.065)
        if i == 0:  # the done one: filled with a check cut out
            d.ellipse([x - r, y - r, x + r, y + r], fill=WHITE)
            thick_line(d, [(x - r * 0.45, y), (x - r * 0.05, y + r * 0.4), (x + r * 0.5, y - r * 0.4)],
                       round(u(0.028)), hexc(0x6B55F0))
        else:
            d.ellipse([x - r, y - r, x + r, y + r], outline=WHITE, width=round(u(0.026)))
        thick_line(d, [(u(0.42), y), (u(0.76 - i * 0.08), y)], round(u(0.05)), WHITE if i == 0 else SOFT)
    return Image.alpha_composite(img, l)


def files():
    img = tile(0x3DDBC4, 0x0E9A97)
    l = layer()
    d = ImageDraw.Draw(l)
    x0, x1, y0, y1 = u(0.20), u(0.80), u(0.30), u(0.74)
    rad = u(0.05)
    d.rounded_rectangle([x0, y0 - u(0.05), u(0.46), y0 + u(0.06)], radius=rad, fill=SOFT)  # tab
    d.rounded_rectangle([x0, y0 + u(0.05), x1, y1], radius=rad, fill=WHITE)
    return Image.alpha_composite(img, l)


def about():
    img = tile(0x14203A, 0x020409)
    logo = Image.open(os.path.join(ROOT, "assets", "logo.png")).convert("RGBA")
    w = round(u(0.74))
    logo = logo.resize((w, round(logo.size[1] * w / logo.size[0])), Image.LANCZOS)
    l = layer()
    l.paste(logo, ((S - logo.size[0]) // 2, (S - logo.size[1]) // 2 + round(u(0.02))), logo)
    return Image.alpha_composite(img, l)


def snake():
    img = tile(0x5EE08A, 0x1E9E4A)
    l = layer()
    d = ImageDraw.Draw(l)
    path = [(u(0.22), u(0.72)), (u(0.22), u(0.50)), (u(0.50), u(0.50)), (u(0.50), u(0.28)), (u(0.70), u(0.28))]
    thick_line(d, path, round(u(0.12)), hexc(0x0F5A2A))
    thick_line(d, path, round(u(0.07)), hexc(0x9BF0B4))
    ex, ey = u(0.70), u(0.28)
    d.ellipse([ex - u(0.02), ey - u(0.02), ex + u(0.02), ey + u(0.02)], fill=hexc(0x0F5A2A))
    ax, ay, ar = u(0.70), u(0.68), u(0.09)
    d.ellipse([ax - ar, ay - ar, ax + ar, ay + ar], fill=hexc(0xFF3B30))
    d.ellipse([ax - ar * 0.45, ay - ar * 0.6, ax - ar * 0.05, ay - ar * 0.2], fill=(255, 255, 255, 120))
    d.polygon([(ax, ay - ar), (ax + u(0.06), ay - ar - u(0.06)), (ax + u(0.02), ay - ar - u(0.01))],
              fill=hexc(0x0F5A2A))
    return Image.alpha_composite(img, l)


def g2048():
    img = tile(0xFFCC4D, 0xFF8A00)
    l = layer()
    d = ImageDraw.Draw(l)
    size = round(u(0.33))
    font = ImageFont.truetype(FONT_BOLD, size)
    text = "2048"
    box = d.textbbox((0, 0), text, font=font)
    while box[2] - box[0] > u(0.76):
        size -= 4
        font = ImageFont.truetype(FONT_BOLD, size)
        box = d.textbbox((0, 0), text, font=font)
    x = (S - (box[2] - box[0])) / 2 - box[0]
    y = (S - (box[3] - box[1])) / 2 - box[1]
    d.text((x, y + u(0.015)), text, font=font, fill=(150, 60, 0, 90))
    d.text((x, y), text, font=font, fill=hexc(0xFFFFFF))
    return Image.alpha_composite(img, l)


def breakout():
    img = tile(0xFF7A6B, 0xD9304A)
    l = layer()
    d = ImageDraw.Draw(l)
    bw, bh, gap = u(0.17), u(0.075), u(0.03)
    for row in range(3):
        for col in range(3):
            if row == 2 and col == 1:
                continue  # the brick that was just hit
            x = u(0.215) + col * (bw + gap)
            y = u(0.24) + row * (bh + gap)
            d.rounded_rectangle([x, y, x + bw, y + bh], radius=u(0.02), fill=WHITE if row == 0 else SOFT)
    br = u(0.045)
    d.ellipse([u(0.54) - br, u(0.60) - br, u(0.54) + br, u(0.60) + br], fill=WHITE)
    d.rounded_rectangle([u(0.33), u(0.72), u(0.67), u(0.77)], radius=u(0.025), fill=WHITE)
    return Image.alpha_composite(img, l)


def unblock():
    img = tile(0xE7B06A, 0xB06A2A)
    l = layer()
    d = ImageDraw.Draw(l)
    g, rad = u(0.035), u(0.03)
    # A sliding-block board: the red key block and the way out on the right
    blocks = [((0.22, 0.22), (0.40, 0.48), SOFT), ((0.44, 0.22), (0.78, 0.36), SOFT),
              ((0.22, 0.52), (0.40, 0.78), SOFT), ((0.60, 0.60), (0.78, 0.78), SOFT)]
    for (x0, y0), (x1, y1), col in blocks:
        d.rounded_rectangle([u(x0), u(y0), u(x1), u(y1)], radius=rad, fill=col)
    d.rounded_rectangle([u(0.44), u(0.40), u(0.82), u(0.555)], radius=rad, fill=WHITE)
    d.ellipse([u(0.73) - g, u(0.4775) - g, u(0.73) + g, u(0.4775) + g], fill=hexc(0xE0503A))
    return Image.alpha_composite(img, l)


def tictactoe():
    img = tile(0xFF6B9A, 0xD0245E)
    l = layer()
    d = ImageDraw.Draw(l)
    grid = (255, 255, 255, 110)
    w = round(u(0.03))
    for f in (0.40, 0.60):
        d.line([(u(f), u(0.2)), (u(f), u(0.8))], fill=grid, width=w)
        d.line([(u(0.2), u(f)), (u(0.8), u(f))], fill=grid, width=w)
    white = hexc(0xFFFFFF)
    cx, cy, r = u(0.30), u(0.30), u(0.065)
    thick_line(d, [(cx - r, cy - r), (cx + r, cy + r)], round(u(0.045)), white)
    thick_line(d, [(cx - r, cy + r), (cx + r, cy - r)], round(u(0.045)), white)
    ox, oy = u(0.70), u(0.70)
    d.ellipse([ox - r * 1.15, oy - r * 1.15, ox + r * 1.15, oy + r * 1.15], outline=white, width=round(u(0.04)))
    cx, cy = u(0.50), u(0.50)
    thick_line(d, [(cx - r, cy - r), (cx + r, cy + r)], round(u(0.045)), white)
    thick_line(d, [(cx - r, cy + r), (cx + r, cy - r)], round(u(0.045)), white)
    return Image.alpha_composite(img, l)


def tonyx(size=None):
    """TonyX: the hooded tonyx logo (assets/tonyx_logo.png) on a
    deep graphite-violet radial tile. `size` renders it bigger: the Mac
    companion's icon uses the same artwork (tools/gen_tonyx_icon.py)."""
    n = size or S
    img = Image.new("RGBA", (n, n))
    px = img.load()
    cx, cy = n / 2, n * 0.45
    stops = [(0.0, (0x24, 0x1A, 0x3D)), (0.6, (0x0E, 0x0E, 0x1C)), (1.0, (0x05, 0x06, 0x0C))]
    for y in range(n):
        for x in range(n):
            f = min(1.0, math.hypot(x - cx, y - cy) / (n * 0.72))
            for (f0, c0), (f1, c1) in zip(stops, stops[1:]):
                if f <= f1:
                    k = (f - f0) / (f1 - f0)
                    px[x, y] = tuple(round(c0[i] + (c1[i] - c0[i]) * k) for i in range(3)) + (255,)
                    break
    art = Image.open(os.path.join(ROOT, "assets", "tonyx_logo.png")).convert("RGBA")
    art = art.crop(art.getbbox())
    scale = n * 0.84 / max(art.size)
    art = art.resize((round(art.width * scale), round(art.height * scale)), Image.LANCZOS)
    img.alpha_composite(art, ((n - art.width) // 2, (n - art.height) // 2 + round(n * 0.01)))
    return img


ICONS = {
    "clock": clock, "photos": photos, "settings": settings, "todo": todo,
    "files": files, "about": about, "snake": snake, "g2048": g2048,
    "tictactoe": tictactoe, "breakout": breakout, "unblock": unblock,
    "tonyx": tonyx,
}


# ---------- Output ----------

def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def write(name, img):
    w, h = img.size
    color, alpha = bytearray(), bytearray()
    for r, g, b, a in img.get_flattened_data():
        v = rgb565(r, g, b)
        color += bytes((v & 0xFF, v >> 8))
        alpha.append(a)
    data = color + alpha
    lines = ["    " + ",".join("0x%02X" % x for x in data[i:i + 24]) + "," for i in range(0, len(data), 24)]
    sym = "appicon_" + name
    with open(os.path.join(OUT, sym + ".c"), "w") as f:
        f.write("// Generated by tools/gen_app_icons.py. Do not edit.\n")
        f.write('#include "lvgl.h"\n\n')
        # Aligned like LVGL's draw buffers, else it warns on every draw
        f.write("static const uint8_t %s_map[] __attribute__((aligned(LV_DRAW_BUF_ALIGN))) = {\n%s\n};\n\n"
                % (sym, "\n".join(lines)))
        f.write("const lv_image_dsc_t %s = {\n" % sym)
        f.write("    .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,\n")
        f.write("               .w = %d, .h = %d, .stride = %d},\n" % (w, h, w * 2))
        f.write("    .data_size = sizeof(%s_map),\n    .data = %s_map,\n};\n" % (sym, sym))


def main():
    out = {}
    only = sys.argv[sys.argv.index("--only") + 1].split(",") if "--only" in sys.argv else None
    for name, fn in ICONS.items():
        if only and name not in only:
            continue
        big = mask_rounded(fn())
        out[name] = big.resize((SIZE, SIZE), Image.LANCZOS)
        write(name, out[name])
    with open(os.path.join(OUT, "app_icons.h"), "w") as f:
        f.write("#pragma once\n// Generated by tools/gen_app_icons.py. Do not edit.\n\n#include \"lvgl.h\"\n\n")
        f.write("constexpr int APP_ICON_SIZE = %d;\n\n" % SIZE)
        for name in ICONS:
            f.write("LV_IMAGE_DECLARE(appicon_%s);\n" % name)
    if "--preview" in sys.argv:
        cols, pad, scale = 6, 16, 2
        cell = SIZE * scale + pad
        rows = (len(out) + cols - 1) // cols
        for bg, suffix in ((0x1E2A4A, ""), (0xF0F0F0, "-light")):
            sheet = Image.new("RGBA", (cols * cell + pad, rows * cell + pad), hexc(bg))
            for i, img in enumerate(out.values()):
                big = img.resize((SIZE * scale, SIZE * scale), Image.LANCZOS)
                sheet.alpha_composite(big, (pad + (i % cols) * cell, pad + (i // cols) * cell))
            sheet.save(os.path.join(ROOT, "shots", "app-icons%s.png" % suffix))
    print("wrote", len(out), "icons")


if __name__ == "__main__":
    main()
