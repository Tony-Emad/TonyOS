#include "shell/shade.h"
#include "shell/apps.h"
#include "config.h"
#include "core/events.h"
#include "core/logs.h"
#include "shell/os.h"
#include "shell/compose.h"
#include "core/settings.h"
#include "core/powersave.h"
#include "ui/theme.h"
#include "core/timeutil.h"
#include "ui/ui.h"
#include "hal/hal.h"

#include <memory>
#include <string>
#include <vector>

namespace {

constexpr int PAD = 20;
constexpr int TILE_H = 60;      // wide quick-settings pill
constexpr int TILE_GAP = 10;
constexpr int TILE_ICON = 40;   // the round icon well inside it
constexpr int ROW_H = 2 * TILE_H + TILE_GAP;  // two rows of two
constexpr int BRIGHT_H = 44;
constexpr int DISMISS_DX = 140;

// The shade always sits on a deep version of the wallpaper, in light and dark
// mode: white text, frosted glass cards and tiles
// Dark mode: white text and see-through white glass on a deep tint. Light
// mode: dark text and milky glass on a light tint. Set by sh_colors().
lv_color_t SH_TEXT, SH_DIM, SH_ICON_OFF;
lv_color_t SH_GLASS_COLOR, SH_EDGE_COLOR;
lv_opa_t SH_GLASS, SH_GLASS_EDGE;
lv_opa_t SH_CARD;  // notification cards: a bit more solid, easier to read

void sh_colors() {
    bool dark = theme::p().dark;
    SH_TEXT = dark ? lv_color_white() : lv_color_hex(0x0B1622);
    SH_DIM = dark ? lv_color_hex(0xC8C8C8) : lv_color_hex(0x4E5B69);
    SH_ICON_OFF = dark ? lv_color_hex(0x9AA4B0) : lv_color_hex(0x5A6876);
    SH_GLASS_COLOR = lv_color_white();
    SH_EDGE_COLOR = dark ? lv_color_white() : lv_color_black();
    SH_GLASS = dark ? 40 : 150;
    SH_GLASS_EDGE = dark ? 44 : 22;
    SH_CARD = dark ? 56 : 200;
}

void sh_glass(lv_obj_t* o, int radius) {
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, SH_GLASS_COLOR, 0);
    lv_obj_set_style_bg_opa(o, SH_GLASS, 0);
    lv_obj_set_style_border_color(o, SH_EDGE_COLOR, 0);
    lv_obj_set_style_border_opa(o, SH_GLASS_EDGE, 0);
    lv_obj_set_style_border_width(o, 1, 0);
}

lv_obj_t* panel = nullptr;
lv_obj_t* bg_img = nullptr;  // background picture (ui::shade_background)
lv_obj_t* bright = nullptr;  // brightness row, only shown when expanded
lv_obj_t* grid = nullptr;    // tiles: one row when collapsed, all when expanded
lv_obj_t* head = nullptr;    // "Notifications" + Clear all
lv_obj_t* list = nullptr;
lv_obj_t* clear_btn = nullptr;
lv_obj_t* count_lbl = nullptr;  // number of notifications, next to the heading
lv_obj_t* time_lbl = nullptr;
lv_obj_t* date_lbl = nullptr;
lv_timer_t* clock_timer = nullptr;
int notify_token = 0;
int status_token = 0;
// Each toggle's redraw from the current state; true when it changed. The
// panel is built once, so changes made elsewhere (Settings) only show after this.
std::vector<std::function<bool()>> tile_refreshers;
bool opened = false;
bool expanded = false;
int32_t header_pull_y = 0;
bool header_pulling = false;

// Two stages: the first pull shows the row of round toggles and the
// notification list; swiping down again slides the brightness slider in above
// the toggles. t: 0 = collapsed .. 256 = expanded
constexpr int TOP_Y = 72;
constexpr int TILES_Y_COLLAPSED = TOP_Y, TILES_Y_EXPANDED = TOP_Y + BRIGHT_H + 14;
constexpr int HEAD_Y_COLLAPSED = TILES_Y_COLLAPSED + ROW_H + 10;
constexpr int HEAD_Y_EXPANDED = TILES_Y_EXPANDED + ROW_H + 10;
constexpr int LIST_BOTTOM = SCREEN_H - 28;

int32_t mix(int32_t a, int32_t b, int32_t t) { return a + (b - a) * t / 256; }

// While moving, the toggles, heading and list keep their compact places and
// are only shifted (translate): changing the list's height every frame laid
// out all its cards again each frame, the slow and jerky part. Fully expanded,
// they take their real places (the list gets its shorter height once).
void place(bool exp) {
    int32_t head_y = exp ? HEAD_Y_EXPANDED : HEAD_Y_COLLAPSED;
    lv_obj_set_y(grid, exp ? TILES_Y_EXPANDED : TILES_Y_COLLAPSED);
    lv_obj_set_y(head, head_y);
    lv_obj_set_y(list, head_y + 38);
    lv_obj_set_height(list, LIST_BOTTOM - head_y - 38);
}

