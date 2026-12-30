#include "shell/pinpad.h"
#include "config.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <cmath>
#include <cstdlib>

namespace {

constexpr int KEY = 68;          // round keys
constexpr int KEY_GAP_X = 28;
constexpr int KEY_GAP_Y = 12;
constexpr int DOT = 14;
constexpr uint32_t SLIDE_MS = 240;
constexpr uint32_t AUTO_MS = 140;  // the last dot shows filled before the pad moves on
// Pattern grid
constexpr int GRID = 300;        // square area the finger draws in
constexpr int CELL = GRID / 3;
constexpr int NODE = 18;         // dot size
constexpr int HIT = 36;          // px around a dot's center that joins it
constexpr int LINE_W = 6;
constexpr uint32_t WRONG_MS = 800;  // a refused pattern stays (red) this long
constexpr uint32_t RED = 0xE5484D;

// White on the deep tint (dark mode), dark text on the light tint (light mode)
lv_color_t TEXT, DIM;
lv_opa_t KEY_OPA, KEY_PRESSED_OPA, EDGE_OPA;
lv_color_t EDGE;

void pad_colors() {
    bool dark = theme::p().dark;
    TEXT = dark ? lv_color_white() : lv_color_hex(0x0B1622);
    DIM = dark ? lv_color_hex(0xC8C8C8) : lv_color_hex(0x4E5B69);
    EDGE = dark ? lv_color_white() : lv_color_black();
    KEY_OPA = dark ? 36 : 170;
    KEY_PRESSED_OPA = dark ? 110 : 255;
    EDGE_OPA = dark ? 40 : 18;
}

struct Pad {
    lv_obj_t* root;
    lv_obj_t* body;   // title, dots, message and keys: what rises in
    lv_obj_t* dots;
    lv_obj_t* msg;
    lv_obj_t* ok = nullptr;
    std::string digits;
    int length = 0;   // auto-continue length (0 = OK key)
    bool screen = false;  // its own screen (unlock), not an overlay on lv_layer_top
    bool busy = false;  // checking / leaving: keys ignored
    // Pattern mode
    lv_obj_t* grid = nullptr;
    lv_obj_t* line = nullptr;
    lv_obj_t* nodes[9] = {};
    int path[9] = {};     // joined dots, 0..8
    int path_n = 0;
    bool drawing = false;
    lv_point_precise_t pts[10];  // the path + the finger
    lv_timer_t* clear_timer = nullptr;
    std::function<std::string(const std::string&)> done;
    std::function<void()> cancel;
};

Pad* pad = nullptr;  // the one on screen

int dot_count(const Pad* d) {
    if (d->length) return d->length;
    return LV_MAX(pinpad::MIN_DIGITS, (int)d->digits.size());
}

// Dots are made once (MAX_DIGITS) and only shown / filled here: rebuilding them
// on every key press re-laid out the pad and made typing feel sticky
void paint_dots(Pad* d) {
    int shown = dot_count(d);
    for (int i = 0; i < pinpad::MAX_DIGITS; i++) {
        lv_obj_t* dot = lv_obj_get_child(d->dots, i);
        if (i >= shown) {
            lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_opa(dot, i < (int)d->digits.size() ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}

void shake_x(void* obj, int32_t v) {
    // v: 0..1024 -> a fading wobble, 3 swings
    float t = v / 1024.0f;
    lv_obj_set_style_translate_x((lv_obj_t*)obj, (int32_t)(sinf(t * 6 * 3.14159f) * 14 * (1 - t)), 0);
}

void shake(lv_obj_t* obj) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, shake_x);
    lv_anim_set_values(&a, 0, 1024);
    lv_anim_set_duration(&a, 420);
    lv_anim_start(&a);
}

void submit(Pad* d) {
    if (d->busy) return;
    if (d->digits.size() < (size_t)pinpad::MIN_DIGITS) {
        lv_label_set_text(d->msg, "Enter at least 4 digits");
        shake(d->dots);
        return;
    }
    std::string pin = d->digits;
    d->digits.clear();
    std::string err = d->done(pin);  // may open another pad (e.g. "Confirm PIN")
    if (pad != d) return;
    if (err.empty()) {
        pinpad::close(true);  // slides up, revealing the screen `done` loaded under it
        return;
    }
    lv_label_set_text(d->msg, err.c_str());
    paint_dots(d);
    shake(d->dots);
}

void type(Pad* d, char c) {
    if (d->busy || d->digits.size() >= (size_t)pinpad::MAX_DIGITS) return;
    d->digits += c;
    lv_label_set_text(d->msg, "");
    paint_dots(d);
    if (d->length && (int)d->digits.size() == d->length) {
        d->busy = true;
        lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
            Pad* p = (Pad*)lv_timer_get_user_data(t);
            if (pad != p) return;  // closed meanwhile
            p->busy = false;
            submit(p);
        }, AUTO_MS, d);
        lv_timer_set_repeat_count(t, 1);
    }
}

