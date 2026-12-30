#!/usr/bin/env python3
"""Generate the TonyOS LVGL fonts (Inter text and clocks, Material Symbols
Rounded filled icons).

Needs: python3 with fonttools (`pip install fonttools`), node/npx (for lv_font_conv).
Run from the repo root:  python3 tools/gen_fonts.py
Downloads the source fonts into tools/.fonts-src (git-ignored) on first run,
then writes src/fonts/*.c and src/fonts/icons.h.

To add an icon: add its Material Symbols name to ICONS and re-run.
Browse names at https://fonts.google.com/icons (style: Rounded, filled).
"""

import os
import subprocess
import urllib.request

from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "tools", ".fonts-src")
OUT = os.path.join(ROOT, "src", "fonts")

GH = "https://github.com/google"
DOWNLOADS = {
    "symbols.ttf": GH + "/material-design-icons/raw/master/variablefont/"
                        "MaterialSymbolsRounded%5BFILL,GRAD,opsz,wght%5D.ttf",
    "symbols.codepoints": GH + "/material-design-icons/raw/master/variablefont/"
                               "MaterialSymbolsRounded%5BFILL,GRAD,opsz,wght%5D.codepoints",
    "inter.ttf": GH + "/fonts/raw/main/ofl/inter/Inter%5Bopsz,wght%5D.ttf",
    "noto_arabic.ttf": GH + "/fonts/raw/main/ofl/notosansarabic/NotoSansArabic%5Bwdth,wght%5D.ttf",
}

# Material Symbols name -> ICON_* macro suffix
ICONS = """
wifi wifi_off bluetooth bluetooth_disabled notifications notifications_off settings schedule
alarm partly_cloudy_day sunny mail chat calculate calendar_month checklist photo_library home
music_note language info sports_esports grid_view tag dark_mode light_mode do_not_disturb_on
lock lock_open brightness_low brightness_high chevron_right arrow_back search apps close
clear_all palette timer display_settings restart_alt power_settings_new keyboard_arrow_up
keyboard_arrow_down expand_more edit translate update storage code wallpaper format_size pin
screen_rotation public event local_shipping campaign check delete warning devices cloud
thermostat lightbulb water_drop air play_arrow skip_next pause memory tune account_circle
text_fields mode_night battery_full sd_card settings_backup_restore system_update monitoring
folder speed developer_mode touch_app brightness_auto check_circle download new_releases sync
cloud_done cloud_off rainy thunderstorm weather_snowy foggy clear_night partly_cloudy_night
humidity_percentage location_on backspace add alarm_add alarm_off snooze flag stop hourglass_top
network_wifi_1_bar network_wifi_2_bar network_wifi_3_bar smartphone visibility visibility_off
fullscreen fullscreen_exit link star format_quote battery_android_0 battery_android_1 battery_android_2
battery_android_3 battery_android_4 battery_android_5 battery_android_6 battery_android_full
battery_android_bolt battery_android_alert favorite directions_walk local_fire_department bedtime route
""".split()

TEXT_RANGE = "0x20-0x7E,0xB0,0xB7,0xC0-0xFF,0x2013,0x2014,0x2018,0x2019,0x201C,0x201D,0x2022,0x2026,0x2212"

