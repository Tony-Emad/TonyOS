#pragma once
// TonyOS design: a dark technical shell, electric accents, glass surfaces,
// deliberate spacing, motion and the fonts every screen uses. The palette is
// intentionally distinct from stock Android/iOS: near-black blue surfaces,
// cool outlines and a single signal color give every page the same identity.

#include "lvgl.h"
#include "core/settings.h"
#include "fonts/fonts.h"

namespace theme {

struct Palette {
    lv_color_t bg;          // screen background
    lv_color_t surface;     // cards
    lv_color_t surface2;    // raised elements, pressed rows
    lv_color_t surface3;    // inactive tiles, slider tracks
    lv_color_t text;
    lv_color_t text_dim;
    lv_color_t outline;
    lv_color_t accent;      // primary
    lv_color_t on_accent;
    lv_color_t accent_container;
    lv_color_t on_accent_container;
    lv_color_t wallpaper_top;
    lv_color_t wallpaper_mid;
    lv_color_t wallpaper_bottom;
    lv_color_t wallpaper_glow_a;  // light high on the left, and the first ribbon
    lv_color_t wallpaper_glow_b;  // light low on the right, and the second ribbon
    // Frosted glass over the wallpaper (no real blur: a see-through tint and a
    // light edge). Use ui::glass() to apply.
    lv_color_t glass;
    lv_opa_t glass_opa;
    lv_color_t glass_edge;
    lv_opa_t glass_edge_opa;
    lv_color_t on_glass;      // text on glass panels
    lv_color_t on_glass_dim;
    lv_color_t on_wall;       // text right on the wallpaper (icon names, lock clock): always light
    lv_color_t on_wall_dim;
    bool dark;
};

const Palette& p();
void reload();  // re-read settings and re-init the LVGL theme

int accent_count();
lv_color_t accent_color(int index);
const char* accent_name(int index);

int wallpaper_count();
constexpr int WALLPAPER_PHOTO = settings::WALLPAPER_PHOTO;
const char* wallpaper_name(int index);
// The colors of a wallpaper gradient in the current light/dark mode (top and
// bottom are enough for previews)
void wallpaper_colors(int index, lv_color_t& top, lv_color_t& bottom);
void wallpaper_colors(int index, lv_color_t& top, lv_color_t& mid, lv_color_t& bottom);
void wallpaper_glows(int index, lv_color_t& a, lv_color_t& b);

// App icon colors for any color: vivid background, white glyph
// (app icons, settings icons, notification icons)
lv_color_t tone_bg(uint32_t hex);
lv_color_t tone_fg(uint32_t hex);

// Text sizes that follow the font size setting (FONT_* macros below)
struct Fonts {
    const lv_font_t* small;
    const lv_font_t* body;
    const lv_font_t* large;
    const lv_font_t* label;
    const lv_font_t* title_s;
    const lv_font_t* title;
    const lv_font_t* headline;
};
const Fonts& fonts();
enum FontSize { FONT_SIZE_SMALL = 0, FONT_SIZE_NORMAL = 1, FONT_SIZE_LARGE = 2 };

// Shapes: soft continuous corners
constexpr int RADIUS_L = 22;  // glass panels, dialogs, sheets
constexpr int RADIUS_M = 14;  // cards, tiles, buttons, fields
constexpr int RADIUS_S = 8;   // small marks, badges

// Motion
constexpr uint32_t ANIM_FAST = 130;
constexpr uint32_t ANIM_NORMAL = 210;

} // namespace theme

// TonyOS numerals: every big number (clocks, gauges, stats) uses the FONT_CLOCK*
// family: one weight, tabular digits that don't jitter as values change.
// Fonts. Text sizes follow Settings > Display > Font size; the big numbers don't.
#define FONT_SMALL      (theme::fonts().small)
#define FONT_BODY       (theme::fonts().body)
#define FONT_LARGE      (theme::fonts().large)
#define FONT_LABEL      (theme::fonts().label)
#define FONT_TITLE_S    (theme::fonts().title_s)
#define FONT_TITLE      (theme::fonts().title)
#define FONT_HEADLINE   (theme::fonts().headline)
#define FONT_DISPLAY    (&display_32)
#define FONT_LOGO       (&display_40)
#define FONT_CLOCK      (&clock_112)
#define FONT_CLOCK_M    (&clock_medium_64)
#define FONT_CLOCK_S    (&clock_medium_48)   // same numerals, for 4+ digits in tight spots (gauges)
#define FONT_ICON_S     (&icons_18)
#define FONT_ICON       (&icons_24)
#define FONT_ICON_L     (&icons_32)
#define FONT_ICON_XL    (&icons_48)
