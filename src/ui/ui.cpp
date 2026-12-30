#include "ui/ui.h"
#include "core/media.h"
#include "core/settings.h"
#include "ui/theme.h"
#include "config.h"

#include <cstdlib>
#include "core/logs.h"
#include "hal/hal.h"
#include <algorithm>
#include <vector>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

namespace {

struct Holder { std::function<void(lv_event_t*)> fn; };

void dispatch(lv_event_t* e) { static_cast<Holder*>(lv_event_get_user_data(e))->fn(e); }
void cleanup(lv_event_t* e) { delete static_cast<Holder*>(lv_event_get_user_data(e)); }

std::string range_options(int count) {
    std::string s;
    char buf[4];
    for (int i = 0; i < count; i++) {
        lv_snprintf(buf, sizeof(buf), "%02d", i);
        s += std::string(i ? "\n" : "") + buf;
    }
    return s;
}

lv_obj_t* roller(lv_obj_t* parent, int count, int value) {
    auto& p = theme::p();
    lv_obj_t* r = lv_roller_create(parent);
    lv_roller_set_options(r, range_options(count).c_str(), LV_ROLLER_MODE_INFINITE);
    lv_roller_set_visible_row_count(r, 3);
    lv_roller_set_selected(r, value, LV_ANIM_OFF);
    lv_obj_set_width(r, 96);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_style_text_font(r, FONT_HEADLINE, 0);
    lv_obj_set_style_text_color(r, p.text_dim, 0);
    lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(r, p.accent_container, LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_radius(r, theme::RADIUS_M, LV_PART_SELECTED);
    lv_obj_set_style_text_color(r, p.on_accent_container, LV_PART_SELECTED);
    lv_obj_set_style_text_font(r, FONT_DISPLAY, LV_PART_SELECTED);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_GESTURE_BUBBLE);
    return r;
}

void set_ty(void* obj, int32_t v) { lv_obj_set_style_translate_y((lv_obj_t*)obj, v, 0); }
void set_tx(void* obj, int32_t v) { lv_obj_set_style_translate_x((lv_obj_t*)obj, v, 0); }
void set_opa(void* obj, int32_t v) { lv_obj_set_style_opa((lv_obj_t*)obj, (lv_opa_t)v, 0); }

void run(lv_obj_t* obj, lv_anim_exec_xcb_t cb, int32_t from, int32_t to, uint32_t ms,
         uint32_t delay, lv_anim_completed_cb_t done) {
    lv_anim_delete(obj, cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_delay(&a, delay);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    if (done) lv_anim_set_completed_cb(&a, done);
    if (delay == 0) cb(obj, from);
    lv_anim_start(&a);
}

// Content width from the styles alone (before any layout): set in pixels, or a
// percentage of a parent whose width is known. -1 when it depends on layout.
int32_t known_content_width(lv_obj_t* obj) {
    if (!obj || lv_obj_get_style_flex_grow(obj, 0) > 0) return -1;
    int32_t w = lv_obj_get_style_width(obj, 0);
    if (LV_COORD_IS_PCT(w)) {
        int32_t pw = known_content_width(lv_obj_get_parent(obj));
        if (pw < 0) return -1;
        w = pw * LV_COORD_GET_PCT(w) / 100;
    } else if (!LV_COORD_IS_PX(w)) {
        return -1;  // content sized
    }
    return w - lv_obj_get_style_pad_left(obj, 0) - lv_obj_get_style_pad_right(obj, 0) -
           2 * lv_obj_get_style_border_width(obj, 0);
}

lv_obj_t* make_row(lv_obj_t* card, const char* icon, const char* title, const char* summary,
                   uint32_t color, lv_obj_t** summary_out) {
    auto& p = theme::p();
    // Grouped list row: [icon] [title / summary .......] [extra]. The texts
    // carry the separator, so it starts under the text like a native list.
    bool first = lv_obj_get_child_count(card) == 0;
    // Pixel widths whenever the card's width is known: LVGL lays out children
    // before parents, so each percentage width or alignment cost another full
    // layout pass (~10 per Settings page, ~110 ms on the board)
    int32_t card_w = known_content_width(card);
    lv_obj_t* r = ui::box(card);
    lv_obj_set_size(r, card_w > 0 ? card_w : lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_left(r, 14, 0);
    lv_obj_set_style_pad_right(r, 14, 0);
    lv_obj_set_style_pad_column(r, 14, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    if (icon) {
        // One chip style everywhere (main Settings menu and every sub-page),
        // matching the shade's quick-settings pills: a neutral rounded square
        // with the icon in the text color. Tinted circles in many colors looked
        // dated and busy. A row that passes its own color (green "no codes",
        // gray info) keeps it on the icon only: there the color means something.
        // One label with its own background: fewer objects, nothing to re-align.
        lv_color_t chip_fg = p.text;
        if (color) {
            lv_color_t base = lv_color_hex(color);
            chip_fg = p.dark ? lv_color_mix(base, lv_color_white(), 215) : lv_color_mix(base, lv_color_black(), 200);
        }
        lv_obj_t* ic = ui::label(r, icon, chip_fg, FONT_ICON_S);
        lv_obj_set_size(ic, 32, 32);
        lv_obj_set_style_radius(ic, 9, 0);
        lv_obj_set_style_bg_color(ic, p.surface3, 0);
        lv_obj_set_style_bg_opa(ic, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(ic, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_pad_top(ic, (32 - lv_font_get_line_height(FONT_ICON_S)) / 2, 0);
    }

    lv_obj_t* texts = ui::box(r);
    lv_obj_set_height(texts, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(texts, 50, 0);
    lv_obj_set_style_pad_ver(texts, 9, 0);
    // Growing to fit, with 100 % wide labels inside, first laid the labels out
    // 0 px wide (one letter per line)
    int32_t texts_w = card_w > 0 ? card_w - 28 - (icon ? 32 + 14 : 0) : -1;
    if (texts_w > 0) lv_obj_set_width(texts, texts_w);
    else lv_obj_set_flex_grow(texts, 1);
    lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(texts, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(texts, 1, 0);
    if (!first) {
        lv_obj_set_style_border_side(texts, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_color(texts, p.outline, 0);
        lv_obj_set_style_border_width(texts, 1, 0);
    }

    int32_t label_w = texts_w > 0 ? texts_w : lv_pct(100);
    lv_obj_t* t = ui::label(texts, title, p.text, FONT_BODY);
    lv_obj_set_width(t, label_w);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    if (summary) {
        lv_obj_t* s = ui::label(texts, summary, p.text_dim, FONT_SMALL);
        lv_obj_set_width(s, label_w);
        lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
        if (summary_out) *summary_out = s;
    }
    return r;
}

// Puts a chevron / switch / value at the right end of a row, inside the texts
// box so the row separator runs under it to the edge
void trailing(lv_obj_t* row, lv_obj_t* obj, int width) {
    lv_obj_t* texts = lv_obj_get_child(row, -1);
    if (lv_obj_get_parent(obj) == row && texts == obj) texts = lv_obj_get_child(row, -2);
    lv_obj_set_parent(obj, texts);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_style_pad_right(texts, width + 10, 0);
    int32_t texts_w = lv_obj_get_style_width(texts, 0);
    if (LV_COORD_IS_PX(texts_w))  // pixel-wide labels (make_row): keep them clear of it
        for (uint32_t i = 0; i < lv_obj_get_child_count(texts); i++) {
            lv_obj_t* c = lv_obj_get_child(texts, i);
            if (c != obj && lv_obj_check_type(c, &lv_label_class)) lv_obj_set_width(c, texts_w - width - 10);
        }
    lv_obj_align(obj, LV_ALIGN_RIGHT_MID, width + 10, 0);  // into the padding kept free for it
}

void style_slider(lv_obj_t* s) {
    auto& p = theme::p();
    lv_obj_set_style_bg_color(s, p.surface3, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, p.accent, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, p.accent, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(s, 0, LV_PART_KNOB);
    lv_obj_set_style_outline_width(s, 0, LV_PART_KNOB | LV_STATE_FOCUS_KEY);
    lv_obj_set_style_anim_duration(s, theme::ANIM_FAST, 0);
}

} // namespace

void ui::on_event(lv_obj_t* obj, lv_event_code_t code, std::function<void(lv_event_t*)> fn) {
    auto* h = new Holder{std::move(fn)};
    lv_obj_add_event_cb(obj, dispatch, code, h);
    lv_obj_add_event_cb(obj, cleanup, LV_EVENT_DELETE, h);
}

void ui::on_click(lv_obj_t* obj, std::function<void()> fn) {
    on_event(obj, LV_EVENT_CLICKED, [fn = std::move(fn)](lv_event_t*) { fn(); });
}

lv_obj_t* ui::box(lv_obj_t* parent) {
    lv_obj_t* b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    return b;
}

lv_obj_t* ui::label(lv_obj_t* parent, const char* text, lv_color_t color, const lv_font_t* font) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_font(l, font, 0);
    return l;
}

lv_obj_t* ui::icon_tile(lv_obj_t* parent, const char* icon, int size, lv_color_t bg,
                        lv_color_t fg, const lv_font_t* font) {
    lv_obj_t* c = box(parent);
    lv_obj_set_size(c, size, size);
    lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);  // circular system icon container
    // Keep icon tiles flat and tactile. Gradients, highlights and bright
    // outlines are what made the old set look like a downloaded launcher pack.
    lv_obj_set_style_bg_color(c, bg, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(c, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_t* ic = label(c, icon, fg, font);
    lv_obj_center(ic);
    return c;
}

void ui::glass(lv_obj_t* obj, int radius) {
    auto& p = theme::p();
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_color(obj, p.glass, 0);
    lv_obj_set_style_bg_opa(obj, p.glass_opa, 0);
    // Keep the fill flat: a gradient on the panel's 16-bit display produces
    // visible horizontal bands. The glass effect comes from the tint and the
    // crisp edge, which stays smooth and is cheaper to redraw while swiping.
    lv_obj_set_style_bg_grad_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(obj, p.glass_edge, 0);
    lv_obj_set_style_border_opa(obj, p.glass_edge_opa, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
}

std::string ui::upper(std::string text) {
    for (char& c : text)
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    return text;
}

void ui::anim_translate_y(lv_obj_t* obj, int32_t from, int32_t to, uint32_t ms,
                          lv_anim_completed_cb_t done) {
    run(obj, set_ty, from, to, ms, 0, done);
}

void ui::anim_translate_x(lv_obj_t* obj, int32_t from, int32_t to, uint32_t ms,
                          lv_anim_completed_cb_t done) {
    run(obj, set_tx, from, to, ms, 0, done);
}

void ui::anim_fade(lv_obj_t* obj, lv_opa_t from, lv_opa_t to, uint32_t ms, uint32_t delay) {
    if (delay) set_opa(obj, from);
    run(obj, set_opa, from, to, ms, delay, nullptr);
}

namespace {

// Backgrounds as RGB565 pictures (PSRAM on the board), made again only when
// their colors change: the wallpaper (slot 0, 480x480, ~460 KB) and the
// notification shade (slot 1). The shade's is a plain top-to-bottom gradient,
// the same in every column but for the 4x4 dither, so only a TILE_W wide
// strip of it is kept (115 KB instead of 460 KB: PSRAM ran out for the screen
// pictures of the slides) and drawn side by side (LV_IMAGE_ALIGN_TILE). Three colors blended with smoothstep,
// for the wallpaper a soft light from the top and a light vignette, then a 4x4
// ordered dither when going to 16-bit so the steps between shades don't show
// as bands. Drawn like a photo: the glow and vignette cost nothing per frame.
struct Baked {
    lv_image_dsc_t dsc;
    uint16_t* pixels = nullptr;
    int w = SCREEN_W;
    uint32_t key[6] = {1, 1, 1, 1, 1, 1};  // never real colors: bake on first use
};
Baked baked[2];

// Light added where `f` (0..1) says, as a screen blend: never darker, never past white
inline void screen_add(float c[3], const float g[3], float f) {
    for (int k = 0; k < 3; k++) c[k] += (255 - c[k]) * (g[k] / 255) * f;
}

// Colored light that keeps its saturation: the pixel moves towards the glow color
inline void tint_to(float c[3], const float g[3], float f) {
    for (int k = 0; k < 3; k++) c[k] += (g[k] - c[k]) * f;
}

// Soft round glow: full in the middle, gone at radius r (no hard edge, cheap: no exp)
inline float blob(float dx, float dy, float r2) {
    float q = 1 - (dx * dx + dy * dy) / r2;
    return q > 0 ? q * q * q : 0;
}

// Baked pictures are kept in flash (cache/bg<slot>_<colors>.raw): drawing the
// wallpaper took ~1 s at every boot and theme change, reading it back ~0.1 s
constexpr int TILE_W = 120;  // a multiple of the 4 px dither; 4 tiles across the screen
size_t baked_bytes(const Baked& b) { return (size_t)b.w * SCREEN_H * 2; }
constexpr const char* CACHE_DIR = "cache";

std::string cache_path(int slot, const uint32_t* key) {
    uint32_t h = 2166136261u;  // FNV-1a of the colors
    for (int i = 0; i < 6; i++)
        for (int k = 0; k < 4; k++) h = (h ^ ((key[i] >> (k * 8)) & 0xFF)) * 16777619u;
    char name[40];
    snprintf(name, sizeof(name), "%s/bg%d_%08x.raw", CACHE_DIR, slot, (unsigned)h);
    return name;
}

bool load_cached(const std::string& path, uint16_t* pixels, size_t bytes) {
    std::string data;
    if (!hal::data_read(path.c_str(), data) || data.size() != bytes) return false;
    memcpy(pixels, data.data(), bytes);
    return true;
}

// Written a few seconds later (a flash write blocks the UI for a moment: not
// in the middle of a theme switch or the boot). Keeps two per slot (light and
// dark), drops the oldest others.
void save_cached(int slot, const std::string& path) {
    struct Job {
        int slot;
        std::string path;
    };
    auto* job = new Job{slot, path};
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        auto* j = (Job*)lv_timer_get_user_data(t);
        lv_timer_delete(t);
        Baked& b = baked[j->slot];
        if (b.pixels && cache_path(j->slot, b.key) == j->path) {  // still the same picture
            std::string prefix = "bg" + std::to_string(j->slot) + "_";
            int kept = 0;
            for (const auto& f : hal::data_list(CACHE_DIR))  // at most one other of this slot stays
                if (!f.dir && f.name.compare(0, prefix.size(), prefix) == 0 &&
                    std::string(CACHE_DIR) + "/" + f.name != j->path && kept++ >= 1)
                    hal::data_remove((std::string(CACHE_DIR) + "/" + f.name).c_str());
            hal::data_write(j->path.c_str(), std::string((const char*)b.pixels, baked_bytes(b)));
        }
        delete j;
    }, 4000, job);
    lv_timer_set_repeat_count(t, 1);
}

const lv_image_dsc_t* finish(Baked& b) {
    b.dsc = {};
    b.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    b.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    b.dsc.header.w = b.w;
    b.dsc.header.h = SCREEN_H;
    b.dsc.header.stride = b.w * 2;
    b.dsc.data_size = baked_bytes(b);
    b.dsc.data = (const uint8_t*)b.pixels;
    lv_image_cache_drop(&b.dsc);  // same address, new picture
    return &b.dsc;
}

// The wallpaper (slot 0): the three-color gradient, two large colored glows,
// two soft light ribbons flowing across, a light from the top, darker corners
// and fine grain; the notification shade (slot 1): the gradient only.
const lv_image_dsc_t* bake(int slot, lv_color_t top, lv_color_t mid, lv_color_t bottom, bool art,
                           lv_color_t glow_a = {}, lv_color_t glow_b = {}) {
    Baked& b = baked[slot];
    uint32_t want[6] = {lv_color_to_u32(top), lv_color_to_u32(mid), lv_color_to_u32(bottom), art,
                        lv_color_to_u32(glow_a), lv_color_to_u32(glow_b)};
    if (b.pixels && memcmp(b.key, want, sizeof(want)) == 0) return &b.dsc;
    memcpy(b.key, want, sizeof(want));
    b.w = art ? SCREEN_W : TILE_W;  // no artwork: every column is the same
    if (!b.pixels) b.pixels = (uint16_t*)malloc(baked_bytes(b));
    if (!b.pixels) return nullptr;

    uint32_t started = lv_tick_get();
    std::string path = cache_path(slot, want);
    if (load_cached(path, b.pixels, baked_bytes(b))) {
        if (art) logs::add("ui", "wallpaper loaded in %u ms", (unsigned)lv_tick_elaps(started));
        return finish(b);
    }
    static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const lv_color_t stops[3] = {top, mid, bottom};
    const float W = SCREEN_W, H = SCREEN_H, cx = W / 2;
    const float max_d2 = cx * cx + (H / 2) * (H / 2);
    const float ga[3] = {(float)glow_a.red, (float)glow_a.green, (float)glow_a.blue};
    const float gb[3] = {(float)glow_b.red, (float)glow_b.green, (float)glow_b.blue};
    // Ribbon light: the glow color lifted towards white
    float ra[3], rb[3];
    for (int k = 0; k < 3; k++) ra[k] = ga[k] + (255 - ga[k]) * 0.55f, rb[k] = gb[k] + (255 - gb[k]) * 0.45f;
    // Ribbon centers per column: gentle waves rising to the right
    // Scratch buffers on the heap (big ones land in PSRAM), not static: as
    // statics they held ~10 KB of internal RAM all the time for a picture
    // that is made now and then
    std::vector<float> waves(art ? SCREEN_W * 2 : 0);
    float* wave_a = waves.data();
    float* wave_b = wave_a + (art ? SCREEN_W : 0);
    if (art)
        for (int x = 0; x < SCREEN_W; x++) {
            float u = x / W;
            // Diagonal sweeps from low left to high right, gently waving
            wave_a[x] = H * 0.86f - u * H * 0.62f + 30 * sinf(u * 6.2832f * 0.9f + 0.4f);
            wave_b[x] = H * 0.98f - u * H * 0.50f + 24 * sinf(u * 6.2832f * 1.2f + 2.2f);
        }
    // The artwork is smooth: it's worked out on a half-size grid (a quarter of
    // the work) and blended up to full size; grain and dithering stay per pixel.
    constexpr int HW = SCREEN_W / 2 + 1;  // +1: the last column to blend towards
    auto art_row = [&](int hy, float (*row_out)[3]) {
        float y = std::min(hy * 2 + 0.5f, H - 1);
        float t = y / (H - 1) * 2;  // 0..2 across the two halves
        int seg = t < 1 ? 0 : 1;
        float f = t - seg;
        f = f * f * (3 - 2 * f);  // smoothstep: no visible kink at the middle color
        const lv_color_t& a = stops[seg];
        const lv_color_t& c = stops[seg + 1];
        float base[3] = {a.red + (c.red - a.red) * f, a.green + (c.green - a.green) * f, a.blue + (c.blue - a.blue) * f};
        float vy = y - H / 2;
        for (int hx = 0; hx < HW; hx++) {
            float x = std::min(hx * 2 + 0.5f, W - 1);
            float* col = row_out[hx];
            col[0] = base[0], col[1] = base[1], col[2] = base[2];
            if (!art) continue;
            float dx = x - cx;
            int xi = (int)x;
            // Colored glows: high left, low right, a faint touch top right
            tint_to(col, ga, 0.78f * blob(x - W * 0.08f, y - H * 0.18f, 270.0f * 270.0f));
            tint_to(col, gb, 0.74f * blob(x - W * 0.96f, y - H * 0.84f, 300.0f * 300.0f));
            tint_to(col, gb, 0.35f * blob(x - W * 0.90f, y - H * 0.02f, 170.0f * 170.0f));
            // Ribbons: a bright thin core inside a colored halo
            float da = (y - wave_a[xi]) / 9, db = (y - wave_b[xi]) / 7;
            float ha = (y - wave_a[xi]) / 60, hb = (y - wave_b[xi]) / 45;
            float fade_a = 0.25f + 0.75f * (x / W), fade_b = 1 - 0.7f * (x / W);  // they fade in / out across
            tint_to(col, ga, fade_a * 0.45f / (1 + ha * ha));
            tint_to(col, gb, fade_b * 0.40f / (1 + hb * hb));
            screen_add(col, ra, fade_a * 0.55f / (1 + da * da));
            screen_add(col, rb, fade_b * 0.40f / (1 + db * db));
            // Soft light from the top
            float g = 1 - (dx * dx + (y - H * 0.08f) * (y - H * 0.08f)) / (380.0f * 380.0f);
            if (g > 0) {
                const float white[3] = {255, 255, 255};
                screen_add(col, white, g * g * 0.06f);
            }
            float v = 1 - 0.30f * (dx * dx + vy * vy) / max_d2;  // darker corners
            col[0] *= v, col[1] *= v, col[2] *= v;
        }
    };
    std::vector<float> row_buf(2 * HW * 3);
    float (*rows[2])[3] = {reinterpret_cast<float (*)[3]>(row_buf.data()),
                           reinterpret_cast<float (*)[3]>(row_buf.data() + HW * 3)};
    int have[2] = {-1, -1};  // half-grid row held in each buffer
    uint32_t seed = 0x9E3779B9u;
    for (int y = 0; y < SCREEN_H; y++) {
        // The two half-grid rows around this pixel row
        float fy = std::max(0.0f, (y - 0.5f) / 2);
        int h0 = (int)fy, h1 = std::min(h0 + 1, SCREEN_H / 2);
        float wy = fy - h0;
        auto row_for = [&](int h) -> float (*)[3] {
            for (int k = 0; k < 2; k++)
                if (have[k] == h) return rows[k];
            int k = have[0] == h0 || have[0] == h1 ? 1 : 0;  // reuse the buffer not needed now
            art_row(h, rows[k]);
            have[k] = h;
            return rows[k];
        };
        float (*r0)[3] = row_for(h0);
        float (*r1)[3] = row_for(h1);
        uint16_t* out = b.pixels + y * b.w;
        for (int x = 0; x < b.w; x++) {
            float fx = std::max(0.0f, (x - 0.5f) / 2);
            int x0 = (int)fx;
            int x1 = std::min(x0 + 1, HW - 1);
            float wx = fx - x0;
            float grain = 0;
            if (art) {
                // Film grain: tiny random steps, so big smooth areas don't look flat
                seed ^= seed << 13;
                seed ^= seed >> 17;
                seed ^= seed << 5;
                grain = ((seed >> 24) / 255.0f - 0.5f) * 5.0f;
            }
            float th = (BAYER[y & 3][x & 3] + 0.5f) / 16;
            int px[3];
            for (int k = 0; k < 3; k++) {
                float top_v = r0[x0][k] + (r0[x1][k] - r0[x0][k]) * wx;
                float bot_v = r1[x0][k] + (r1[x1][k] - r1[x0][k]) * wx;
                float val = top_v + (bot_v - top_v) * wy + grain;
                int levels = k == 1 ? 63 : 31;
                int q = (int)(val * levels / 255 + th);
                px[k] = q < 0 ? 0 : q > levels ? levels : q;
            }
            out[x] = (uint16_t)(px[0] << 11 | px[1] << 5 | px[2]);
        }
    }
    if (art) logs::add("ui", "wallpaper drawn in %u ms", (unsigned)lv_tick_elaps(started));
    save_cached(slot, path);
    return finish(b);
}

} // namespace

const lv_image_dsc_t* ui::shade_background(lv_color_t top, lv_color_t mid, lv_color_t bottom) {
    return bake(1, top, mid, bottom, false);
}

const lv_image_dsc_t* ui::overlay_background(lv_color_t* flat) {
    auto& p = theme::p();
    lv_color_t base = p.dark ? lv_color_black() : lv_color_white();
    lv_color_t top = lv_color_mix(p.wallpaper_top, base, p.dark ? 90 : 60);
    lv_color_t mid = lv_color_mix(p.wallpaper_mid, base, p.dark ? 70 : 52);
    lv_color_t bottom = lv_color_mix(p.wallpaper_bottom, base, p.dark ? 60 : 46);
    if (flat) *flat = mid;
    return shade_background(top, mid, bottom);
}

void ui::release_wallpaper() {
    for (Baked& b : baked) {
        if (!b.pixels) continue;
        lv_image_cache_drop(&b.dsc);
        free(b.pixels);
        b.pixels = nullptr;
        b.dsc.data = nullptr;  // screens that point at it see "no picture" (os slides)
        b.dsc.header.w = 0;
        b.key[0] = 1;  // bake again next time
    }
}

void ui::on_double_tap(lv_obj_t* obj, std::function<void()> fn) {
    auto last = std::make_shared<uint32_t>(0);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    on_event(obj, LV_EVENT_SHORT_CLICKED, [obj, last, fn](lv_event_t* e) {
        if (lv_event_get_target_obj(e) != obj) return;
        uint32_t now = lv_tick_get();
        if (*last && now - *last < 350) {
            *last = 0;
            fn();
        } else {
            *last = now;
        }
    });
}

void ui::wallpaper(lv_obj_t* scr) {
    auto& p = theme::p();
    const lv_image_dsc_t* photo = settings::wallpaper() == theme::WALLPAPER_PHOTO ? media::wallpaper() : nullptr;
    if (photo) {
        lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
        lv_obj_t* img = lv_image_create(scr);
        lv_obj_add_flag(img, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(img, 0, 0);
        lv_image_set_src(img, photo);
        lv_obj_set_user_data(scr, (void*)photo);  // the screen's background picture (os slides)
        return;
    }
    // Baked once into a dithered image: a plain 16-bit gradient shows bands on the panel
    lv_obj_set_style_bg_color(scr, p.wallpaper_mid, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_t* img = lv_image_create(scr);
    lv_obj_add_flag(img, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(img, 0, 0);
    const lv_image_dsc_t* bg =
        bake(0, p.wallpaper_top, p.wallpaper_mid, p.wallpaper_bottom, true, p.wallpaper_glow_a, p.wallpaper_glow_b);
    lv_image_set_src(img, bg);
    lv_obj_set_user_data(scr, (void*)bg);  // the screen's background picture (os slides)
}

lv_obj_t* ui::card(lv_obj_t* parent, const char* title) {
    auto& p = theme::p();
    if (title) {  // small gray capitals above the group
        lv_obj_t* cap = label(parent, upper(title).c_str(), p.text_dim, FONT_SMALL);
        lv_obj_set_style_text_letter_space(cap, 1, 0);
        lv_obj_set_style_pad_left(cap, 16, 0);
        lv_obj_set_style_pad_top(cap, 14, 0);
        lv_obj_set_style_pad_bottom(cap, 0, 0);
    }
    lv_obj_t* c = box(parent);
    int32_t w = known_content_width(parent);  // pixels when known: fewer layout passes (make_row)
    lv_obj_set_size(c, w > 0 ? w : lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, p.surface, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, p.outline, 0);
    lv_obj_set_style_border_opa(c, 170, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_radius(c, theme::RADIUS_M, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    return c;
}

void ui::clip_card_while_pressed(lv_obj_t* row) {
    auto cb = [](lv_event_t* e) {
        lv_obj_t* card = lv_obj_get_parent((lv_obj_t*)lv_event_get_current_target(e));
        if (card) lv_obj_set_style_clip_corner(card, lv_event_get_code(e) == LV_EVENT_PRESSED, 0);
    };
    lv_obj_add_event_cb(row, cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(row, cb, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(row, cb, LV_EVENT_PRESS_LOST, nullptr);
}

lv_obj_t* ui::row(lv_obj_t* card, const char* icon, const char* title, const char* summary,
                  uint32_t color) {
    return make_row(card, icon, title, summary, color, nullptr);
}

lv_obj_t* ui::row_nav(lv_obj_t* card, const char* icon, const char* title,
                      std::function<void()> fn, const char* summary, uint32_t color) {
    auto& p = theme::p();
    lv_obj_t* r = row(card, icon, title, summary, color);
    lv_obj_t* more = label(r, ICON_CHEVRON_RIGHT, p.text_dim, FONT_ICON_S);
    lv_obj_set_style_text_opa(more, LV_OPA_70, 0);
    trailing(r, more, 18);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, p.surface2, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
    clip_card_while_pressed(r);
    on_click(r, std::move(fn));
    return r;
}

lv_obj_t* ui::row_value(lv_obj_t* card, const char* icon, const char* title, const char* value) {
    lv_obj_t* v = nullptr;
    make_row(card, icon, title, value, 0, &v);
    return v;
}

void ui::style_switch(lv_obj_t* sw) {
    auto& p = theme::p();
    lv_obj_set_size(sw, 52, 32);
    // Track
    lv_obj_set_style_bg_color(sw, p.surface3, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(sw, p.text_dim, LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, 2, LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, 0, LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sw, p.accent, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_INDICATOR | LV_STATE_CHECKED);
    // Thumb: small when off, big when on
    lv_obj_set_style_bg_color(sw, p.text_dim, LV_PART_KNOB);
    lv_obj_set_style_bg_color(sw, p.on_accent, LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(sw, -8, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sw, -4, LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_set_style_shadow_width(sw, 0, LV_PART_KNOB);
    lv_obj_set_style_outline_width(sw, 0, LV_STATE_FOCUS_KEY);
    lv_obj_set_style_anim_duration(sw, theme::ANIM_FAST, 0);
}

lv_obj_t* ui::row_switch(lv_obj_t* card, const char* icon, const char* title, bool on,
                         std::function<void(bool)> fn, const char* summary) {
    lv_obj_t* r = row(card, icon, title, summary);
    lv_obj_t* sw = lv_switch_create(r);
    style_switch(sw);
    trailing(r, sw, 52);
    lv_obj_remove_flag(sw, LV_OBJ_FLAG_GESTURE_BUBBLE);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    on_event(sw, LV_EVENT_VALUE_CHANGED, [fn = std::move(fn)](lv_event_t* e) {
        fn(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
    });
    // Tapping anywhere on the row toggles the switch, like Android
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    on_click(r, [sw] {
        if (lv_obj_has_state(sw, LV_STATE_CHECKED)) lv_obj_remove_state(sw, LV_STATE_CHECKED);
        else lv_obj_add_state(sw, LV_STATE_CHECKED);
        lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, nullptr);
    });
    return sw;
}

lv_obj_t* ui::row_dropdown(lv_obj_t* card, const char* icon, const char* title,
                           const char* options, int selected, std::function<void(int)> fn) {
    auto& p = theme::p();
    lv_obj_t* r = row(card, icon, title);
    lv_obj_t* dd = lv_dropdown_create(r);
    lv_dropdown_set_options(dd, options);
    lv_dropdown_set_selected(dd, selected);
    lv_dropdown_set_symbol(dd, ICON_EXPAND_MORE);
    lv_obj_set_width(dd, 150);
    trailing(r, dd, 150);
    lv_obj_set_style_bg_color(dd, p.surface2, 0);
    lv_obj_set_style_border_width(dd, 0, 0);
    lv_obj_set_style_radius(dd, theme::RADIUS_M, 0);
    lv_obj_set_style_text_color(dd, p.text, 0);
    lv_obj_set_style_text_font(dd, FONT_BODY, 0);
    lv_obj_t* list = lv_dropdown_get_list(dd);
    lv_obj_set_style_bg_color(list, p.surface2, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_radius(list, theme::RADIUS_M, 0);
    lv_obj_set_style_text_color(list, p.text, 0);
    lv_obj_set_style_text_font(list, FONT_BODY, 0);
    lv_obj_set_style_bg_color(list, p.accent_container, LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(list, p.on_accent_container, LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_remove_flag(dd, LV_OBJ_FLAG_GESTURE_BUBBLE);
    on_event(dd, LV_EVENT_VALUE_CHANGED, [fn = std::move(fn)](lv_event_t* e) {
        fn((int)lv_dropdown_get_selected(lv_event_get_target_obj(e)));
    });
    return dd;
}

lv_obj_t* ui::slider(lv_obj_t* card, int min, int max, int value, std::function<void(int)> fn) {
    lv_obj_t* wrap = box(card);
    lv_obj_set_size(wrap, lv_pct(100), 56);
    lv_obj_set_style_pad_hor(wrap, 24, 0);

    lv_obj_t* s = lv_slider_create(wrap);
    lv_obj_set_width(s, lv_pct(100));
    lv_obj_set_height(s, 12);
    lv_obj_center(s);
    style_slider(s);
    lv_obj_set_style_pad_all(s, 6, LV_PART_KNOB);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_GESTURE_BUBBLE);  // dragging must not trigger swipe-back
    lv_obj_set_ext_click_area(s, 16);
    on_event(s, LV_EVENT_VALUE_CHANGED, [fn = std::move(fn)](lv_event_t* e) {
        fn(lv_slider_get_value(lv_event_get_target_obj(e)));
    });
    return s;
}

lv_obj_t* ui::pill_slider(lv_obj_t* parent, const char* icon, int min, int max, int value,
                          std::function<void(int)> fn) {
    auto& p = theme::p();
    lv_obj_t* s = lv_slider_create(parent);
    lv_obj_set_size(s, lv_pct(100), 52);
    style_slider(s);
    lv_obj_set_style_radius(s, theme::RADIUS_M, LV_PART_MAIN);
    lv_obj_set_style_radius(s, theme::RADIUS_M, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s, LV_OPA_TRANSP, LV_PART_KNOB);
    // Extra range below `min` keeps the filled part wide enough to hold the icon
    int lead = (max - min) / 7;
    lv_slider_set_range(s, min - lead, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_GESTURE_BUBBLE);

    lv_obj_t* ic = label(s, icon, p.on_accent, FONT_ICON);
    lv_obj_align(ic, LV_ALIGN_LEFT_MID, 14, 0);
    // The level as a number at the right end, so a full pill still reads as "100 %"
    lv_obj_t* pct = label(s, "", p.text, FONT_LABEL);
    lv_obj_align(pct, LV_ALIGN_RIGHT_MID, -16, 0);
    auto show_pct = [pct, min, max](int v) {
        int level = (LV_CLAMP(v, min, max) - min) * 100 / LV_MAX(1, max - min);
        lv_label_set_text_fmt(pct, "%d%%", level);
        // Over the filled part near the end: the fill's text color
        lv_obj_set_style_text_color(pct, level > 85 ? theme::p().on_accent : theme::p().text, 0);
    };
    show_pct(value);

    // The GT911 reports a short tap as a press/release sequence. Map the
    // pointer ourselves as well as using LVGL's knob handling so the wide
    // glass control remains reliable on the physical panel, including taps
    // on the filled area and drags that start over the icon.
    auto track_pointer = [min, max](lv_event_t* e) {
        lv_obj_t* sl = lv_event_get_target_obj(e);
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        lv_area_t area;
        lv_obj_get_coords(sl, &area);
        int width = lv_area_get_width(&area);
        if (width <= 1) return;
        int x = LV_CLAMP(pt.x - area.x1, 0, width - 1);
        int v = min + (max - min) * x / (width - 1);
        lv_slider_set_value(sl, v, LV_ANIM_OFF);
    };
    on_event(s, LV_EVENT_PRESSED, track_pointer);
    on_event(s, LV_EVENT_PRESSING, track_pointer);

    on_event(s, LV_EVENT_VALUE_CHANGED, [fn = std::move(fn), min, show_pct](lv_event_t* e) {
        lv_obj_t* sl = lv_event_get_target_obj(e);
        int v = lv_slider_get_value(sl);
        if (v < min) {
            v = min;
            lv_slider_set_value(sl, v, LV_ANIM_OFF);
        }
        show_pct(v);
        fn(v);
    });
    return s;
}

namespace {
lv_obj_t* make_button(lv_obj_t* parent, const char* text, lv_color_t bg, lv_color_t pressed, lv_color_t fg,
                      std::function<void()> fn) {
    lv_obj_t* b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, lv_pct(100), 48);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, pressed, LV_STATE_PRESSED);
    lv_obj_set_style_radius(b, theme::RADIUS_M, 0);
    // "ICON_X  Text": icon and text as two labels centered on one line. In a
    // single label the icon (from the fallback font) sat higher than the text.
    const unsigned char* t = (const unsigned char*)text;
    bool icon_first = t[0] == 0xEE || t[0] == 0xEF;  // Material Symbols (private use area)
    if (icon_first && t[1] && t[2]) {
        lv_obj_t* row = ui::box(b);
        lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_center(row);
        std::string icon(text, 3), rest(text + 3);
        rest.erase(0, rest.find_first_not_of(' '));
        ui::label(row, icon.c_str(), fg, FONT_ICON_S);
        ui::label(row, rest.c_str(), fg, FONT_TITLE_S);
    } else {
        lv_obj_t* l = ui::label(b, text, fg, FONT_TITLE_S);
        lv_obj_center(l);
    }
    ui::on_click(b, std::move(fn));
    return b;
}
} // namespace

lv_obj_t* ui::button(lv_obj_t* parent, const char* text, lv_color_t color, std::function<void()> fn) {
    // Dark text on light colors (dark theme accents), white on dark ones
    lv_color_t fg = lv_color_luminance(color) > 150 ? lv_color_hex(0x1A1C20) : lv_color_white();
    return make_button(parent, text, color, lv_color_darken(color, 40), fg, std::move(fn));
}

lv_obj_t* ui::tonal_button(lv_obj_t* parent, const char* text, std::function<void()> fn, bool danger) {
    auto& p = theme::p();
    lv_color_t base = danger ? lv_color_hex(DANGER) : p.accent;
    lv_color_t bg = danger ? lv_color_mix(base, p.surface, p.dark ? 56 : 36) : p.accent_container;
    lv_color_t fg = danger ? (p.dark ? lv_color_mix(base, lv_color_white(), 200) : lv_color_mix(base, lv_color_black(), 190))
                           : p.on_accent_container;
    return make_button(parent, text, bg, lv_color_mix(base, bg, 60), fg, std::move(fn));
}

lv_obj_t* ui::empty_state(lv_obj_t* parent, const char* icon, const char* title, const char* hint) {
    auto& p = theme::p();
    lv_obj_t* w = box(parent);
    lv_obj_set_size(w, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(w, 36, 0);
    lv_obj_set_style_pad_bottom(w, 20, 0);
    lv_obj_set_style_pad_row(w, 6, 0);
    lv_obj_set_flex_flow(w, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(w, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* t = icon_tile(w, icon, 80, p.surface2, p.accent, FONT_ICON_L);
    lv_obj_set_style_margin_bottom(t, 10, 0);
    label(w, title, p.text, FONT_TITLE);
    lv_obj_t* h = label(w, hint, p.text_dim, FONT_BODY);
    lv_obj_set_width(h, lv_pct(80));
    lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    return w;
}

lv_obj_t* ui::notice(lv_obj_t* parent, const char* icon, const char* title, const char* text, uint32_t color) {
    auto& p = theme::p();
    lv_color_t c = lv_color_hex(color);
    lv_obj_t* n = box(parent);
    lv_obj_set_size(n, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(n, lv_color_mix(c, p.surface, p.dark ? 36 : 28), 0);
    lv_obj_set_style_bg_opa(n, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(n, c, 0);
    lv_obj_set_style_border_opa(n, LV_OPA_40, 0);
    lv_obj_set_style_border_width(n, 1, 0);
    lv_obj_set_style_radius(n, theme::RADIUS_M, 0);
    lv_obj_set_style_pad_all(n, 14, 0);
    lv_obj_set_style_pad_column(n, 12, 0);
    lv_obj_set_flex_flow(n, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(n, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    icon_tile(n, icon, 32, c, lv_color_white(), FONT_ICON_S);
    lv_obj_t* texts = box(n);
    lv_obj_set_height(texts, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(texts, 1);
    lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(texts, 2, 0);
    label(texts, title, p.text, FONT_TITLE_S);
    lv_obj_t* body = label(texts, text, p.text_dim, FONT_SMALL);
    lv_obj_set_width(body, lv_pct(100));
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    return n;
}

lv_obj_t* ui::text_button(lv_obj_t* parent, const char* text, std::function<void()> fn) {
    auto& p = theme::p();
    lv_obj_t* b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 40);
    lv_obj_set_style_pad_hor(b, 16, 0);
    lv_obj_set_style_radius(b, theme::RADIUS_M, 0);
    lv_obj_set_style_bg_color(b, p.accent, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_t* l = label(b, text, p.accent, FONT_LABEL);
    lv_obj_center(l);
    on_click(b, std::move(fn));
    return b;
}

void ui::coming_soon(lv_obj_t* content, const char* icon, const char* phase, const char* text) {
    auto& p = theme::p();
    lv_obj_set_flex_align(content, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* c = icon_tile(content, icon, 104, p.accent_container, p.on_accent_container,
                              FONT_ICON_XL);
    lv_obj_set_style_margin_bottom(c, 16, 0);
    label(content, phase, p.text, FONT_HEADLINE);
    lv_obj_t* d = label(content, text, p.text_dim, FONT_BODY);
    lv_obj_set_width(d, lv_pct(80));
    lv_obj_set_style_text_align(d, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(d, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_margin_bottom(d, 40, 0);
}

void ui::confirm(const char* title, const char* text, std::function<void()> on_yes) {
    auto& p = theme::p();
    lv_obj_t* scrim = box(lv_layer_top());
    lv_obj_set_size(scrim, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scrim, LV_OPA_50, 0);
    lv_obj_add_flag(scrim, LV_OBJ_FLAG_CLICKABLE);  // blocks touches behind the dialog
    ui::on_click(scrim, [scrim] { lv_obj_delete_async(scrim); });

    lv_obj_t* d = box(scrim);
    lv_obj_add_flag(d, LV_OBJ_FLAG_CLICKABLE);  // taps inside don't close it
    lv_obj_set_size(d, 360, LV_SIZE_CONTENT);
    lv_obj_center(d);
    lv_obj_set_style_bg_color(d, p.surface2, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(d, theme::RADIUS_L, 0);
    lv_obj_set_style_pad_all(d, 24, 0);
    lv_obj_set_style_pad_row(d, 16, 0);
    lv_obj_set_flex_flow(d, LV_FLEX_FLOW_COLUMN);

    label(d, title, p.text, FONT_HEADLINE);
    lv_obj_t* t = label(d, text, p.text_dim, FONT_BODY);
    lv_obj_set_width(t, lv_pct(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);

    lv_obj_t* btns = box(d);
    lv_obj_set_size(btns, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_margin_top(btns, 8, 0);
    lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btns, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(btns, 8, 0);
    text_button(btns, "Cancel", [scrim] { lv_obj_delete_async(scrim); });
    text_button(btns, "OK", [scrim, on_yes = std::move(on_yes)] {
        lv_obj_delete_async(scrim);
        on_yes();
    });

    // Slide the dialog in (a fade would need a full-screen layer, too slow on the ESP32)
    anim_translate_y(d, 40, 0, theme::ANIM_NORMAL);
}

void ui::time_picker(const char* title, int hour, int minute, std::function<void(int, int)> save,
                     std::function<void()> remove) {
    auto& p = theme::p();
    lv_obj_t* scrim = ui::box(lv_layer_top());
    lv_obj_set_size(scrim, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scrim, LV_OPA_50, 0);
    lv_obj_add_flag(scrim, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* d = ui::box(scrim);
    lv_obj_add_flag(d, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(d, 380, LV_SIZE_CONTENT);
    lv_obj_center(d);
    lv_obj_set_style_bg_color(d, p.surface2, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(d, theme::RADIUS_L, 0);
    lv_obj_set_style_pad_all(d, 20, 0);
    lv_obj_set_style_pad_row(d, 12, 0);
    lv_obj_set_flex_flow(d, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(d, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui::label(d, title, p.text, FONT_HEADLINE);

    lv_obj_t* pick = ui::box(d);
    lv_obj_set_size(pick, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(pick, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pick, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(pick, 8, 0);
    lv_obj_t* h = roller(pick, 24, hour);
    ui::label(pick, ":", p.text, FONT_DISPLAY);
    lv_obj_t* m = roller(pick, 60, minute);

    lv_obj_t* btns = ui::box(d);
    lv_obj_set_size(btns, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btns, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (remove) {
        ui::text_button(btns, "Delete", [scrim, remove] {
            lv_obj_delete_async(scrim);
            remove();
        });
        lv_obj_t* spacer = ui::box(btns);  // pushes Cancel / Save to the right
        lv_obj_set_size(spacer, 1, 1);
        lv_obj_set_flex_grow(spacer, 1);
    }
    ui::text_button(btns, "Cancel", [scrim] { lv_obj_delete_async(scrim); });
    ui::text_button(btns, "Save", [scrim, h, m, save] {
        int hh = lv_roller_get_selected(h), mm = lv_roller_get_selected(m);
        lv_obj_delete_async(scrim);
        save(hh, mm);
    });

    ui::anim_translate_y(d, 40, 0, theme::ANIM_NORMAL);
}

lv_obj_t* ui::text_field(lv_obj_t* parent, const char* placeholder) {
    auto& p = theme::p();
    lv_obj_t* ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_obj_set_width(ta, lv_pct(100));
    lv_obj_set_style_text_font(ta, FONT_TITLE, 0);
    lv_obj_set_style_text_color(ta, p.text, 0);
    lv_obj_set_style_text_color(ta, p.text_dim, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(ta, p.surface2, 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ta, 0, 0);
    lv_obj_set_style_radius(ta, theme::RADIUS_M, 0);
    lv_obj_set_style_pad_hor(ta, 20, 0);
    lv_obj_set_style_pad_ver(ta, 14, 0);
    lv_obj_set_style_bg_color(ta, p.accent, LV_PART_CURSOR);
    lv_obj_set_style_border_color(ta, p.accent, LV_PART_CURSOR);
    lv_obj_add_state(ta, LV_STATE_FOCUSED);  // shows the cursor
    return ta;
}

namespace {

constexpr const char* KEY_SHIFT = ICON_KEYBOARD_ARROW_UP;
constexpr auto W1 = (lv_buttonmatrix_ctrl_t)1, W2 = (lv_buttonmatrix_ctrl_t)2,
               W3 = (lv_buttonmatrix_ctrl_t)3, W5 = (lv_buttonmatrix_ctrl_t)5;  // relative key widths

// City search: lowercase letters only
const char* map_simple[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    "z", "x", "c", "v", "b", "n", "m", ICON_BACKSPACE, "\n",
    "-", "'", "space", ICON_SEARCH, ""};
const lv_buttonmatrix_ctrl_t ctrl_simple[] = {
    W1, W1, W1, W1, W1, W1, W1, W1, W1, W1,
    W1, W1, W1, W1, W1, W1, W1, W1, W1,
    W1, W1, W1, W1, W1, W1, W1, W2,
    W1, W1, W5, W2};

// Passwords: letters with shift, plus a digits / symbols page
const char* map_lower[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    KEY_SHIFT, "z", "x", "c", "v", "b", "n", "m", ICON_BACKSPACE, "\n",
    "123", "space", ".", ICON_CHECK, ""};
const char* map_upper[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    KEY_SHIFT, "Z", "X", "C", "V", "B", "N", "M", ICON_BACKSPACE, "\n",
    "123", "space", ".", ICON_CHECK, ""};
const lv_buttonmatrix_ctrl_t ctrl_letters[] = {
    W1, W1, W1, W1, W1, W1, W1, W1, W1, W1,
    W1, W1, W1, W1, W1, W1, W1, W1, W1,
    W2, W1, W1, W1, W1, W1, W1, W1, W2,
    W2, W5, W1, W2};
const char* map_symbols[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "@", "#", "$", "_", "&", "-", "+", "(", ")", "/", "\n",
    "*", "\"", "'", ":", ";", "!", "?", "%", "=", ICON_BACKSPACE, "\n",
    "abc", "space", ",", ICON_CHECK, ""};
const lv_buttonmatrix_ctrl_t ctrl_symbols[] = {
    W1, W1, W1, W1, W1, W1, W1, W1, W1, W1,
    W1, W1, W1, W1, W1, W1, W1, W1, W1, W1,
    W1, W1, W1, W1, W1, W1, W1, W1, W1, W2,
    W2, W5, W1, W2};

void set_page(lv_obj_t* kb, const char** map, const lv_buttonmatrix_ctrl_t* ctrl) {
    lv_buttonmatrix_set_map(kb, map);
    lv_buttonmatrix_set_ctrl_map(kb, ctrl);
}

} // namespace

lv_obj_t* ui::keyboard(lv_obj_t* parent, lv_obj_t* field, std::function<void()> enter, bool full) {
    auto& p = theme::p();
    lv_obj_t* kb = lv_buttonmatrix_create(parent);
    if (full) set_page(kb, map_lower, ctrl_letters);
    else set_page(kb, map_simple, ctrl_simple);
    lv_obj_set_size(kb, SCREEN_W, KEYBOARD_H);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_remove_flag(kb, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_style_bg_color(kb, p.surface2, 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(kb, 0, 0);
    lv_obj_set_style_radius(kb, 0, 0);
    lv_obj_set_style_pad_all(kb, 6, 0);
    lv_obj_set_style_pad_bottom(kb, KEYBOARD_SAFE_BOTTOM, 0);  // the home bar pill lives here
    lv_obj_set_style_pad_gap(kb, 6, 0);
    lv_obj_set_style_text_font(kb, FONT_TITLE, LV_PART_ITEMS);
    lv_obj_set_style_text_color(kb, p.text, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, p.surface, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, p.surface3, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_border_width(kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_radius(kb, theme::RADIUS_S, LV_PART_ITEMS);
    on_event(kb, LV_EVENT_VALUE_CHANGED, [field, enter = std::move(enter)](lv_event_t* e) {
        lv_obj_t* m = lv_event_get_target_obj(e);
        const char* key = lv_buttonmatrix_get_button_text(m, lv_buttonmatrix_get_selected_button(m));
        if (!key) return;
        bool upper = lv_buttonmatrix_get_map(m) == map_upper;
        if (strcmp(key, ICON_BACKSPACE) == 0) lv_textarea_delete_char(field);
        else if (strcmp(key, ICON_SEARCH) == 0 || strcmp(key, ICON_CHECK) == 0) enter();
        else if (strcmp(key, "space") == 0) lv_textarea_add_text(field, " ");
        else if (strcmp(key, KEY_SHIFT) == 0) set_page(m, upper ? map_lower : map_upper, ctrl_letters);
        else if (strcmp(key, "123") == 0) set_page(m, map_symbols, ctrl_symbols);
        else if (strcmp(key, "abc") == 0) set_page(m, map_lower, ctrl_letters);
        else {
            lv_textarea_add_text(field, key);
            if (upper) set_page(m, map_lower, ctrl_letters);  // shift is for one letter
        }
    });
    return kb;
}