// ---------- Pattern ----------

lv_point_precise_t node_center(int i) {
    return {(lv_value_precise_t)(i % 3 * CELL + CELL / 2), (lv_value_precise_t)(i / 3 * CELL + CELL / 2)};
}

// Line through the joined dots, to the finger while drawing
void paint_path(Pad* d, const lv_point_t* finger, bool wrong = false) {
    lv_color_t accent = wrong ? lv_color_hex(RED) : theme::p().accent;
    for (int i = 0; i < 9; i++) {
        bool on = false;
        for (int k = 0; k < d->path_n; k++) on = on || d->path[k] == i;
        lv_obj_set_style_bg_color(d->nodes[i], on ? accent : TEXT, 0);
        lv_obj_set_style_outline_color(d->nodes[i], accent, 0);
        lv_obj_set_style_outline_opa(d->nodes[i], on ? 70 : LV_OPA_TRANSP, 0);
    }
    int n = 0;
    for (int k = 0; k < d->path_n; k++) d->pts[n++] = node_center(d->path[k]);
    if (finger && d->path_n) d->pts[n++] = {(lv_value_precise_t)finger->x, (lv_value_precise_t)finger->y};
    lv_obj_set_style_line_color(d->line, accent, 0);
    lv_line_set_points(d->line, d->pts, n);
}

void clear_path(Pad* d) {
    if (d->clear_timer) {
        lv_timer_delete(d->clear_timer);
        d->clear_timer = nullptr;
    }
    d->path_n = 0;
    d->drawing = false;
    paint_path(d, nullptr);
}

bool in_path(const Pad* d, int i) {
    for (int k = 0; k < d->path_n; k++)
        if (d->path[k] == i) return true;
    return false;
}

void join(Pad* d, int i) {
    if (in_path(d, i)) return;
    // A straight line over a dot joins it too (1 -> 3 passes 2), like on a phone
    if (d->path_n) {
        int a = d->path[d->path_n - 1];
        int ax = a % 3, ay = a / 3, bx = i % 3, by = i / 3;
        if ((ax + bx) % 2 == 0 && (ay + by) % 2 == 0) {
            int mid = (ay + by) / 2 * 3 + (ax + bx) / 2;
            if (mid != a && mid != i && !in_path(d, mid)) d->path[d->path_n++] = mid;
        }
    }
    d->path[d->path_n++] = i;
}

// The finger, in the grid's own coordinates
lv_point_t grid_point(Pad* d) {
    lv_point_t pt = {0, 0};
    lv_indev_t* indev = lv_indev_active();
    if (indev) lv_indev_get_point(indev, &pt);
    lv_area_t a;
    lv_obj_get_coords(d->grid, &a);
    pt.x -= a.x1;
    pt.y -= a.y1;
    return pt;
}

void pattern_move(Pad* d) {
    if (d->busy || !d->drawing) return;
    lv_point_t pt = grid_point(d);
    for (int i = 0; i < 9; i++) {
        lv_point_precise_t c = node_center(i);
        if (std::abs(pt.x - (int)c.x) <= HIT && std::abs(pt.y - (int)c.y) <= HIT) {
            join(d, i);
            break;
        }
    }
    paint_path(d, &pt);
}

