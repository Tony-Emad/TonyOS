#include "shell/apps.h"
#include "shell/compose.h"
#include "config.h"
#include "shell/os.h"
#include "core/settings.h"
#include "shell/shade.h"
#include "shell/statusbar.h"
#include "ui/theme.h"
#include "core/timeutil.h"
#include "ui/ui.h"

#include <algorithm>
#include <cmath>
#include <climits>
#include <cstring>

namespace {

// Layout: [status] [TonyOS control-deck widget] [app grid pages] [dots] [glass utility dock]
constexpr int COLS = 4;
constexpr int PAD = 20;
constexpr int CELL_W = (SCREEN_W - 2 * PAD) / COLS;
constexpr int CELL_H = 88;
constexpr int ICON = 58;
constexpr int WIDGET_H = 112;
constexpr int FIRST_TOP = ui::STATUS_H + 8 + WIDGET_H + 12;  // grid under the widget on page 1
constexpr int PAGE_TOP = ui::STATUS_H + 8;
constexpr int FIRST_ROWS = 2;
constexpr int PAGE_ROWS = 3;
constexpr int PAGES_H = 352;       // swipeable area: from the top to the page dots
constexpr int DOTS_Y = PAGES_H + 2;
constexpr int DOCK = 4;            // core apps in the utility dock
constexpr int DOCK_H = 74;
constexpr int DOCK_Y = SCREEN_H - DOCK_H - 12;

lv_obj_t* drawer = nullptr;  // app drawer of the current home screen

// ---------- Fast page swipes ----------
// LVGL drew every swipe frame from scratch: the wallpaper, then each icon,
// name and the clock card blended over it (~35 ms a frame, 24 FPS). The
// pieces don't change while the pages move, only their place: each one is
// rendered once into a sprite (hal::sprite_make, made while nobody touches the
// screen) and the swipe is drawn by hal::compose - the wallpaper rows plus the
// sprites where LVGL's scrolling put them, the status bar on top. LVGL draws
// the whole screen again once the pages stop.
struct Piece {
    lv_obj_t* obj;
    hal::Sprite* sprite = nullptr;
    int dx = 0, dy = 0;  // the sprite's corner from the object's (shadows, outlines drawn outside it)
    bool stale = true;   // changed since its sprite was made
};
std::vector<Piece> pieces;
lv_obj_t* pieces_tv = nullptr;   // the tileview they belong to
lv_timer_t* sprite_timer = nullptr;
compose::Session swipe;
bool swipe_pending = false;      // a frame asked for this pass (scroll events come faster than frames)

void free_sprites() {
    for (Piece& p : pieces) hal::sprite_free(p.sprite);
    pieces.clear();
    pieces_tv = nullptr;
}

bool make_sprite(Piece& p) {
    hal::sprite_free(p.sprite);
    p.sprite = nullptr;
    p.stale = false;
    if (lv_obj_has_flag(p.obj, LV_OBJ_FLAG_HIDDEN)) return true;  // nothing to draw
    lv_draw_buf_t* b = lv_snapshot_take(p.obj, LV_COLOR_FORMAT_ARGB8888);
    if (!b) return false;
    lv_area_t a;
    lv_obj_get_coords(p.obj, &a);
    p.dx = -((int)b->header.w - lv_area_get_width(&a)) / 2;
    p.dy = -((int)b->header.h - lv_area_get_height(&a)) / 2;
    if (b->header.stride == b->header.w * 4) p.sprite = hal::sprite_make(b->data, b->header.w, b->header.h);
    lv_draw_buf_destroy(b);
    return p.sprite != nullptr;
}

bool finger_down() {
    for (lv_indev_t* i = lv_indev_get_next(nullptr); i; i = lv_indev_get_next(i))
        if (lv_indev_get_state(i) == LV_INDEV_STATE_PRESSED) return true;
    return false;
}

bool arranging_now();  // below

// The sprites still missing, a few per call: only while the screen is still
// (a pressed icon would be saved pressed, and rendering stalls the UI)
void make_sprites(lv_timer_t*) {
    if (!pieces_tv || swipe.on || finger_down() || arranging_now() || lv_obj_is_scrolling(pieces_tv)) return;
    uint32_t t0 = lv_tick_get();
    for (Piece& p : pieces) {
        if (!p.stale) continue;
        if (!make_sprite(p)) {
            p.stale = true;  // no memory now: next time
            return;
        }
        if (lv_tick_elaps(t0) > 20) return;  // the rest next time: no long stall
    }
}

// The pieces of the pages: the clock card and each app icon
void collect_pieces(lv_obj_t* tv) {
    free_sprites();
    if (!hal::compose_supported()) return;
    pieces_tv = tv;
    for (uint32_t t = 0; t < lv_obj_get_child_count(tv); t++) {
        lv_obj_t* tile = lv_obj_get_child(tv, t);
        for (uint32_t i = 0; i < lv_obj_get_child_count(tile); i++) {
            lv_obj_t* c = lv_obj_get_child(tile, i);
            if (lv_obj_get_child_count(c) && lv_obj_get_style_bg_opa(c, 0) == LV_OPA_TRANSP &&
                lv_obj_get_style_border_width(c, 0) == 0 && lv_obj_get_style_flex_flow(c, 0) == LV_FLEX_FLOW_ROW_WRAP) {
                for (uint32_t k = 0; k < lv_obj_get_child_count(c); k++) pieces.push_back({lv_obj_get_child(c, k)});  // grid: its icons
            } else {
                pieces.push_back({c});  // the clock card
            }
        }
    }
    if (!sprite_timer) sprite_timer = lv_timer_create(make_sprites, 100, nullptr);
}

void mark_stale(lv_obj_t* obj) {
    for (Piece& p : pieces)
        if (p.obj == obj) p.stale = true;
}

void swipe_frame(void*) {
    swipe_pending = false;
    if (!swipe.on || !pieces_tv) return;
    lv_obj_t* scr = lv_obj_get_screen(pieces_tv);
    auto* bg = (const lv_image_dsc_t*)lv_obj_get_user_data(scr);
    lv_area_t tv;
    lv_obj_get_coords(pieces_tv, &tv);
    hal::Span wall = {bg->data, 0, 0, 0, 0, SCREEN_W, SCREEN_H};
    hal::SpriteAt at[64];
    int n = 0;
    for (const Piece& p : pieces) {
        if (!p.sprite || n == 64) continue;
        lv_area_t a;
        lv_obj_get_coords(p.obj, &a);
        if (a.x2 < tv.x1 || a.x1 > tv.x2) continue;  // off the screen
        at[n++] = {p.sprite, a.x1 + p.dx, a.y1 + p.dy};
    }
    // Only the pages' rows: the dots and the dock below stay as they are
    compose::frame(swipe, &wall, 1, at, n, LV_MAX(0, tv.y1), LV_MIN(SCREEN_H, tv.y2 + 1));
}

// A swipe starts: composed if every piece has a sprite and the wallpaper is a
// full-screen picture; else LVGL draws it as before
void swipe_begin() {
    if (swipe.on || !pieces_tv || arranging_now()) return;
    lv_obj_t* scr = lv_obj_get_screen(pieces_tv);
    if (scr != lv_screen_active()) return;
    auto* bg = (const lv_image_dsc_t*)lv_obj_get_user_data(scr);
    if (!bg || !bg->data || bg->header.cf != LV_COLOR_FORMAT_RGB565 || bg->header.w != SCREEN_W ||
        bg->header.h != SCREEN_H || bg->header.stride != SCREEN_W * 2)
        return;
    for (const Piece& p : pieces)
        if (p.stale || (!p.sprite && !lv_obj_has_flag(p.obj, LV_OBJ_FLAG_HIDDEN))) return;
    compose::begin(swipe);
}

void swipe_moved() {
    if (!swipe.on || swipe_pending) return;
    swipe_pending = true;
    lv_async_call(swipe_frame, nullptr);
}

void swipe_end() { compose::end(swipe); }  // LVGL draws the settled pages (and whatever changed meanwhile)

uint32_t drawer_opened_at = 0;
constexpr uint32_t SWIPE_GUARD_MS = 400;

struct HomeIcon {
    const AppInfo* app;
    lv_obj_t* cell;
    lv_obj_t* parent;
};

std::vector<HomeIcon> home_icons;
lv_obj_t* arrange_done = nullptr;
bool arranging = false;
lv_obj_t* dragging = nullptr;
lv_point_t drag_start{};
bool drag_moved = false;

const AppInfo* icon_app(lv_obj_t* cell) {
    for (const HomeIcon& icon : home_icons)
        if (icon.cell == cell) return icon.app;
    return nullptr;
}

bool is_dock_parent(lv_obj_t* parent) {
    lv_area_t area;
    lv_obj_get_coords(parent, &area);
    return area.y1 > PAGES_H;
}

void set_icon_container(lv_obj_t* cell, bool dock) {
    lv_obj_set_width(cell, dock ? ICON + 8 : CELL_W);
    lv_obj_set_height(cell, dock ? ICON + 12 : CELL_H);
    lv_obj_set_style_pad_top(cell, dock ? 0 : 4, 0);
    lv_obj_set_flex_align(cell, dock ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    // Reorderable icons always carry a label child; it is simply hidden in
    // the dock and revealed again when the icon returns to a page.
    if (lv_obj_get_child_count(cell) > 1) {
        lv_obj_t* name = lv_obj_get_child(cell, 1);
        if (dock) lv_obj_add_flag(name, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(name, LV_OBJ_FLAG_HIDDEN);
    }
}

void save_icon_order() {
    std::vector<std::string> names;
    std::vector<lv_obj_t*> parents;
    for (const HomeIcon& icon : home_icons)
        if (std::find(parents.begin(), parents.end(), icon.parent) == parents.end()) parents.push_back(icon.parent);

    // The dock is built after the page grids, but it is the first part of the
    // user's logical Home order. Move that one parent to the front while
    // retaining the page creation order for the rest.
    std::stable_partition(parents.begin(), parents.end(), [](lv_obj_t* parent) {
        lv_area_t area;
        lv_obj_get_coords(parent, &area);
        return area.y1 > PAGES_H;
    });

    for (lv_obj_t* parent : parents) {
        for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
            if (const AppInfo* app = icon_app(lv_obj_get_child(parent, i))) names.emplace_back(app->name);
        }
    }
    apps::set_home_order(names);
}

void paint_arrange(bool on) {
    auto& p = theme::p();
    for (const HomeIcon& icon : home_icons) {
        lv_obj_set_style_border_width(icon.cell, on ? 1 : 0, 0);
        lv_obj_set_style_border_color(icon.cell, p.accent, 0);
        lv_obj_set_style_border_opa(icon.cell, on ? LV_OPA_70 : LV_OPA_TRANSP, 0);
        lv_obj_set_style_translate_x(icon.cell, 0, 0);
        lv_obj_set_style_translate_y(icon.cell, 0, 0);
    }
}

bool arranging_now() { return arranging; }

void finish_arrange() {
    if (!arranging) return;
    arranging = false;
    dragging = nullptr;
    drag_moved = false;
    paint_arrange(false);
    if (arrange_done) lv_obj_add_flag(arrange_done, LV_OBJ_FLAG_HIDDEN);
}

void begin_arrange() {
    if (arranging) return;
    arranging = true;
    paint_arrange(true);
    if (arrange_done) {
        lv_obj_remove_flag(arrange_done, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(arrange_done);
    }
}

void reorder_at(lv_obj_t* cell, const lv_point_t& point) {
    const AppInfo* moved_app = icon_app(cell);
    if (!moved_app) return;
    lv_obj_t* target_cell = nullptr;
    int32_t best = INT32_MAX;
    for (const HomeIcon& icon : home_icons) {
        lv_obj_t* other = icon.cell;
        if (other == cell || icon_app(other) == nullptr) continue;
        lv_area_t area;
        lv_obj_get_coords(other, &area);
        int32_t dx = point.x - (area.x1 + area.x2) / 2;
        int32_t dy = point.y - (area.y1 + area.y2) / 2;
        int32_t distance = dx * dx + dy * dy;
        if (distance < best) {
            best = distance;
            target_cell = other;
        }
    }
    if (!target_cell) return;

    lv_obj_t* source_parent = lv_obj_get_parent(cell);
    lv_obj_t* target_parent = lv_obj_get_parent(target_cell);
    std::vector<lv_obj_t*> parents;
    for (const HomeIcon& icon : home_icons)
        if (std::find(parents.begin(), parents.end(), icon.parent) == parents.end()) parents.push_back(icon.parent);
    std::stable_partition(parents.begin(), parents.end(), [](lv_obj_t* parent) { return is_dock_parent(parent); });

    std::vector<std::vector<const AppInfo*>> groups(parents.size());
    for (size_t i = 0; i < parents.size(); i++) {
        for (uint32_t n = 0; n < lv_obj_get_child_count(parents[i]); n++) {
            if (const AppInfo* app = icon_app(lv_obj_get_child(parents[i], n))) groups[i].push_back(app);
        }
    }
    auto group_of = [&parents](lv_obj_t* parent) {
        return (size_t)(std::find(parents.begin(), parents.end(), parent) - parents.begin());
    };
    size_t source_group = group_of(source_parent), target_group = group_of(target_parent);
    if (source_group >= groups.size() || target_group >= groups.size()) return;
    auto& source = groups[source_group];
    auto& destination = groups[target_group];
    auto source_it = std::find(source.begin(), source.end(), moved_app);
    auto target_it = std::find(destination.begin(), destination.end(), icon_app(target_cell));
    if (source_it == source.end() || target_it == destination.end()) return;
    size_t source_index = (size_t)(source_it - source.begin());
    size_t target_index = (size_t)(target_it - destination.begin());

    if (source_group == target_group) {
        source.erase(source.begin() + source_index);
        if (source_index < target_index) target_index--;
        source.insert(source.begin() + target_index, moved_app);
    } else {
        source.erase(source.begin() + source_index);
        if (is_dock_parent(target_parent) && destination.size() >= DOCK) {
            const AppInfo* displaced = destination[target_index];
            destination.erase(destination.begin() + target_index);
            source.insert(source.begin() + std::min(source_index, source.size()), displaced);
            apps::set_on_home(*displaced, false);
        }
        destination.insert(destination.begin() + std::min(target_index, destination.size()), moved_app);
        apps::set_on_home(*moved_app, true == is_dock_parent(target_parent));
    }

    std::vector<std::string> names;
    for (const auto& group : groups)
        for (const AppInfo* app : group) names.emplace_back(app->name);
    apps::set_home_order(names);

    // Rebuild after the input event rather than reparenting Flex children
    // while LVGL is dispatching touch events. This keeps the animation path
    // stable and makes page <-> dock swaps safe on the GT911.
    lv_async_call([](void*) { os::refresh(); }, nullptr);
}

void drag_move(lv_obj_t* cell) {
    if (!arranging || dragging != cell) return;
    lv_point_t point;
    lv_indev_get_point(lv_indev_active(), &point);
    int32_t dx = point.x - drag_start.x;
    int32_t dy = point.y - drag_start.y;
    if (LV_ABS(dx) > 10 || LV_ABS(dy) > 10) drag_moved = true;
    lv_obj_set_style_translate_x(cell, dx, 0);
    lv_obj_set_style_translate_y(cell, dy, 0);
}

void drag_end(lv_obj_t* cell) {
    if (dragging != cell) return;
    lv_point_t point;
    lv_indev_get_point(lv_indev_active(), &point);
    if (drag_moved) reorder_at(cell, point);
    dragging = nullptr;
    drag_moved = false;
    lv_obj_set_style_translate_x(cell, 0, 0);
    lv_obj_set_style_translate_y(cell, 0, 0);
    save_icon_order();
}

// ---------- App icon ----------

// on_glass: the label sits on the wallpaper (white), else on the plain drawer sheet
lv_obj_t* app_icon(lv_obj_t* parent, const AppInfo& app, bool with_name = true, bool on_glass = true,
                   bool reorderable = false) {
    auto& p = theme::p();

    lv_obj_t* cell = ui::box(parent);
    lv_obj_set_size(cell, CELL_W, with_name ? CELL_H : ICON + 12);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cell, with_name ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    if (with_name) lv_obj_set_style_pad_top(cell, 4, 0);
    lv_obj_set_style_pad_row(cell, 7, 0);
    lv_obj_set_style_radius(cell, theme::RADIUS_M, 0);
    lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
    // Pressed: a soft glass highlight (cheaper than scaling the icon)
    lv_obj_set_style_bg_color(cell, p.glass, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(cell, LV_OPA_20, LV_STATE_PRESSED);

    if (reorderable) {
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_GESTURE_BUBBLE);
        home_icons.push_back({&app, cell, parent});
        ui::on_event(cell, LV_EVENT_LONG_PRESSED, [cell](lv_event_t*) {
            begin_arrange();
            dragging = cell;
            drag_moved = false;
            lv_indev_get_point(lv_indev_active(), &drag_start);
        });
        ui::on_event(cell, LV_EVENT_PRESSING, [cell](lv_event_t*) { drag_move(cell); });
        ui::on_event(cell, LV_EVENT_RELEASED, [cell](lv_event_t*) { drag_end(cell); });
        ui::on_event(cell, LV_EVENT_PRESS_LOST, [cell](lv_event_t*) { drag_end(cell); });
    }

    apps::icon(cell, app, ICON);

    if (with_name || reorderable) {
        lv_obj_t* name = ui::label(cell, app.name, on_glass ? p.on_wall : p.text, FONT_SMALL);
        lv_obj_set_width(name, CELL_W - 8);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        if (!with_name) lv_obj_add_flag(name, LV_OBJ_FLAG_HIDDEN);
    }
    if (reorderable) set_icon_container(cell, !with_name);

    // Tap opens; press and hold shows the app menu (info, force stop, uninstall)
    ui::on_event(cell, LV_EVENT_SHORT_CLICKED, [&app](lv_event_t*) {
        if (arranging) return;
        if (lv_tick_elaps(drawer_opened_at) < SWIPE_GUARD_MS) return;  // the end of the swipe that opened the drawer
        apps::open(app);
    });
    if (!reorderable) ui::on_event(cell, LV_EVENT_LONG_PRESSED, [&app](lv_event_t*) { apps::menu(app); });
    return cell;
}

lv_obj_t* grid(lv_obj_t* parent) {
    lv_obj_t* g = ui::box(parent);
    lv_obj_set_width(g, COLS * CELL_W);
    lv_obj_set_height(g, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);
    return g;
}

// ---------- App drawer ----------

// Opening / closing slides, composed like the shade: LVGL drew every frame
// from scratch (the sheet and each icon over the home screen: ~38 ms a frame,
// ~5 FPS). Now two pictures are made once - the panel showing home, and the
// drawer as it looks open - and hal::compose moves them, with the status bar
// and home bar blended on top. The rounded top corners are a small sprite
// over the home picture. While it is open only the home copy is kept
// (~460 KB of PSRAM), freed once it is closed.
// Simulator, rotated screen or no room: LVGL draws the slide as before.
constexpr int DRAWER_RADIUS = theme::RADIUS_L;
lv_draw_buf_t* drawer_under = nullptr;  // the panel as it showed home, before the drawer opened
lv_draw_buf_t* drawer_pic = nullptr;    // the drawer at its place: SCREEN_W x (SCREEN_H + radius)
hal::Sprite* drawer_corners = nullptr;  // drawer_pic's top rows, corners see-through
compose::Session drawer_slide;
lv_anim_completed_cb_t drawer_slide_done = nullptr;

void destroy_buf(lv_draw_buf_t*& b) {
    if (!b) return;
    lv_draw_buf_destroy(b);
    b = nullptr;
}

void drawer_free_pics() {
    compose::end(drawer_slide);
    destroy_buf(drawer_under);
    destroy_buf(drawer_pic);
    hal::sprite_free(drawer_corners);
    drawer_corners = nullptr;
}

// One free PSRAM block of `bytes` (asked first: a failed try logs an LVGL warning)
bool psram_room(size_t bytes) {
    uint32_t largest = hal::mem_info().psram_largest;
    return largest == 0 || largest >= bytes + 64;  // 0: unknown (simulator)
}

// What the panel shows now (home, drawer still hidden)
bool drawer_take_under() {
    if (!hal::compose_supported()) return false;
    if (!drawer_under && psram_room((size_t)SCREEN_W * SCREEN_H * 2))
        drawer_under = lv_draw_buf_create(SCREEN_W, SCREEN_H, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
    return drawer_under && drawer_under->header.stride == SCREEN_W * 2 && hal::screen_copy(drawer_under->data);
}

// The top rows of the drawer picture as a sprite, the corners outside the
// radius see-through (edge pixels by coverage, like LVGL's anti-aliasing)
hal::Sprite* make_corners(const lv_draw_buf_t* pic) {
    constexpr int R = DRAWER_RADIUS;
    auto* argb = (uint8_t*)lv_malloc((size_t)SCREEN_W * R * 4);
    if (!argb) return nullptr;
    for (int y = 0; y < R; y++) {
        const uint8_t* row = pic->data + (size_t)y * pic->header.stride;
        float dy = R - (y + 0.5f);
        for (int x = 0; x < SCREEN_W; x++) {
            uint16_t c = row[x * 2] | row[x * 2 + 1] << 8;
            uint8_t r5 = c >> 11, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
            float dx = x < R ? R - (x + 0.5f) : x >= SCREEN_W - R ? (x + 0.5f) - (SCREEN_W - R) : 0;
            float a = 1;
            if (dx > 0) a = LV_CLAMP(0.0f, R - sqrtf(dx * dx + dy * dy) + 0.5f, 1.0f);
            uint8_t* px = argb + ((size_t)y * SCREEN_W + x) * 4;
            px[0] = (uint8_t)(b5 << 3 | b5 >> 2);
            px[1] = (uint8_t)(g6 << 2 | g6 >> 4);
            px[2] = (uint8_t)(r5 << 3 | r5 >> 2);
            px[3] = (uint8_t)(a * 255 + 0.5f);
        }
    }
    hal::Sprite* sp = hal::sprite_make(argb, SCREEN_W, R);
    lv_free(argb);
    return sp;
}

// The drawer rendered at its place, scrolled as it is now
bool drawer_take_pic() {
    destroy_buf(drawer_pic);
    hal::sprite_free(drawer_corners);
    drawer_corners = nullptr;
    if (!psram_room((size_t)SCREEN_W * (SCREEN_H + DRAWER_RADIUS) * 2)) return false;
    bool hidden = lv_obj_has_flag(drawer, LV_OBJ_FLAG_HIDDEN);
    int32_t ty = lv_obj_get_style_translate_y(drawer, 0);
    lv_obj_remove_flag(drawer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_translate_y(drawer, 0, 0);
    lv_obj_update_layout(drawer);
    drawer_pic = lv_snapshot_take(drawer, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_style_translate_y(drawer, ty, 0);
    if (hidden) lv_obj_add_flag(drawer, LV_OBJ_FLAG_HIDDEN);
    if (!drawer_pic || drawer_pic->header.stride != SCREEN_W * 2 || drawer_pic->header.w != SCREEN_W ||
        drawer_pic->header.h < SCREEN_H) {
        destroy_buf(drawer_pic);
        return false;
    }
    drawer_corners = make_corners(drawer_pic);
    return drawer_corners != nullptr;
}

void drawer_frame() {
    constexpr int R = DRAWER_RADIUS;
    int32_t ty = LV_CLAMP(0, lv_obj_get_style_translate_y(drawer, 0), SCREEN_H);
    hal::Span sp[2];
    int n = 0;
    int under_h = LV_MIN(SCREEN_H, ty + R);  // home, also under the see-through corners
    if (under_h > 0) sp[n++] = {drawer_under->data, 0, 0, 0, 0, SCREEN_W, under_h};
    int pic_h = SCREEN_H - ty - R;
    if (pic_h > 0) sp[n++] = {drawer_pic->data, 0, R, 0, ty + R, SCREEN_W, pic_h};
    hal::SpriteAt corners = {drawer_corners, 0, ty};
    bool shown = ty < SCREEN_H;
    compose::frame(drawer_slide, sp, n, shown ? &corners : nullptr, shown ? 1 : 0);
}

void drawer_exec(void* obj, int32_t v) {
    lv_obj_set_style_translate_y((lv_obj_t*)obj, v, 0);
    if (drawer_slide.on && drawer_under && drawer_pic && drawer_corners) drawer_frame();
}

void drawer_slid(lv_anim_t* a) {
    compose::end(drawer_slide);  // LVGL draws the drawer (and what changed meanwhile) from here
    if (drawer_slide_done) {
        lv_anim_completed_cb_t done = drawer_slide_done;
        drawer_slide_done = nullptr;
        done(a);
    }
}

// Composed when `fast` (the pictures are ready), else LVGL draws each frame
void slide_drawer(int32_t from, int32_t to, uint32_t ms, bool fast, lv_anim_completed_cb_t done) {
    lv_anim_delete(drawer, nullptr);
    if (!fast) compose::end(drawer_slide);
    drawer_slide_done = done;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, drawer);
    lv_anim_set_exec_cb(&a, drawer_exec);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, drawer_slid);
    drawer_exec(drawer, from);
    lv_anim_start(&a);
}

void drawer_hidden(lv_anim_t*) {
    if (drawer) lv_obj_add_flag(drawer, LV_OBJ_FLAG_HIDDEN);
    statusbar::set_on_wallpaper(true);
    statusbar::set_clock_visible(false);  // the home clock widget is back in view
    os::back_gesture_refresh();
    drawer_free_pics();
}

// Open: only the home copy is kept (for the closing slide; the drawer is
// rendered again then, as it is scrolled)
void drawer_shown(lv_anim_t*) {
    destroy_buf(drawer_pic);
    hal::sprite_free(drawer_corners);
    drawer_corners = nullptr;
}

void show_drawer() {
    if (!drawer || !lv_obj_has_flag(drawer, LV_OBJ_FLAG_HIDDEN)) return;
    lv_anim_delete(drawer, nullptr);
    compose::end(drawer_slide);
    bool fast = drawer_take_under();  // before the drawer shows: the panel is home
    lv_obj_remove_flag(drawer, LV_OBJ_FLAG_HIDDEN);
    drawer_opened_at = lv_tick_get();
    lv_obj_scroll_to_y(lv_obj_get_child(drawer, -1), 0, LV_ANIM_OFF);
    lv_obj_set_style_translate_y(drawer, SCREEN_H, 0);
    // The status bar is blended as it shows now (on the wallpaper, like in the home copy)
    fast = fast && drawer_take_pic() && compose::begin(drawer_slide);
    statusbar::set_on_wallpaper(false);  // the drawer is a plain sheet
    statusbar::set_clock_visible(true);   // and covers the home clock widget
    os::back_gesture_refresh();
    slide_drawer(SCREEN_H, 0, theme::ANIM_NORMAL + 40, fast, drawer_shown);
}

void close_drawer() {
    if (!drawer || lv_obj_has_flag(drawer, LV_OBJ_FLAG_HIDDEN)) return;
    lv_anim_delete(drawer, nullptr);
    compose::end(drawer_slide);
    // The home copy from the opening, the drawer as it is scrolled now
    bool fast = drawer_under && drawer_take_pic();
    if (fast) {
        // Home's status bar look from the start: it is in the home copy, and blended over it
        statusbar::set_on_wallpaper(true);
        statusbar::set_clock_visible(false);
        fast = compose::begin(drawer_slide);
    }
    slide_drawer(lv_obj_get_style_translate_y(drawer, 0), SCREEN_H, theme::ANIM_NORMAL, fast, drawer_hidden);
}

void build_drawer(lv_obj_t* scr) {
    auto& p = theme::p();
    constexpr int RADIUS = theme::RADIUS_L;

    // Taller than the screen so only the top corners are rounded
    drawer = ui::box(scr);
    lv_obj_set_size(drawer, SCREEN_W, SCREEN_H + RADIUS);
    lv_obj_set_style_bg_color(drawer, p.bg, 0);
    // LVGL has no real blur, so keep the library as a clean opaque system sheet
    // instead of letting the home text bleed through a fake glass layer.
    lv_obj_set_style_bg_opa(drawer, LV_OPA_COVER, 0);
    lv_obj_set_style_border_opa(drawer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(drawer, 0, 0);
    lv_obj_set_style_radius(drawer, RADIUS, 0);
    lv_obj_add_flag(drawer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(drawer, LV_OBJ_FLAG_GESTURE_BUBBLE);  // its swipes must not reach the home screen
    ui::on_event(drawer, LV_EVENT_GESTURE, [](lv_event_t*) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        if (dir != LV_DIR_BOTTOM && dir != LV_DIR_RIGHT) return;
        lv_indev_wait_release(lv_indev_active());  // the lifting finger must not tap what's below
        close_drawer();
    });
    ui::on_event(drawer, LV_EVENT_DELETE, [](lv_event_t* e) {
        if (drawer != lv_event_get_target_obj(e)) return;
        drawer = nullptr;
        drawer_slide_done = nullptr;
        drawer_free_pics();
    });

    // Handle + TonyOS library title
    lv_obj_t* handle = ui::box(drawer);
    lv_obj_set_size(handle, 36, 4);
    lv_obj_align(handle, LV_ALIGN_TOP_MID, 0, ui::STATUS_H + 4);
    lv_obj_set_style_radius(handle, 2, 0);
    lv_obj_set_style_bg_color(handle, p.text_dim, 0);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);

    lv_obj_t* title = ui::label(drawer, "App library", p.text, FONT_HEADLINE);
    lv_obj_set_pos(title, PAD + 8, ui::STATUS_H + 16);

    // Alphabetical, scrolling grid
    std::vector<const AppInfo*> sorted;
    for (const auto& a : all_apps())
        if (apps::installed(a)) sorted.push_back(&a);
    std::sort(sorted.begin(), sorted.end(),
              [](const AppInfo* a, const AppInfo* b) { return strcmp(a->name, b->name) < 0; });

    lv_obj_t* scroll = ui::box(drawer);
    lv_obj_add_flag(scroll, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(scroll, LV_OBJ_FLAG_SCROLL_ELASTIC);  // at the top, a swipe down closes instead
    int top = ui::STATUS_H + 60;
    lv_obj_set_pos(scroll, 0, top);
    lv_obj_set_size(scroll, SCREEN_W, SCREEN_H - top);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_hor(scroll, PAD, 0);
    lv_obj_set_style_pad_bottom(scroll, 40, 0);  // last row clear of the screen edge
    lv_obj_t* g = grid(scroll);
    for (const AppInfo* a : sorted) app_icon(g, *a, true, false);

    lv_obj_add_flag(drawer, LV_OBJ_FLAG_HIDDEN);
}

// ---------- Home ----------

// Clock widget: a glass card with the time on the left (AM / PM small beside
// it), a hairline, then the weekday and the date on the right.
void glance(lv_obj_t* scr) {
    auto& p = theme::p();
    constexpr int SIDE_W = 150;  // right column
    lv_obj_t* w = ui::box(scr);
    lv_obj_set_size(w, SCREEN_W - 2 * PAD, WIDGET_H);
    lv_obj_set_pos(w, PAD, ui::STATUS_H + 8);
    ui::glass(w, theme::RADIUS_L);
    lv_obj_set_style_pad_hor(w, 22, 0);

    lv_obj_t* row = ui::box(w);  // digits + AM / PM
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(row, 6, 0);
    lv_obj_align(row, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t* time = ui::label(row, "", p.on_glass, FONT_CLOCK_M);
    lv_obj_t* ampm = ui::label(row, "", p.on_glass_dim, FONT_LABEL);
    lv_obj_set_style_pad_bottom(ampm, 14, 0);  // near the digits' baseline

    lv_obj_t* line = ui::box(w);  // hairline between the time and the date
    lv_obj_set_size(line, 1, WIDGET_H - 44);
    lv_obj_set_style_bg_color(line, p.on_glass, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_20, 0);
    lv_obj_align(line, LV_ALIGN_RIGHT_MID, -SIDE_W - 18, 0);

    lv_obj_t* side = ui::box(w);
    lv_obj_set_size(side, SIDE_W, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(side, 2, 0);
    lv_obj_align(side, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t* day = ui::label(side, "", p.on_glass, FONT_TITLE_S);
    lv_obj_t* date = ui::label(side, "", p.on_glass_dim, FONT_BODY);
    for (lv_obj_t* l : {day, date}) lv_label_set_long_mode(l, LV_LABEL_LONG_DOT), lv_obj_set_width(l, SIDE_W);

    struct Glance { lv_obj_t *time, *ampm, *day, *date; };
    auto* g = new Glance{time, ampm, day, date};
    auto update = [](Glance* g) {
        mark_stale(lv_obj_get_parent(lv_obj_get_parent(g->time)));  // the card's swipe sprite shows the old time
        lv_label_set_text(g->time, timeutil::clock_digits().c_str());
        std::string a = timeutil::ampm();
        lv_label_set_text(g->ampm, a.c_str());
        if (a.empty()) lv_obj_add_flag(g->ampm, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(g->ampm, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(g->day, timeutil::weekday().c_str());
        lv_label_set_text(g->date, timeutil::day_month().c_str());
    };
    update(g);
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        auto* g = (Glance*)lv_timer_get_user_data(t);
        // Only when the minute changed: setting the same text still redraws
        if (timeutil::clock_digits() == lv_label_get_text(g->time) && timeutil::ampm() == lv_label_get_text(g->ampm)) return;
        auto* fn = (void (*)(Glance*))lv_obj_get_user_data(g->time);
        fn(g);
    }, 1000, g);
    void (*fn)(Glance*) = update;
    lv_obj_set_user_data(time, (void*)fn);
    ui::on_event(time, LV_EVENT_DELETE, [t, g](lv_event_t*) {
        lv_timer_delete(t);
        delete g;
    });
}

} // namespace

void home::open_drawer() { show_drawer(); }

bool home::drawer_open() { return drawer && !lv_obj_has_flag(drawer, LV_OBJ_FLAG_HIDDEN); }

void home::close_drawer() { ::close_drawer(); }

namespace {
lv_obj_t* pager = nullptr;  // tileview of the current home screen
int pages_now = 0;
}

int home::page_count() { return pager ? pages_now : 0; }

void home::show_page(int index, bool anim) {
    if (pager && index >= 0 && index < pages_now) lv_tileview_set_tile_by_index(pager, index, 0, anim ? LV_ANIM_ON : LV_ANIM_OFF);
}

lv_obj_t* home::create_screen() {
    home_icons.clear();
    arranging = false;
    dragging = nullptr;
    drag_moved = false;
    arrange_done = nullptr;
    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui::wallpaper(scr);
    auto& p = theme::p();
    ui::on_event(scr, LV_EVENT_DELETE, [scr](lv_event_t*) {
        if (arrange_done && lv_obj_get_parent(arrange_done) == scr) arrange_done = nullptr;
        home_icons.clear();
        arranging = false;
        dragging = nullptr;
        drag_moved = false;
    });

    // Swipeable pages follow the finger and snap, but the screen is a control
    // deck rather than a launcher: no persistent dock or decorative shelf.
    lv_obj_t* tv = lv_tileview_create(scr);
    pager = tv;
    ui::on_event(tv, LV_EVENT_DELETE, [](lv_event_t* e) {
        lv_obj_t* gone = lv_event_get_target_obj(e);
        if (pager == gone) pager = nullptr;
        if (pieces_tv == gone) {
            compose::end(swipe);
            free_sprites();
        }
    });
    ui::on_event(tv, LV_EVENT_SCROLL_BEGIN, [](lv_event_t*) { swipe_begin(); });
    ui::on_event(tv, LV_EVENT_SCROLL, [](lv_event_t*) { swipe_moved(); });
    ui::on_event(tv, LV_EVENT_SCROLL_END, [](lv_event_t*) { swipe_end(); });
    lv_obj_set_size(tv, SCREEN_W, PAGES_H);
    lv_obj_set_style_bg_opa(tv, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);

    // Keep the first four core apps in the utility dock; the remaining home
    // apps make up the control-deck pages above it.
    std::vector<const AppInfo*> dock, list;
    for (const AppInfo* a : apps::home_order())
        if (apps::on_home(*a) && (int)dock.size() < DOCK) dock.push_back(a);
        else list.push_back(a);
    const int first_n = COLS * FIRST_ROWS, per_page = COLS * PAGE_ROWS;
    const int pages = 1 + ((int)list.size() > first_n ? ((int)list.size() - first_n + per_page - 1) / per_page : 0);
    pages_now = pages;

    size_t next = 0;
    for (int pg = 0; pg < pages; pg++) {
        lv_dir_t dir = (lv_dir_t)((pg > 0 ? LV_DIR_LEFT : 0) | (pg < pages - 1 ? LV_DIR_RIGHT : 0));
        lv_obj_t* tile = lv_tileview_add_tile(tv, pg, 0, dir);
        lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
        if (pg == 0) glance(tile);
        lv_obj_t* g = grid(tile);
        lv_obj_set_pos(g, PAD, pg == 0 ? FIRST_TOP : PAGE_TOP);
        for (int n = pg == 0 ? first_n : per_page; n > 0 && next < list.size(); n--)
            app_icon(g, *list[next++], true, true, true);
    }

    // Page dots: the current one is solid
    lv_obj_t* dots = ui::box(scr);
    lv_obj_set_size(dots, LV_SIZE_CONTENT, 16);
    lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(dots, 6, 0);
    lv_obj_align(dots, LV_ALIGN_TOP_MID, 0, DOTS_Y);
    for (int pg = 0; pg < pages; pg++) {
        lv_obj_t* d = ui::box(dots);
        lv_obj_set_size(d, 7, 7);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(d, p.on_wall, 0);
        lv_obj_set_style_bg_opa(d, pg == 0 ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_style_anim_duration(d, theme::ANIM_FAST, 0);
    }
    ui::on_event(tv, LV_EVENT_VALUE_CHANGED, [dots, pages](lv_event_t* e) {
        int cur = (int)lv_obj_get_index(lv_tileview_get_tile_active(lv_event_get_target_obj(e)));
        for (int i = 0; i < pages; i++) {
            lv_obj_t* d = lv_obj_get_child(dots, i);
            lv_obj_set_style_bg_opa(d, i == cur ? LV_OPA_COVER : LV_OPA_40, 0);
        }
    });

    auto sleep = [] { if (settings::double_tap_lock()) os::sleep_now(); };

    // The dock: a floating capsule sized to its icons, not a full-width shelf.
    // Deep tinted glass with a hairline edge, then a divider and the "All apps"
    // key (the drawer had no visible way in). A small accent dot marks apps
    // that are open in the background.
    lv_obj_t* deck = ui::box(scr);
    lv_obj_set_size(deck, LV_SIZE_CONTENT, DOCK_H);
    lv_obj_align(deck, LV_ALIGN_BOTTOM_MID, 0, -(SCREEN_H - DOCK_Y - DOCK_H));
    lv_obj_set_style_radius(deck, LV_RADIUS_CIRCLE, 0);
    if (p.dark) {
        lv_obj_set_style_bg_color(deck, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(deck, LV_OPA_30, 0);
        lv_obj_set_style_border_color(deck, lv_color_white(), 0);
        lv_obj_set_style_border_opa(deck, LV_OPA_20, 0);
        lv_obj_set_style_border_width(deck, 1, 0);
    } else {
        ui::glass(deck, LV_RADIUS_CIRCLE);
    }
    lv_obj_set_style_pad_hor(deck, 10, 0);
    lv_obj_set_style_pad_column(deck, 6, 0);
    lv_obj_set_flex_flow(deck, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(deck, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    // The icons' own row: the parent the reorder code treats as "the dock"
    lv_obj_t* dk = ui::box(deck);
    lv_obj_set_size(dk, LV_SIZE_CONTENT, DOCK_H);
    lv_obj_set_flex_flow(dk, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dk, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(dk, 4, 0);
    for (const AppInfo* a : dock) {
        lv_obj_t* c = app_icon(dk, *a, false, true, true);
        lv_obj_set_width(c, ICON + 8);
        if (apps::running(*a)) {
            lv_obj_t* dot = ui::box(c);
            lv_obj_add_flag(dot, LV_OBJ_FLAG_IGNORE_LAYOUT);
            lv_obj_set_size(dot, 5, 5);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, p.accent, 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_align(dot, LV_ALIGN_BOTTOM_MID, 0, 2);
        }
    }
    if (dock.empty()) {  // keep a drop target while arranging, but no empty gap
        lv_obj_set_width(dk, 1);
    } else {
        lv_obj_t* divider = ui::box(deck);
        lv_obj_set_size(divider, 1, 38);
        lv_obj_set_style_bg_color(divider, p.dark ? p.on_wall : p.on_glass, 0);
        lv_obj_set_style_bg_opa(divider, LV_OPA_30, 0);
        lv_obj_set_style_margin_hor(divider, 4, 0);
    }
    lv_obj_t* all = ui::box(deck);
    lv_obj_set_size(all, ICON, ICON);
    lv_obj_set_style_radius(all, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(all, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(all, p.dark ? LV_OPA_20 : LV_OPA_50, 0);
    lv_obj_set_style_bg_opa(all, p.dark ? LV_OPA_40 : LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_add_flag(all, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(all, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_t* all_ic = ui::label(all, ICON_APPS, p.dark ? p.on_wall : p.on_glass, FONT_ICON);
    lv_obj_center(all_ic);
    ui::on_click(all, [] { if (!arranging) show_drawer(); });
    ui::on_double_tap(deck, sleep);

    collect_pieces(tv);  // sprites for fast swipes, made once the screen is still

    arrange_done = ui::button(scr, "Done", p.accent, finish_arrange);
    lv_obj_set_size(arrange_done, 78, 36);
    lv_obj_align(arrange_done, LV_ALIGN_TOP_RIGHT, -14, ui::STATUS_H + 4);
    lv_obj_add_flag(arrange_done, LV_OBJ_FLAG_HIDDEN);

    build_drawer(scr);  // swipe up opens it (no button: the home screen stays clean)

    // Double-tap an empty spot to lock and turn the screen off (Settings > Lock screen)
    ui::on_double_tap(scr, sleep);
    for (uint32_t i = 0; i < lv_obj_get_child_count(tv); i++) ui::on_double_tap(lv_obj_get_child(tv, i), sleep);

    // Swipe up: app drawer. Swipe down: notification shade.
    ui::on_event(scr, LV_EVENT_GESTURE, [](lv_event_t*) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        if (dir != LV_DIR_TOP && dir != LV_DIR_BOTTOM) return;
        // The swipe ends here: lifting the finger must not open the app that
        // slides in under it (or the one where the swipe started)
        lv_indev_wait_release(lv_indev_active());
        if (dir == LV_DIR_TOP) show_drawer();
        else shade::open();
    });

    return scr;
}
