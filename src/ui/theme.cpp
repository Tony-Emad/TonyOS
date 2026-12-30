#include "ui/theme.h"
#include "core/settings.h"

namespace {

struct Accent { const char* name; uint32_t hex; };

// TonyOS signature accents: cool, technical colors with enough contrast for
// the small 480 px panel. The first is the logo's electric blue.
const Accent accents[] = {
    {"Electric", 0x35A8FF},
    {"Ion",      0x59D7FF},
    {"Violet",   0x9B7BFF},
    {"Signal",   0x38D996},
    {"Amber",    0xFFB45C},
    {"Pulse",    0xFF6B9E},
};
constexpr int ACCENT_COUNT = sizeof(accents) / sizeof(accents[0]);

// Gradient wallpapers: two hues blended into the light or dark base.
// Three vivid colors, top to bottom. Colorful on purpose: glass panels and
// white icon names need something rich behind them. Dark mode deepens them.
// Two glow colors light the picture up: one high on the left, one low on the
// right, and they tint the two light ribbons that flow across it (ui::wallpaper).
struct Wallpaper { const char* name; uint32_t top, mid, bottom, glow_a, glow_b; };

const Wallpaper wallpapers[] = {
    {"Velocity",  0x04162E, 0x0B4F8F, 0x3A2D96, 0x1FA2FF, 0x7B4DFF},  // navy -> logo blue -> indigo
    {"Aurora",    0x0B5863, 0x176DA1, 0x5637A7, 0x2EE8B6, 0xB45CFF},
    {"Sunset",    0xB85A35, 0xC53D62, 0x4D214F, 0xFFB054, 0xFF4F8B},
    {"Forest",    0x176E61, 0x1C806C, 0x123E5B, 0x7BE495, 0x2FB5C8},
    {"Nebula",    0x3E2A9B, 0x7B328D, 0xB63B6A, 0x6F7BFF, 0xFF6FA8},
    {"Graphite",  0x455466, 0x273445, 0x101923, 0x8FA6C2, 0x4F6A8F},
    {"Midnight",  0x060B1E, 0x0E1640, 0x1A0F33, 0x00D1FF, 0xFF3DA6},  // near black, neon cyan / magenta
    {"Ember",     0x2A0C0A, 0x5A1712, 0x1C0A14, 0xFF6A2B, 0xFFC247},  // deep red, fire glows
};
constexpr int WALLPAPER_COUNT = sizeof(wallpapers) / sizeof(wallpapers[0]);

theme::Palette current;

lv_color_t hex(uint32_t c) { return lv_color_hex(c); }

// Blend the seed into a neutral color (amount 0..255)
lv_color_t tint(lv_color_t seed, uint32_t neutral, uint8_t amount) {
    return lv_color_mix(seed, hex(neutral), amount);
}

} // namespace

const theme::Palette& theme::p() { return current; }

namespace {
// Small / normal / large: one step down or up where a size exists
const theme::Fonts FONT_SETS[] = {
    {&text_regular_14, &text_regular_14, &text_regular_16, &text_medium_14, &text_medium_14,
     &text_medium_16, &text_medium_20},
    {&text_regular_14, &text_regular_16, &text_regular_20, &text_medium_14, &text_medium_16,
     &text_medium_20, &text_medium_24},
    {&text_regular_16, &text_regular_20, &text_regular_20, &text_medium_16, &text_medium_20,
     &text_medium_24, &display_32},
};
const theme::Fonts* font_set = &FONT_SETS[theme::FONT_SIZE_NORMAL];
} // namespace

const theme::Fonts& theme::fonts() { return *font_set; }

int theme::accent_count() { return ACCENT_COUNT; }

lv_color_t theme::accent_color(int index) {
    if (index < 0 || index >= ACCENT_COUNT) index = 0;
    return hex(accents[index].hex);
}

const char* theme::accent_name(int index) {
    if (index < 0 || index >= ACCENT_COUNT) index = 0;
    return accents[index].name;
}

int theme::wallpaper_count() { return WALLPAPER_COUNT; }

const char* theme::wallpaper_name(int index) {
    if (index < 0 || index >= WALLPAPER_COUNT) index = 0;
    return wallpapers[index].name;
}