void layout(void*, int32_t t) {
    if (!panel) return;
    place(t >= 256);
    int32_t shift = t >= 256 ? 0 : mix(0, TILES_Y_EXPANDED - TILES_Y_COLLAPSED, t);
    for (lv_obj_t* o : {grid, head, list}) lv_obj_set_style_translate_y(o, shift, 0);
    // Brightness slides down out of the header and fades in
    lv_obj_set_style_translate_y(bright, mix(-24, 0, t), 0);
    lv_obj_set_style_opa(bright, (lv_opa_t)LV_MIN(255, t), 0);
    if (t == 0) lv_obj_add_flag(bright, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(bright, LV_OBJ_FLAG_HIDDEN);
}

void invalidate_snapshot();
void refresh_tiles();

void set_expanded(bool on, bool animate = true) {
    if (!panel) return;
    if (on == expanded && animate) return;
    if (on != expanded) invalidate_snapshot();
    expanded = on;
    lv_anim_delete(panel, layout);
    if (!animate) {
        layout(nullptr, on ? 256 : 0);
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, panel);
    lv_anim_set_exec_cb(&a, layout);
    lv_anim_set_values(&a, on ? 0 : 256, on ? 256 : 0);
    lv_anim_set_duration(&a, theme::ANIM_NORMAL);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

lv_obj_t* banner_obj = nullptr;

// ---------- Open / close ----------

// The picture may have been freed for memory while the shade was closed: ask again
void set_background() {
    if (!bg_img) return;
    lv_image_set_src(bg_img, ui::overlay_background());
    // A narrow strip of the gradient, drawn side by side (ui::shade_background)
    lv_obj_set_size(bg_img, SCREEN_W, SCREEN_H);
    lv_image_set_inner_align(bg_img, LV_IMAGE_ALIGN_TILE);
}

// While the shade slides, a picture of it moves instead of the live panel:
// one picture to copy per frame rather than every see-through tile, card and
// label on top of the home screen (20 -> 34 FPS on the board). The live panel
// comes back where the picture stopped. The picture is kept between slides:
//  - closing from fully open copies what the screen shows (~10 ms);
//  - opening uses the kept one, compact, made again (68 ms of rendering) only
//    after the clock, the notifications or the layout changed, and if possible
//    while nobody touches the screen (idle_refresh), so a pull starts at once.
lv_obj_t* proxy = nullptr;
lv_draw_buf_t* snap = nullptr;
bool snap_ok = false;        // shows the panel as it is now
lv_anim_completed_cb_t slide_done = nullptr;

lv_obj_t* moving() { return proxy ? proxy : panel; }

// While the picture slides, the screen below shows only under its bottom edge.
// Drawing the whole live screen under a full-screen picture every frame drew
// most pixels twice (27 FPS on the board). Instead: one copy of what the screen
// showed (taken while the shade was closed, ~10 ms), the real screen hidden,
// and only the uncovered strip of the copy drawn.
lv_draw_buf_t* under_buf = nullptr;
lv_obj_t* under_img = nullptr;
lv_obj_t* under_scr = nullptr;   // the screen the copy shows
lv_obj_t* hidden_scr = nullptr;  // the real screen, hidden meanwhile

void place_under() {
    if (!under_img || !proxy) return;
    int32_t edge = LV_CLAMP(0, SCREEN_H + lv_obj_get_style_translate_y(proxy, 0), SCREEN_H);
    lv_obj_set_y(under_img, edge);
    lv_obj_set_height(under_img, LV_MAX(1, SCREEN_H - edge));
    lv_image_set_offset_y(under_img, -edge);
}

// The shade's picture and the copy under it, straight into the frame buffer
// (hal::compose): ~19 ms a frame instead of LVGL's ~31. The copy is of the
// screen as shown, status bar included: nothing to blend on top.
compose::Session drawing;

// A full-screen picture needs one free block of PSRAM: asked first, a failed
// try logs an LVGL warning every time (idle_refresh tried once a second)
bool room_for_picture() {
    uint32_t largest = hal::mem_info().psram_largest;
    return largest == 0 || largest >= (uint32_t)SCREEN_W * SCREEN_H * 2 + 64;  // 0: unknown (simulator)
}

void compose_frame() {
    int32_t edge = LV_CLAMP(0, SCREEN_H + lv_obj_get_style_translate_y(proxy, 0), SCREEN_H);
    hal::Span sp[2] = {{snap->data, 0, SCREEN_H - edge, 0, 0, SCREEN_W, edge},
                       {under_buf->data, 0, edge, 0, edge, SCREEN_W, SCREEN_H - edge}};
    compose::frame(drawing, sp, 2);
}

void set_moving_y(int32_t y) {
    lv_obj_set_style_translate_y(moving(), y, 0);
    place_under();
    if (drawing.on && proxy) compose_frame();
}

void exec_moving_y(void*, int32_t v) { set_moving_y(v); }

void begin_under() {
    lv_obj_t* scr = lv_screen_active();
    // Closed: hidden, or still above the screen (open() and drag_begin() show
    // it there first; it counted as open, so no copy was ever made)
    bool closed = lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN) || lv_obj_get_style_translate_y(panel, 0) <= -SCREEN_H;
    // A fresh copy when the screen shows (shade closed); else the one taken at
    // the last open, if it shows this same screen
    if (closed) {
        if (!under_buf && room_for_picture()) under_buf = lv_draw_buf_create(SCREEN_W, SCREEN_H, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
        if (!under_buf || under_buf->header.stride != SCREEN_W * 2 || !hal::screen_copy(under_buf->data)) {
            under_scr = nullptr;
            return;
        }
        lv_image_cache_drop(under_buf);
        if (under_scr != scr)  // forget the copy with its screen (a new one may reuse the address)
            ui::on_event(scr, LV_EVENT_DELETE, [scr](lv_event_t*) {
                if (under_scr == scr) under_scr = nullptr;
                if (hidden_scr == scr) hidden_scr = nullptr;
            });
        under_scr = scr;
    }
    if (!under_buf || under_scr != scr) return;
    under_img = lv_image_create(lv_layer_top());
    lv_image_set_src(under_img, under_buf);
    lv_obj_remove_flag(under_img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_background(under_img);  // under the status bar, which shows the same pixels
    lv_obj_add_flag(scr, LV_OBJ_FLAG_HIDDEN);
    hidden_scr = scr;
}

void end_under() {
    if (under_img) lv_obj_delete(under_img);
    under_img = nullptr;
    if (hidden_scr) lv_obj_remove_flag(hidden_scr, LV_OBJ_FLAG_HIDDEN);
    hidden_scr = nullptr;
}

int32_t panel_y() { return lv_obj_get_style_translate_y(moving(), 0); }

void invalidate_snapshot() { snap_ok = false; }

void drop_snapshot() {
    if (!snap || proxy) return;
    lv_image_cache_drop(snap);
    lv_draw_buf_destroy(snap);
    snap = nullptr;
    snap_ok = false;
}

// Renders the panel (as it would look open) into the kept picture
void take_snapshot() {
    if (!panel || proxy) return;
    set_background();  // before the first pull it had none yet (or it was freed for memory)
    bool hidden = lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN);
    int32_t y = lv_obj_get_style_translate_y(panel, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_translate_y(panel, 0, 0);
    lv_obj_update_layout(panel);
    drop_snapshot();
    snap = room_for_picture() ? lv_snapshot_take(panel, LV_COLOR_FORMAT_RGB565) : nullptr;
    snap_ok = snap != nullptr;
    lv_obj_set_style_translate_y(panel, y, 0);
    if (hidden) lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

// Fully open and on screen: the picture is what the panel shows right now
bool copy_screen() {
    if (!panel || lv_obj_get_style_translate_y(panel, 0) != 0 || lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN)) return false;
    if (!snap && room_for_picture()) snap = lv_draw_buf_create(SCREEN_W, SCREEN_H, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
    if (!snap || snap->header.stride != SCREEN_W * 2 || !hal::screen_copy(snap->data)) return false;
    lv_image_cache_drop(snap);
    snap_ok = false;  // shows the expanded / scrolled shade: not for the next pull
    return true;
}

void begin_proxy() {
    if (proxy || !panel) return;
    bool ready = copy_screen();
    if (!ready) {
        if (!snap_ok) take_snapshot();
        ready = snap_ok;
    }
    if (!ready) return;  // no memory: the live panel moves (slower, still works)
    begin_under();
    proxy = lv_image_create(lv_layer_top());
    lv_image_set_src(proxy, snap);
    lv_obj_remove_flag(proxy, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(proxy, 0, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    if (under_img && compose::usable(snap) && compose::usable(under_buf)) compose::begin(drawing, false);
    set_moving_y(lv_obj_get_style_translate_y(panel, 0));
}

// The live panel takes over at the picture's place
void end_proxy() {
    if (!proxy) return;
    int32_t y = lv_obj_get_style_translate_y(proxy, 0);
    compose::end(drawing);  // LVGL draws the live panel from here
    lv_anim_delete(proxy, nullptr);
    lv_obj_delete(proxy);
    proxy = nullptr;
    end_under();
    if (!panel) return;
    lv_obj_set_style_translate_y(panel, y, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

// Stops a slide where it is (the live panel back in its place)
void stop_slide() {
    end_proxy();
    if (panel) lv_anim_delete(panel, nullptr);
}

// Every second: make the picture for the next pull while the shade is closed
// and nobody touches the screen (rendering it stalls the UI for ~68 ms)
void idle_refresh(lv_timer_t*) {
    if (opened || proxy || !panel) return;
    if (lv_display_get_inactive_time(nullptr) < 1500) return;
    refresh_tiles();
    if (!snap_ok) take_snapshot();
}

void free_under() {
    if (!under_buf || under_img) return;
    lv_image_cache_drop(under_buf);
    lv_draw_buf_destroy(under_buf);
    under_buf = nullptr;
    under_scr = nullptr;
}

void hide_when_closed(lv_anim_t*) {
    if (panel && !opened) lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    // The copy of the screen under it: 450 KB of PSRAM, made again (~10 ms) at the next pull
    free_under();
    snap_ok = false;  // it showed the shade as it was (maybe expanded): idle_refresh makes the compact one
}

void slid(lv_anim_t* a) {
    end_proxy();
    if (auto fn = slide_done) {
        slide_done = nullptr;
        fn(a);
    }
}

void slide_to(int32_t target, lv_anim_completed_cb_t done = nullptr) {
    begin_proxy();
    // Shorter travel -> shorter animation, so a nearly-open shade snaps quickly
    int32_t from = panel_y();
    uint32_t ms = theme::ANIM_NORMAL * (uint32_t)LV_ABS(target - from) / SCREEN_H + 120;
    slide_done = done;
    lv_anim_delete(moving(), nullptr);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, moving());
    lv_anim_set_exec_cb(&a, exec_moving_y);
    lv_anim_set_values(&a, from, target);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, slid);
    lv_anim_start(&a);
}

void update_clock(lv_timer_t* = nullptr) {
    if (!time_lbl) return;
    std::string now = timeutil::clock();
    if (now != lv_label_get_text(time_lbl)) invalidate_snapshot();
    lv_label_set_text(time_lbl, now.c_str());
    lv_label_set_text(date_lbl, timeutil::date_long().c_str());
}

// ---------- Quick settings tiles ----------

struct Tile {
    lv_obj_t* obj;    // the pill (the whole of it is the button)
    lv_obj_t* well;   // round well behind the icon
    lv_obj_t* icon;
    lv_obj_t* title;  // name
    lv_obj_t* state;  // "On" / "Off" / network name
};

// Wide pill toggles, two per row, all in one color: on = the theme accent
// with its text and icon in the accent's contrast color; off = the shade's
// glass with a gray icon. (Each toggle used to have its own color: busy.)
void paint(const Tile& t, bool on, const char* icon, const char* state) {
    auto& p = theme::p();
    bool dark = p.dark;
    lv_obj_set_style_bg_color(t.obj, on ? p.accent : SH_GLASS_COLOR, 0);
    lv_obj_set_style_bg_opa(t.obj, on ? LV_OPA_COVER : SH_GLASS, 0);
    lv_obj_set_style_bg_color(t.obj, on ? lv_color_mix(lv_color_white(), p.accent, 60) : SH_GLASS_COLOR,
                              LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(t.obj, on ? LV_OPA_COVER : dark ? 80 : 230, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(t.obj, SH_EDGE_COLOR, 0);
    lv_obj_set_style_border_opa(t.obj, on ? LV_OPA_TRANSP : SH_GLASS_EDGE, 0);
    // The well: a soft lighter (on) or darker (off) disc, so the icon reads as a button
    lv_obj_set_style_bg_color(t.well, on ? p.on_accent : SH_EDGE_COLOR, 0);
    lv_obj_set_style_bg_opa(t.well, on ? 40 : dark ? 30 : 16, 0);
    lv_obj_set_style_text_color(t.icon, on ? p.on_accent : SH_ICON_OFF, 0);
    lv_obj_set_style_text_color(t.title, on ? p.on_accent : SH_TEXT, 0);
    lv_obj_set_style_text_color(t.state, on ? p.on_accent : SH_DIM, 0);
    lv_obj_set_style_text_opa(t.state, on ? 200 : LV_OPA_COVER, 0);
    lv_label_set_text(t.icon, icon);
    lv_label_set_text(t.state, state);
}

// A toggle. get/set read and change the state; `label` names it, `state` describes it.
void tile(lv_obj_t* parent, std::function<const char*()> label, std::function<bool()> get,
          std::function<void(bool)> set, const char* icon_on, const char* icon_off,
          std::function<std::string(bool)> state, std::function<void()> long_press = nullptr) {
    lv_obj_t* o = ui::box(parent);
    lv_obj_set_size(o, (SCREEN_W - 2 * PAD - TILE_GAP) / 2, TILE_H);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_pad_left(o, (TILE_H - TILE_ICON) / 2, 0);
    lv_obj_set_style_pad_right(o, 16, 0);
    lv_obj_set_style_pad_column(o, 10, 0);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_anim_duration(o, theme::ANIM_FAST, 0);

    Tile t{o, nullptr, nullptr, nullptr, nullptr};
    t.well = ui::box(o);
    lv_obj_set_size(t.well, TILE_ICON, TILE_ICON);
    lv_obj_set_style_radius(t.well, LV_RADIUS_CIRCLE, 0);
    t.icon = ui::label(t.well, "", SH_TEXT, FONT_ICON_S);
    lv_obj_center(t.icon);

    lv_obj_t* text = ui::box(o);
    lv_obj_set_height(text, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(text, 0, 0);
    for (lv_obj_t** l : {&t.title, &t.state}) {
        *l = ui::label(text, "", SH_DIM, l == &t.title ? FONT_LABEL : FONT_SMALL);
        lv_obj_set_width(*l, lv_pct(100));
        lv_label_set_long_mode(*l, LV_LABEL_LONG_DOT);
    }

    auto shown = std::make_shared<std::string>();  // what it shows, to tell a change
    auto refresh = [t, get, icon_on, icon_off, label, state, shown] {
        bool on = get();
        std::string st = state(on), now = std::string(on ? "1" : "0") + label() + "|" + st;
        if (now == *shown) return false;
        *shown = now;
        lv_label_set_text(t.title, label());
        paint(t, on, on ? icon_on : icon_off, st.c_str());
        return true;
    };
    refresh();
    tile_refreshers.push_back(refresh);

    // Short: a long press opens its page instead (and must not also toggle)
    ui::on_event(o, LV_EVENT_SHORT_CLICKED, [get, set, refresh](lv_event_t*) {
        set(!get());
        refresh();
        events::emit(events::Event::StatusIcons);
    });
    if (long_press) ui::on_event(o, LV_EVENT_LONG_PRESSED, [long_press](lv_event_t*) { long_press(); });
}

// After Wi-Fi / Bluetooth / theme changed anywhere
void refresh_tiles() {
    bool changed = false;
    for (auto& r : tile_refreshers) changed |= r();
    if (changed) invalidate_snapshot();  // the kept picture shows the old states
}

// Long press on Wi-Fi / Bluetooth: its page in Settings
void open_settings_page(const char* page) {
    const AppInfo* app = apps::find("Settings");
    if (!app || !app->open_url) return;
    shade::close(false);
    app->open_url(page);
}

// A tile bound to a 0/1 setting
void setting_tile(lv_obj_t* parent, const char* title, const char* key, bool def,
                  const char* icon_on, const char* icon_off,
                  std::function<std::string(bool)> state = [](bool on) { return std::string(on ? "On" : "Off"); },
                  std::function<void()> long_press = nullptr) {
    tile(parent, [title] { return title; }, [key, def] { return settings::get_int(key, def) != 0; },
         [key](bool on) { settings::set_int(key, on); }, icon_on, icon_off, std::move(state), std::move(long_press));
}

// ---------- Notification list ----------

void dismiss_async(void* id) { notify::dismiss((uint32_t)(uintptr_t)id); }

void dismissed(lv_anim_t* a) {
    lv_async_call(dismiss_async, lv_obj_get_user_data((lv_obj_t*)a->var));
}

// Card content shared by the list and the banner:
// [app icon] APP NAME ............ 5 min
//            Title
//            Body
// `compact` (pop-up banners): one line of body text, so a banner never grows
// over the page header it covers
void fill_card(lv_obj_t* c, const notify::Item& n, lv_color_t text, lv_color_t dim, bool compact = false) {
    lv_obj_set_style_pad_all(c, compact ? 10 : 12, 0);
    lv_obj_set_style_pad_column(c, 12, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    // The app's own icon when the notification comes from an app, else a symbol square
    if (const AppInfo* a = apps::find(n.app)) apps::icon(c, *a, 36);
    else ui::icon_tile(c, n.icon, 36, lv_color_hex(n.color), lv_color_white(), FONT_ICON_S);

    lv_obj_t* texts = ui::box(c);
    lv_obj_set_height(texts, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(texts, 1);
    lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(texts, 1, 0);

    lv_obj_t* meta = ui::box(texts);
    lv_obj_set_size(meta, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_t* app = ui::label(meta, ui::upper(n.app).c_str(), dim, FONT_SMALL);
    lv_obj_set_style_text_letter_space(app, 1, 0);
    lv_obj_t* when = ui::label(meta, timeutil::ago(n.time).c_str(), dim, FONT_SMALL);
    lv_obj_align(when, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t* t = ui::label(texts, n.title.c_str(), text, FONT_TITLE_S);
    lv_obj_set_width(t, lv_pct(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_t* b = ui::label(texts, n.body.c_str(), text, FONT_SMALL);
    lv_obj_set_width(b, lv_pct(100));
    lv_label_set_long_mode(b, LV_LABEL_LONG_DOT);
    // Banners one line, the list two: long bodies no longer make tall cards
    int lines = compact ? 1 : 2;
    lv_obj_set_style_max_height(b, lines * lv_font_get_line_height(FONT_SMALL) +
                                       (lines - 1) * lv_obj_get_style_text_line_space(b, 0), 0);
    lv_obj_set_style_text_opa(b, LV_OPA_80, 0);
}

void notification_card(lv_obj_t* parent, const notify::Item& n) {
    auto& p = theme::p();
    lv_obj_t* c = ui::box(parent);
    lv_obj_set_size(c, lv_pct(100), LV_SIZE_CONTENT);
    sh_glass(c, theme::RADIUS_L);
    lv_obj_set_style_bg_opa(c, SH_CARD, 0);
    lv_obj_set_style_bg_opa(c, SH_CARD + 24, LV_STATE_PRESSED);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_user_data(c, (void*)(uintptr_t)n.id);
    fill_card(c, n, SH_TEXT, SH_DIM);

    // Swipe left or right to dismiss
    static int32_t start_x = 0;
    ui::on_event(c, LV_EVENT_PRESSED, [](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        start_x = pt.x;
    });
    ui::on_event(c, LV_EVENT_PRESSING, [c](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        int32_t dx = pt.x - start_x;
        if (LV_ABS(dx) > 8) lv_obj_set_style_translate_x(c, dx, 0);
    });
    ui::on_event(c, LV_EVENT_RELEASED, [c](lv_event_t*) {
        int32_t dx = lv_obj_get_style_translate_x(c, 0);
        if (LV_ABS(dx) > DISMISS_DX)
            ui::anim_translate_x(c, dx, dx > 0 ? SCREEN_W : -SCREEN_W, theme::ANIM_FAST, dismissed);
        else if (dx != 0)
            ui::anim_translate_x(c, dx, 0, theme::ANIM_FAST);
    });
    ui::on_event(c, LV_EVENT_PRESS_LOST, [c](lv_event_t*) {
        int32_t dx = lv_obj_get_style_translate_x(c, 0);
        if (dx != 0) ui::anim_translate_x(c, dx, 0, theme::ANIM_FAST);
    });
}

void fill_list() {
    if (!list) return;
    invalidate_snapshot();
    auto& p = theme::p();
    lv_obj_clean(list);
    const auto& items = notify::items();
    if (count_lbl) {
        lv_label_set_text_fmt(count_lbl, "%d", (int)items.size());
        if (items.empty()) lv_obj_add_flag(count_lbl, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(count_lbl, LV_OBJ_FLAG_HIDDEN);
    }
    if (items.empty()) {
        lv_obj_t* empty = ui::box(list);
        lv_obj_set_size(empty, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_ver(empty, 18, 0);
        lv_obj_set_style_pad_row(empty, 4, 0);
        lv_obj_set_flex_flow(empty, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(empty, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t* ic = ui::label(empty, ICON_NOTIFICATIONS_OFF, SH_DIM, FONT_ICON_L);
        lv_obj_set_size(ic, 64, 64);
        lv_obj_set_style_text_align(ic, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_pad_top(ic, (64 - lv_font_get_line_height(FONT_ICON_L)) / 2, 0);
        sh_glass(ic, LV_RADIUS_CIRCLE);
        lv_obj_set_style_margin_bottom(ic, 8, 0);
        ui::label(empty, "All caught up", SH_TEXT, FONT_TITLE_S);
        ui::label(empty, "New notifications show up here", SH_DIM, FONT_SMALL);
        lv_obj_add_flag(clear_btn, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(clear_btn, LV_OBJ_FLAG_HIDDEN);
    for (const auto& n : items) notification_card(list, n);
}

// ---------- Build ----------

lv_obj_t* round_button(lv_obj_t* parent, const char* icon, std::function<void()> fn) {
    lv_obj_t* b = ui::box(parent);
    lv_obj_set_size(b, 42, 42);
    sh_glass(b, LV_RADIUS_CIRCLE);
    lv_obj_t* ic = ui::label(b, icon, SH_TEXT, FONT_ICON_S);
    lv_obj_center(ic);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(b, LV_OPA_50, LV_STATE_PRESSED);
    ui::on_click(b, std::move(fn));
    return b;
}

void apply_theme_async(void*) { os::apply_theme(); }

void build() {
    auto& p = theme::p();
    sh_colors();

    panel = ui::box(lv_layer_top());
    lv_obj_set_size(panel, SCREEN_W, SCREEN_H);
    // A deep version of the wallpaper: a dithered picture (a live 16-bit
    // gradient showed hard bands), set again on every open (see set_background)
    lv_color_t flat;
    ui::overlay_background(&flat);
    lv_obj_set_style_bg_color(panel, flat, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    bg_img = lv_image_create(panel);
    lv_obj_add_flag(bg_img, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_remove_flag(bg_img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(bg_img, 0, 0);

    // A dedicated, clickable header zone makes the second pull deterministic
    // on the GT911: the top labels are visual only, while the action buttons
    // created below it keep their own hit targets.
    lv_obj_t* pull_zone = ui::box(panel);
    lv_obj_set_size(pull_zone, SCREEN_W, TOP_Y);
    lv_obj_set_pos(pull_zone, 0, 0);
    lv_obj_add_flag(pull_zone, LV_OBJ_FLAG_CLICKABLE);
    ui::on_event(pull_zone, LV_EVENT_PRESSED, [](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        header_pull_y = pt.y;
        header_pulling = false;
    });
    ui::on_event(pull_zone, LV_EVENT_PRESSING, [](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        header_pulling = LV_ABS(pt.y - header_pull_y) > 12;
    });
    ui::on_event(pull_zone, LV_EVENT_RELEASED, [](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        int32_t dy = pt.y - header_pull_y;
        const bool was_pulling = header_pulling;
        header_pulling = false;
        if (!was_pulling || LV_ABS(dy) < 24) return;
        if (dy > 0) set_expanded(true);
        else if (expanded) set_expanded(false);
        else shade::close();
    });
    ui::on_event(pull_zone, LV_EVENT_PRESS_LOST, [](lv_event_t*) { header_pulling = false; });
    ui::on_event(pull_zone, LV_EVENT_GESTURE, [](lv_event_t*) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        if (dir == LV_DIR_BOTTOM) set_expanded(true);
        else if (dir == LV_DIR_TOP && expanded) set_expanded(false);
        else if (dir == LV_DIR_TOP) shade::close();
    });

    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    ui::on_event(panel, LV_EVENT_GESTURE, [](lv_event_t*) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        if (dir == LV_DIR_BOTTOM) set_expanded(true);
        else if (dir == LV_DIR_TOP && expanded) set_expanded(false);
        else if (dir == LV_DIR_TOP) shade::close();
    });
    ui::on_event(panel, LV_EVENT_DELETE, [](lv_event_t*) {
        events::unsubscribe(notify_token);
        events::unsubscribe(status_token);
        tile_refreshers.clear();
        if (clock_timer) lv_timer_delete(clock_timer);
        clock_timer = nullptr;
        panel = bright = grid = head = list = clear_btn = count_lbl = time_lbl = date_lbl = bg_img = nullptr;
        end_proxy();
        snap_ok = false;  // the new panel may look different (theme)
    });

    // Header: time, date, settings and lock buttons
    time_lbl = ui::label(panel, "", SH_TEXT, FONT_DISPLAY);
    lv_obj_set_pos(time_lbl, PAD, 8);
    date_lbl = ui::label(panel, "", SH_DIM, FONT_SMALL);
    lv_obj_set_pos(date_lbl, PAD + 2, 46);
    update_clock();
    clock_timer = lv_timer_create(update_clock, 1000, nullptr);
    static lv_timer_t* idle_timer = lv_timer_create(idle_refresh, 1000, nullptr);
    (void)idle_timer;

    lv_obj_t* lock_btn = round_button(panel, ICON_LOCK, [] {
        shade::close(false);
        os::show_lock(LV_SCR_LOAD_ANIM_FADE_IN);
    });
    lv_obj_align(lock_btn, LV_ALIGN_TOP_RIGHT, -PAD, 14);
    lv_obj_t* set_btn = round_button(panel, ICON_SETTINGS, [] {
        shade::close();
        apps::open_named("Settings");
    });
    lv_obj_align(set_btn, LV_ALIGN_TOP_RIGHT, -PAD - 52, 14);

    // Brightness
    bright = ui::box(panel);
    lv_obj_set_size(bright, SCREEN_W - 2 * PAD, BRIGHT_H);
    lv_obj_set_pos(bright, PAD, TOP_Y);
    lv_obj_t* s = ui::pill_slider(bright, ICON_BRIGHTNESS_HIGH, 5, 100, powersave::saved_brightness(),
                                  [](int v) { os::set_brightness(v); });
    // Keep the fill legible even at 100%: a white-on-white slider used to
    // collapse into an empty pill on the expanded shade.
    lv_obj_set_height(s, BRIGHT_H);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_border_color(s, SH_EDGE_COLOR, LV_PART_MAIN);
    lv_obj_set_style_border_opa(s, SH_GLASS_EDGE, LV_PART_MAIN);
    lv_obj_set_style_border_width(s, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, SH_GLASS_COLOR, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, SH_GLASS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, p.accent, LV_PART_INDICATOR);
    lv_obj_set_style_text_color(lv_obj_get_child(s, 0), p.on_accent, 0);
    ui::on_event(s, LV_EVENT_RELEASED, [](lv_event_t* e) {
        powersave::save_brightness(lv_slider_get_value(lv_event_get_target_obj(e)));
    });

    // Tiles
    grid = ui::box(panel);  // two rows of two pills
    lv_obj_set_size(grid, SCREEN_W - 2 * PAD, ROW_H);
    lv_obj_set_x(grid, PAD);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(grid, TILE_GAP, 0);
    lv_obj_set_style_pad_row(grid, TILE_GAP, 0);
    // Wi-Fi shows the network it is on
    setting_tile(grid, "Wi-Fi", settings::key::wifi, true, ICON_WIFI, ICON_WIFI_OFF, [](bool on) {
        if (!on) return std::string("Off");
        hal::WifiStatus w = hal::wifi_status();
        return w.connected ? w.ssid : std::string("Not connected");
    }, [] { open_settings_page("network"); });
    setting_tile(grid, "Bluetooth", settings::key::bt, true, ICON_BLUETOOTH, ICON_BLUETOOTH_DISABLED,
                 [](bool on) { return std::string(on ? "On" : "Off"); }, [] { open_settings_page("bluetooth"); });
    setting_tile(grid, "Do Not Disturb", settings::key::dnd, false, ICON_DO_NOT_DISTURB_ON,
                 ICON_DO_NOT_DISTURB_ON);
    // Tapping picks light or dark explicitly (leaves Auto mode)
    tile(grid, [] { return "Dark mode"; }, [] { return settings::dark(); },
         [](bool on) {
             settings::set_int(settings::key::theme, on ? settings::THEME_DARK : settings::THEME_LIGHT);
             lv_async_call(apply_theme_async, nullptr);
         },
         ICON_DARK_MODE, ICON_LIGHT_MODE,
         [](bool on) { return std::string(settings::theme_mode() == settings::THEME_AUTO ? "Auto" : on ? "On" : "Off"); });

    // Notifications
    head = ui::box(panel);
    lv_obj_set_size(head, SCREEN_W - 2 * PAD, 32);
    lv_obj_set_x(head, PAD);
    lv_obj_t* title_row = ui::box(head);
    lv_obj_set_size(title_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(title_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(title_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(title_row, 8, 0);
    lv_obj_align(title_row, LV_ALIGN_LEFT_MID, 2, 0);
    ui::label(title_row, "Notifications", SH_TEXT, FONT_TITLE_S);
    // Count badge in the accent color
    count_lbl = ui::label(title_row, "", p.on_accent, FONT_LABEL);
    lv_obj_set_style_bg_color(count_lbl, p.accent, 0);
    lv_obj_set_style_bg_opa(count_lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(count_lbl, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_min_width(count_lbl, 24, 0);
    lv_obj_set_style_pad_hor(count_lbl, 7, 0);
    lv_obj_set_style_pad_ver(count_lbl, 2, 0);
    lv_obj_set_style_text_align(count_lbl, LV_TEXT_ALIGN_CENTER, 0);
    // "Clear all" as a small frosted pill with an icon
    clear_btn = ui::box(head);
    lv_obj_set_size(clear_btn, LV_SIZE_CONTENT, 28);
    lv_obj_set_style_pad_hor(clear_btn, 12, 0);
    lv_obj_set_style_pad_column(clear_btn, 6, 0);
    lv_obj_set_flex_flow(clear_btn, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clear_btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    sh_glass(clear_btn, LV_RADIUS_CIRCLE);
    lv_obj_add_flag(clear_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(clear_btn, LV_OPA_50, LV_STATE_PRESSED);
    ui::label(clear_btn, ICON_CLEAR_ALL, SH_TEXT, FONT_ICON_S);
    ui::label(clear_btn, "Clear all", SH_TEXT, FONT_LABEL);
    ui::on_click(clear_btn, [] { notify::clear(); });
    lv_obj_align(clear_btn, LV_ALIGN_RIGHT_MID, 0, 0);

    list = ui::box(panel);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(list, SCREEN_W - 2 * PAD);
    lv_obj_set_x(list, PAD);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 8, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    // No overscroll: at the top, a swipe down goes to the panel (expand) instead of stretching the list
    lv_obj_remove_flag(list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    fill_list();
    notify_token = events::subscribe(events::Event::Notifications, fill_list);
    status_token = events::subscribe(events::Event::StatusIcons, refresh_tiles);  // e.g. Wi-Fi connected
    set_expanded(expanded, false);

    // Handle: tap or drag up to close
    lv_obj_t* handle = ui::box(panel);
    lv_obj_set_size(handle, SCREEN_W, 28);
    lv_obj_align(handle, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(handle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* bar = ui::box(handle);
    lv_obj_set_size(bar, 40, 4);
    lv_obj_center(bar);
    lv_obj_set_style_radius(bar, 2, 0);
    lv_obj_set_style_bg_color(bar, SH_TEXT, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_70, 0);

    static int32_t start_y = 0;
    ui::on_event(handle, LV_EVENT_PRESSED, [](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        start_y = pt.y;
        stop_slide();
        // The finger is about to drag the shade closed: the picture is what shows now
        if (copy_screen()) snap_ok = true;
    });
    ui::on_event(handle, LV_EVENT_PRESSING, [](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        int32_t dy = LV_CLAMP(-SCREEN_H, pt.y - start_y, 0);
        lv_obj_set_style_translate_y(panel, dy, 0);
    });
    ui::on_event(handle, LV_EVENT_RELEASED, [](lv_event_t*) {
        int32_t y = panel_y();
        // Small drag: snap back open. Tap or longer drag: close.
        if (y <= -24 && y > -SCREEN_H / 5) shade::open();
        else shade::close();
    });

    lv_obj_set_style_translate_y(panel, -SCREEN_H, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

// ---------- Banner ----------

void banner_gone(lv_anim_t* a) { lv_obj_delete_async((lv_obj_t*)a->var); }

void banner_hide() {
    if (!banner_obj) return;
    lv_obj_t* b = banner_obj;
    banner_obj = nullptr;  // a new banner may replace it while this one slides out
    ui::anim_translate_y(b, lv_obj_get_style_translate_y(b, 0), -140, theme::ANIM_NORMAL, banner_gone);
}

} // namespace

void shade::rebuild() {
    bool was_open = opened;
    if (banner_obj) lv_obj_delete(banner_obj);
    if (panel) lv_obj_delete(panel);
    build();
    if (was_open) {
        lv_obj_remove_flag(panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_translate_y(panel, 0, 0);
    }
}

bool shade::is_open() { return opened; }

bool shade::on_screen() { return panel && !lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN); }

void shade::expand() { set_expanded(true); }

void shade::open() {
    if (!panel) return;
    if (!opened) set_expanded(false, false);  // every pull starts compact
    refresh_tiles();
    opened = true;
    set_background();
    banner_hide();
    update_clock();
    lv_obj_move_foreground(panel);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_HIDDEN);
    slide_to(0);
}

void shade::release_snapshot() {
    drop_snapshot();
    free_under();
}

bool shade::has_snapshot() { return !proxy && (snap || (under_buf && !under_img)); }

void shade::close(bool animate) {
    if (!panel) return;
    opened = false;
    if (animate) {
        slide_to(-SCREEN_H, hide_when_closed);
    } else {
        stop_slide();
        lv_obj_set_style_translate_y(panel, -SCREEN_H, 0);
        lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    }
}

void shade::drag_begin() {
    if (!panel || opened) return;
    stop_slide();
    set_expanded(false, false);
    refresh_tiles();
    set_background();
    update_clock();
    lv_obj_move_foreground(panel);
    lv_obj_set_style_translate_y(panel, -SCREEN_H, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_HIDDEN);
    begin_proxy();  // the finger drags a picture, like the slide
}

void shade::drag_move(int dy) {
    if (!panel || opened) return;
    set_moving_y(LV_CLAMP(-SCREEN_H, -SCREEN_H + dy, 0));
}

void shade::drag_end(int dy) {
    if (!panel || opened) return;
    // A tap (no drag) also opens it, handy with a mouse
    if (dy < 10 || dy > SCREEN_H / 5) open();
    else close();
}

void shade::banner(const notify::Item& n) {
    if (opened) return;
    auto& p = theme::p();
    if (banner_obj) lv_obj_delete(banner_obj);

    lv_obj_t* b = ui::box(lv_layer_top());
    banner_obj = b;
    lv_obj_set_size(b, SCREEN_W - 24, LV_SIZE_CONTENT);
    lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 6);
    // Over any screen: solid (not see-through) so it stays readable. Raised
    // surface + shadow so it reads as floating above the page, not part of it.
    lv_obj_set_style_bg_color(b, p.dark ? p.surface3 : lv_color_white(), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, theme::RADIUS_L, 0);
    lv_obj_set_style_border_color(b, p.dark ? p.glass_edge : p.outline, 0);
    lv_obj_set_style_border_opa(b, p.dark ? LV_OPA_20 : LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_shadow_color(b, lv_color_black(), 0);
    lv_obj_set_style_shadow_opa(b, p.dark ? LV_OPA_60 : LV_OPA_20, 0);
    lv_obj_set_style_shadow_width(b, 16, 0);
    lv_obj_set_style_shadow_offset_y(b, 6, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    fill_card(b, n, p.text, p.text_dim, true);

    ui::on_click(b, [] { shade::open(); });
    ui::on_event(b, LV_EVENT_GESTURE, [](lv_event_t*) {
        if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP) banner_hide();
    });
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        if (banner_obj == lv_timer_get_user_data(t)) banner_hide();
    }, 4000, b);
    lv_timer_set_repeat_count(t, 1);
    lv_timer_set_auto_delete(t, true);
    ui::on_event(b, LV_EVENT_DELETE, [b](lv_event_t*) {
        if (banner_obj == b) banner_obj = nullptr;
    });

    ui::anim_translate_y(b, -140, 0, theme::ANIM_NORMAL + 60);
}