// Refused: the pattern stays on screen in red for a moment
void pattern_wrong(Pad* d, const std::string& text) {
    lv_label_set_text(d->msg, text.c_str());
    paint_path(d, nullptr, true);
    shake(d->grid);
    if (d->clear_timer) lv_timer_delete(d->clear_timer);
    d->clear_timer = lv_timer_create([](lv_timer_t* t) {
        Pad* p = (Pad*)lv_timer_get_user_data(t);
        p->clear_timer = nullptr;  // one shot: LVGL deletes it
        clear_path(p);
    }, WRONG_MS, d);
    lv_timer_set_repeat_count(d->clear_timer, 1);
}

void pattern_end(Pad* d) {
    if (d->busy || !d->drawing) return;
    d->drawing = false;
    if (d->path_n == 0) return;
    if (d->path_n < pinpad::MIN_PATTERN) return pattern_wrong(d, "Connect at least 4 dots");
    std::string dots;
    for (int k = 0; k < d->path_n; k++) dots += (char)('1' + d->path[k]);
    paint_path(d, nullptr);
    std::string err = d->done(dots);  // may open another pad ("Draw it again")
    if (pad != d) return;
    if (err.empty()) return pinpad::close(true);
    pattern_wrong(d, err);
}

void build_pattern(Pad* d) {
    d->grid = ui::box(d->body);
    lv_obj_set_size(d->grid, GRID, GRID);
    lv_obj_add_flag(d->grid, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(d->grid, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_remove_flag(d->grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(d->grid, LV_OBJ_FLAG_PRESS_LOCK);  // keep the press while the finger wanders outside
    d->line = lv_line_create(d->grid);
    lv_obj_remove_flag(d->line, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(d->line, GRID, GRID);
    lv_obj_set_style_line_width(d->line, LINE_W, 0);
    lv_obj_set_style_line_rounded(d->line, true, 0);
    lv_obj_set_style_line_opa(d->line, 200, 0);
    for (int i = 0; i < 9; i++) {
        lv_obj_t* n = ui::box(d->grid);
        d->nodes[i] = n;
        lv_obj_remove_flag(n, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(n, NODE, NODE);
        lv_obj_set_pos(n, i % 3 * CELL + (CELL - NODE) / 2, i / 3 * CELL + (CELL - NODE) / 2);
        lv_obj_set_style_radius(n, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(n, LV_OPA_COVER, 0);
        lv_obj_set_style_outline_width(n, 10, 0);
        lv_obj_set_style_outline_pad(n, 0, 0);
    }
    paint_path(d, nullptr);
    ui::on_event(d->grid, LV_EVENT_PRESSED, [d](lv_event_t*) {
        if (d->busy) return;
        clear_path(d);  // also a refused one still showing
        lv_label_set_text(d->msg, "");
        d->drawing = true;
        pattern_move(d);
    });
    ui::on_event(d->grid, LV_EVENT_PRESSING, [d](lv_event_t*) { pattern_move(d); });
    ui::on_event(d->grid, LV_EVENT_RELEASED, [d](lv_event_t*) { pattern_end(d); });
    ui::on_event(d->grid, LV_EVENT_PRESS_LOST, [d](lv_event_t*) { pattern_end(d); });
}

lv_obj_t* key(lv_obj_t* grid, const char* text, const lv_font_t* font, bool glass, std::function<void()> fn) {
    lv_obj_t* b = ui::box(grid);
    lv_obj_set_size(b, KEY, KEY);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(b, glass ? KEY_OPA : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(b, glass ? KEY_PRESSED_OPA : 60, LV_STATE_PRESSED);
    if (glass) {
        lv_obj_set_style_border_color(b, EDGE, 0);
        lv_obj_set_style_border_opa(b, EDGE_OPA, 0);
        lv_obj_set_style_border_width(b, 1, 0);
    }
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_center(ui::label(b, text, TEXT, font));
    // React on press, not release: typing feels immediate
    ui::on_event(b, LV_EVENT_PRESSED, [fn = std::move(fn)](lv_event_t*) { fn(); });
    return b;
}

void back_key(Pad* d) {
    if (d->busy) return;
    if (d->digits.empty()) {  // nothing to delete: leave
        auto cancel = d->cancel;
        pinpad::close(true);
        if (cancel) cancel();
        return;
    }
    d->digits.pop_back();
    lv_label_set_text(d->msg, "");
    paint_dots(d);
}

} // namespace

namespace {
Pad* build(lv_obj_t* parent, const char* title, std::function<std::string(const std::string&)> done,
           std::function<void()> cancel, int length, bool pattern) {
    using namespace pinpad;
    auto& p = theme::p();
    pad_colors();
    auto* d = new Pad{};
    pad = d;
    d->done = std::move(done);
    d->cancel = std::move(cancel);
    d->length = length >= MIN_DIGITS && length <= MAX_DIGITS ? length : 0;

    // The home wallpaper itself (gradient with its glow, or the photo) under a
    // soft veil that keeps the keys readable: the pad reads as a layer over
    // the lock screen, not a black page. Shares the home screen's baked image.
    d->root = parent ? parent : ui::box(lv_layer_top());
    d->screen = parent != nullptr;
    lv_obj_remove_flag(d->root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(d->root, SCREEN_W, SCREEN_H);
    ui::wallpaper(d->root);
    if (!d->screen) lv_obj_set_user_data(d->root, nullptr);  // only screens carry their picture (os slides)
    lv_obj_t* veil = ui::box(d->root);
    lv_obj_add_flag(veil, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_remove_flag(veil, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(veil, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(veil, p.dark ? lv_color_black() : lv_color_white(), 0);
    lv_obj_set_style_bg_opa(veil, p.dark ? 90 : 70, 0);
    lv_obj_add_flag(d->root, LV_OBJ_FLAG_CLICKABLE);  // swallow touches
    lv_obj_remove_flag(d->root, LV_OBJ_FLAG_GESTURE_BUBBLE);
    ui::on_event(d->root, LV_EVENT_DELETE, [d](lv_event_t*) {
        if (pad == d) pad = nullptr;
        if (d->clear_timer) lv_timer_delete(d->clear_timer);
        delete d;
    });

    d->body = ui::box(d->root);
    lv_obj_set_size(d->body, SCREEN_W, SCREEN_H);
    lv_obj_set_flex_flow(d->body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(d->body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(d->body, 30, 0);
    lv_obj_set_style_pad_row(d->body, 12, 0);

    lv_obj_t* head = ui::box(d->body);
    lv_obj_set_size(head, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 8, 0);
    ui::label(head, pattern ? ICON_APPS : ICON_LOCK, TEXT, FONT_ICON_S);
    ui::label(head, title, TEXT, FONT_TITLE);

    d->dots = ui::box(d->body);
    lv_obj_set_size(d->dots, LV_SIZE_CONTENT, DOT + 8);
    lv_obj_set_flex_flow(d->dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(d->dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(d->dots, 16, 0);
    for (int i = 0; i < MAX_DIGITS; i++) {
        lv_obj_t* dot = ui::box(d->dots);
        lv_obj_set_size(dot, DOT, DOT);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(dot, 2, 0);
        lv_obj_set_style_border_color(dot, TEXT, 0);
        lv_obj_set_style_bg_color(dot, TEXT, 0);
    }
    d->msg = ui::label(d->body, "", DIM, FONT_SMALL);
    lv_obj_set_style_min_height(d->msg, lv_font_get_line_height(FONT_SMALL), 0);
    paint_dots(d);
    if (pattern) {  // the dot grid instead of the digit dots and keys, Cancel under it
        lv_obj_add_flag(d->dots, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_pad_row(d->body, 8, 0);
        build_pattern(d);
        lv_obj_t* x = key(d->body, ICON_CLOSE, FONT_ICON, false, [d] {
            if (d->busy) return;
            auto cancel = d->cancel;
            pinpad::close(true);
            if (cancel) cancel();
        });
        lv_obj_set_size(x, 52, 52);
        return d;
    }

    lv_obj_t* grid = ui::box(d->body);
    lv_obj_set_size(grid, 3 * KEY + 2 * KEY_GAP_X, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(grid, KEY_GAP_X, 0);
    lv_obj_set_style_pad_row(grid, KEY_GAP_Y, 0);
    for (const char* n : {"1", "2", "3", "4", "5", "6", "7", "8", "9"})
        key(grid, n, FONT_HEADLINE, true, [d, n] { type(d, n[0]); });
    if (d->length) {  // no OK key: [cancel] [0] [backspace]
        key(grid, ICON_CLOSE, FONT_ICON, false, [d] {
            if (d->busy) return;
            auto cancel = d->cancel;
            pinpad::close(true);
            if (cancel) cancel();
        });
        key(grid, "0", FONT_HEADLINE, true, [d] { type(d, '0'); });
        key(grid, ICON_BACKSPACE, FONT_ICON, false, [d] { back_key(d); });
    } else {          // [backspace] [0] [OK]
        key(grid, ICON_BACKSPACE, FONT_ICON, false, [d] { back_key(d); });
        key(grid, "0", FONT_HEADLINE, true, [d] { type(d, '0'); });
        d->ok = key(grid, ICON_CHECK, FONT_ICON, true, [d] { submit(d); });
        lv_obj_set_style_bg_color(d->ok, p.accent, 0);
        lv_obj_set_style_bg_opa(d->ok, LV_OPA_COVER, 0);
        lv_obj_set_style_border_opa(d->ok, LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(d->ok, 0), p.on_accent, 0);
    }

    return d;
}
} // namespace

void pinpad::open(const char* title, std::function<std::string(const std::string&)> done,
                  std::function<void()> cancel, int length, bool pattern) {
    bool replacing = pad != nullptr;  // "New PIN" -> "Confirm PIN": swap the contents in place
    close();
    Pad* d = build(nullptr, title, std::move(done), std::move(cancel), length, pattern);
    // Comes up from the bottom (a second pad replacing the first only swaps its keys in)
    if (replacing) ui::anim_translate_x(d->body, 40, 0, theme::ANIM_NORMAL);
    else ui::anim_translate_y(d->root, SCREEN_H, 0, SLIDE_MS);
}

lv_obj_t* pinpad::create_screen(const char* title, std::function<std::string(const std::string&)> done,
                                std::function<void()> cancel, int length, bool pattern) {
    close();
    lv_obj_t* scr = lv_obj_create(nullptr);
    build(scr, title, std::move(done), std::move(cancel), length, pattern);
    return scr;  // the caller loads it (a slide); it is deleted with the screen
}

// Only the overlay pad covers the screen: screen changes under it need no animation
bool pinpad::is_open() { return pad != nullptr && !pad->screen; }

// Async: close() often runs inside one of the pad's own key handlers
void pinpad::close(bool animate) {
    if (!pad) return;
    lv_obj_t* root = pad->root;
    pad->busy = true;
    bool screen = pad->screen;
    pad = nullptr;
    if (screen) return;  // a screen pad leaves with its screen (the next load slides it away)
    if (!animate) {
        lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
        lv_obj_delete_async(root);  // the DELETE handler frees it
        return;
    }
    // Keeps covering the screen until it is gone, so the screen below never
    // flashes the old page; slides up to reveal what is under it
    lv_obj_remove_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_anim_delete(root, nullptr);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, root);
    lv_anim_set_exec_cb(&a, [](void* o, int32_t v) { lv_obj_set_style_translate_y((lv_obj_t*)o, v, 0); });
    lv_anim_set_values(&a, lv_obj_get_style_translate_y(root, 0), -SCREEN_H);
    lv_anim_set_duration(&a, SLIDE_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_completed_cb(&a, [](lv_anim_t* a) { lv_obj_delete_async((lv_obj_t*)a->var); });
    lv_anim_start(&a);
}
