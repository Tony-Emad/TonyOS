#!/usr/bin/env python3
"""TonyX for Mac's macOS app icon (AppIcon.icns) from the same artwork as
the TonyX Deck icon (tools/gen_app_icons.py: tonyx()).
Needs Pillow; macOS `iconutil`. Run from the repo root:
    python3 tools/gen_tonyx_icon.py
"""
import os, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from PIL import Image, ImageDraw
import gen_app_icons as g

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "companion", "TonyX", "Resources", "AppIcon.icns")

big = 1024
art = g.tonyx(big)
# macOS icon grid: an 824 px rounded square (radius ~185) centered on 1024
tile = 824
art = art.resize((tile, tile), Image.LANCZOS)
mask = Image.new("L", (tile * 4, tile * 4), 0)
ImageDraw.Draw(mask).rounded_rectangle([0, 0, tile * 4 - 1, tile * 4 - 1], radius=185 * 4, fill=255)
mask = mask.resize((tile, tile), Image.LANCZOS)
art.putalpha(mask)
icon = Image.new("RGBA", (big, big), (0, 0, 0, 0))
icon.alpha_composite(art, ((big - tile) // 2, (big - tile) // 2))

with tempfile.TemporaryDirectory() as tmp:
    iconset = os.path.join(tmp, "AppIcon.iconset")
    os.mkdir(iconset)
    for s in (16, 32, 128, 256, 512):
        icon.resize((s, s), Image.LANCZOS).save(os.path.join(iconset, f"icon_{s}x{s}.png"))
        icon.resize((s * 2, s * 2), Image.LANCZOS).save(os.path.join(iconset, f"icon_{s}x{s}@2x.png"))
    subprocess.run(["iconutil", "-c", "icns", iconset, "-o", OUT], check=True)
icon.save(os.path.join(ROOT, "assets", "tonyx_icon.png"))
print("wrote", OUT)