# (name, source, sizes, glyphs, fallback-prefix)
TEXT_FONTS = [
    ("text_regular", "inter_400.ttf", [14, 16, 20], TEXT_RANGE),
    ("text_medium", "inter_600.ttf", [14, 16, 20, 24], TEXT_RANGE),
    # Bold display sizes. Only digits, times, codes and names are shown in them,
    # so no accented letters (flash size): 32 px for numbers / "TonyOS", 40 px
    # only for the boot name and the Tic-Tac-Toe marks.
    ("display", "inter_700_tnum.ttf", [32, 40], {32: "0x20-0x7E,0xB0,0xB7,0x2013,0x2014,0x2022,0x2026,0x2212",
                                            40: "0x20,0x4F,0x54,0x58,0x6E,0x6F,0x79,0x53"}),
]
# Digit-only fonts for big clocks (plus " AMP" for 12-hour time, "-°" for temperatures, "." for the stopwatch).
# TonyOS numerals: one weight and tabular (equal-width) digits for every big
# number, so clocks, gauges and stats share a look and don't jitter as they change.
CLOCK_FONTS = [
    ("clock", "inter_display_500_tnum.ttf", [112], "0x20,0x30-0x3A,0x41,0x4D,0x50"),
    ("clock_medium", "inter_display_500_tnum.ttf", [48, 64], "0x20,0x2D,0x2E,0x30-0x3A,0x41,0x4D,0x50,0xB0"),
]
ICON_SIZES = [18, 24, 32, 48]
# Arabic / Persian letters, one weight. The text fonts fall
# back to these, these fall back to the icons. LVGL joins the letters
# (LV_USE_ARABIC_PERSIAN_CHARS) by swapping in the presentation forms
# (0xFB.., 0xFE..), so those are needed too; no vowel marks (LVGL can't stack them).
ARABIC_RANGE = ("0x60C,0x61B,0x61F,0x621-0x63A,0x640-0x64A,0x660-0x669,0x67E,0x686,0x698,0x6A9,0x6AF,"
                "0x6CC,0x6F0-0x6F9,0xFB56-0xFB59,0xFB7A-0xFB7D,0xFB8A-0xFB8B,0xFB8E-0xFB95,"
                "0xFBFC-0xFBFF,0xFE80-0xFEFC")
ARABIC_SIZES = [14, 16, 20, 24, 32]
# The big icon sizes hold only the icons drawn that big (FONT_ICON_L / _XL,
# app icons without artwork, and what the 32 / 40 px text fonts fall back to):
# all 113 icons at 48 px alone took 75 KB of flash. Add an icon here when you
# draw it with FONT_ICON_L or FONT_ICON_XL.
ICON_SUBSETS = {
    32: "wifi wifi_off bluetooth_disabled do_not_disturb_on dark_mode light_mode alarm notifications_off bluetooth system_update lightbulb schedule photo_library settings checklist "
        "speed public folder language info sports_esports grid_view tag apps monitoring format_quote favorite".split(),
    48: "system_update alarm lightbulb photo_library".split(),
}


def download():
    os.makedirs(SRC, exist_ok=True)
    for name, url in DOWNLOADS.items():
        path = os.path.join(SRC, name)
        if not os.path.exists(path):
            print("download", name)
            urllib.request.urlretrieve(url, path)


def make_static(src, dst, axes):
    path = os.path.join(SRC, dst)
    if os.path.exists(path):
        return
    print("instance", dst, axes)
    font = instancer.instantiateVariableFont(TTFont(os.path.join(SRC, src)), axes)
    font.save(path)


def freeze_tnum(src, dst):
    """Copy of a static font with the tabular-figures feature always on: the
    cmap points the digits at their tnum glyphs (lv_font_conv ignores OpenType
    features)."""
    path = os.path.join(SRC, dst)
    if os.path.exists(path):
        return
    print("tnum", dst)
    font = TTFont(os.path.join(SRC, src))
    subst = {}
    gsub = font["GSUB"].table
    for rec in gsub.FeatureList.FeatureRecord:
        if rec.FeatureTag != "tnum":
            continue
        for i in rec.Feature.LookupListIndex:
            for st in gsub.LookupList.Lookup[i].SubTable:
                if st.LookupType == 7:
                    st = st.ExtSubTable
                if hasattr(st, "mapping"):
                    subst.update(st.mapping)
    for table in font["cmap"].tables:
        for cp, glyph in list(table.cmap.items()):
            if glyph in subst:
                table.cmap[cp] = subst[glyph]
    font.save(path)


def codepoints():
    table = {}
    with open(os.path.join(SRC, "symbols.codepoints")) as f:
        for line in f:
            name, cp = line.split()
            table.setdefault(name, int(cp, 16))
    return table


def utf8_escape(cp):
    return "".join("\\x%02X" % b for b in chr(cp).encode("utf-8"))