void theme::wallpaper_colors(int index, lv_color_t& top, lv_color_t& mid, lv_color_t& bottom) {
    if (index < 0 || index >= WALLPAPER_COUNT) index = 0;
    const Wallpaper& w = wallpapers[index];
    // Dark mode: the same hues, deeper
    uint8_t keep = current.dark ? 120 : 255;
    top = tint(hex(w.top), 0x000000, keep);
    mid = tint(hex(w.mid), 0x000000, keep);
    bottom = tint(hex(w.bottom), 0x000000, keep);
}

void theme::wallpaper_glows(int index, lv_color_t& a, lv_color_t& b) {
    if (index < 0 || index >= WALLPAPER_COUNT) index = 0;
    const Wallpaper& w = wallpapers[index];
    uint8_t keep = current.dark ? 170 : 255;  // dark mode: dimmer, but still lit
    a = tint(hex(w.glow_a), 0x000000, keep);
    b = tint(hex(w.glow_b), 0x000000, keep);
}

void theme::wallpaper_colors(int index, lv_color_t& top, lv_color_t& bottom) {
    lv_color_t mid;
    wallpaper_colors(index, top, mid, bottom);
}

// App icons: the vivid color itself (a touch brighter on dark screens) with a white glyph
lv_color_t theme::tone_bg(uint32_t c) {
    return current.dark ? lv_color_mix(lv_color_white(), hex(c), 28) : hex(c);
}

lv_color_t theme::tone_fg(uint32_t) { return lv_color_white(); }

void theme::reload() {
    int size = settings::get_int(settings::key::font_size, FONT_SIZE_NORMAL);
    font_set = &FONT_SETS[size >= FONT_SIZE_SMALL && size <= FONT_SIZE_LARGE ? size : FONT_SIZE_NORMAL];
    bool dark = settings::dark();
    lv_color_t s = accent_color(settings::accent());
    current.dark = dark;

    // Neutral grays (not tinted by the accent), layered: background, cards,
    // raised parts. The accent is the only color in the chrome.
    if (dark) {
        // Grays that survive the panel's 16-bit color unchanged (R, G, B all
        // multiples of 8): others turn greenish
        current.bg       = hex(0x080D14);
        current.surface  = hex(0x131B24);
        current.surface2 = hex(0x1B2631);
        current.surface3 = hex(0x2A3744);
        current.text     = hex(0xFFFFFF);
        current.text_dim = hex(0x9CA8B5);
        current.outline  = hex(0x2D3A48);
        current.accent              = s;
        current.on_accent           = lv_color_white();
        current.accent_container    = lv_color_mix(s, current.surface, 64);
        current.on_accent_container = lv_color_mix(s, lv_color_white(), 190);
        current.glass          = lv_color_white();
        current.glass_opa      = 48;   // ~19 %: lifts off the wallpaper, keeps its color
        current.glass_edge     = lv_color_white();
        current.glass_edge_opa = 64;
        current.on_glass       = lv_color_white();
        current.on_glass_dim   = hex(0xC8C8C8);
        current.on_wall        = lv_color_white();
        current.on_wall_dim    = hex(0xD8D8D8);
    } else {
        current.bg       = hex(0xF3F6F8);
        current.surface  = hex(0xFFFFFF);
        current.surface2 = hex(0xE5EBF0);
        current.surface3 = hex(0xD4DEE7);
        current.text     = hex(0x07121D);
        current.text_dim = hex(0x627382);
        current.outline  = hex(0xC8D4DD);
        current.accent              = lv_color_mix(s, lv_color_black(), 225);
        current.on_accent           = lv_color_white();
        current.accent_container    = lv_color_mix(s, lv_color_white(), 40);
        current.on_accent_container = lv_color_mix(s, lv_color_black(), 170);
        current.glass          = lv_color_white();
        current.glass_opa      = 150;  // ~59 %: the wallpaper's color still shows
        current.glass_edge     = lv_color_white();
        current.glass_edge_opa = LV_OPA_COVER;
        current.on_glass       = hex(0x000000);
        current.on_glass_dim   = hex(0x383838);
        current.on_wall        = lv_color_white();
        current.on_wall_dim    = hex(0xF0F0F0);
    }

    wallpaper_colors(settings::wallpaper(), current.wallpaper_top, current.wallpaper_mid, current.wallpaper_bottom);
    wallpaper_glows(settings::wallpaper(), current.wallpaper_glow_a, current.wallpaper_glow_b);

    lv_display_t* disp = lv_display_get_default();
    lv_theme_t* th = lv_theme_default_init(disp, current.accent, current.accent, dark, FONT_BODY);
    lv_display_set_theme(disp, th);
}