def conv(font_name, size, ttf, rng, fallback=None):
    # Relative paths so the generated file headers don't contain local paths
    out = os.path.relpath(os.path.join(OUT, "%s_%d.c" % (font_name, size)), ROOT)
    cmd = ["npx", "--yes", "lv_font_conv@1.5.3", "--no-compress", "--no-prefilter",
           "--bpp", "4", "--size", str(size), "--format", "lvgl", "--lv-include", "lvgl.h",
           "--font", os.path.relpath(os.path.join(SRC, ttf), ROOT), "-r", rng,
           "--lv-font-name", "%s_%d" % (font_name, size), "-o", out]
    if fallback:
        cmd += ["--lv-fallback", fallback]
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, cwd=ROOT)


def main():
    download()
    # Text cut (opsz 14) for small sizes, display cut (opsz 32) for the clocks
    make_static("inter.ttf", "inter_400.ttf", {"wght": 400, "opsz": 14})
    make_static("inter.ttf", "inter_600.ttf", {"wght": 600, "opsz": 14})
    make_static("inter.ttf", "inter_700.ttf", {"wght": 700, "opsz": 32})
    make_static("inter.ttf", "inter_display_300.ttf", {"wght": 300, "opsz": 32})
    make_static("inter.ttf", "inter_display_600.ttf", {"wght": 600, "opsz": 32})
    make_static("inter.ttf", "inter_display_500.ttf", {"wght": 500, "opsz": 32})
    freeze_tnum("inter_display_500.ttf", "inter_display_500_tnum.ttf")
    freeze_tnum("inter_700.ttf", "inter_700_tnum.ttf")
    make_static("noto_arabic.ttf", "noto_arabic_500.ttf", {"wght": 500, "wdth": 100})
    make_static("symbols.ttf", "symbols_static.ttf", {"FILL": 1, "wght": 400, "GRAD": 0, "opsz": 24})

    os.makedirs(OUT, exist_ok=True)
    table = codepoints()
    cps = [table[n] for n in ICONS]
    icon_range = ",".join(hex(c) for c in cps)

    for size in ICON_SIZES:
        print("icons", size)
        names = ICON_SUBSETS.get(size)
        rng = ",".join(hex(table[n]) for n in names) if names else icon_range
        conv("icons", size, "symbols_static.ttf", rng)
    def icons_for(size):
        return "icons_%d" % min(ICON_SIZES, key=lambda s: abs(s - size))

    for size in ARABIC_SIZES:
        print("arabic", size)
        conv("arabic", size, "noto_arabic_500.ttf", ARABIC_RANGE, icons_for(size))
    # Text fonts fall back to Arabic, then to the icon font, so a label can mix
    # text, Arabic names and ICON_* glyphs
    for name, ttf, sizes, rng in TEXT_FONTS:
        for size in sizes:
            print(name, size)
            fb = "arabic_%d" % size if size in ARABIC_SIZES else icons_for(size)
            conv(name, size, ttf, rng[size] if isinstance(rng, dict) else rng, fb)
    for name, ttf, sizes, rng in CLOCK_FONTS:
        for size in sizes:
            print(name, size)
            conv(name, size, ttf, rng)

    with open(os.path.join(OUT, "fonts.h"), "w") as f:
        f.write("#pragma once\n// Generated by tools/gen_fonts.py. Do not edit.\n\n")
        f.write('#include "lvgl.h"\n\n')
        decls = ["icons_%d" % s for s in ICON_SIZES] + ["arabic_%d" % s for s in ARABIC_SIZES]
        for name, _, sizes, _ in TEXT_FONTS + CLOCK_FONTS:
            decls += ["%s_%d" % (name, s) for s in sizes]
        for d in decls:
            f.write("LV_FONT_DECLARE(%s)\n" % d)
        f.write("\n// Material Symbols Rounded (filled)\n")
        for n, cp in zip(ICONS, cps):
            f.write('#define ICON_%-24s "%s"\n' % (n.upper(), utf8_escape(cp)))
    print("done")


if __name__ == "__main__":
    main()
