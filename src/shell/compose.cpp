#include "shell/compose.h"
#include "config.h"
#include "src/core/lv_refr_private.h"  // lv_inv_area: drop LVGL's pending redraws
#include "src/misc/lv_area_private.h"   // lv_area_intersect
#include "src/core/lv_obj_draw_private.h"  // lv_obj_get_ext_draw_size
#include "core/logs.h"


namespace {

void free_pics(compose::Session& s) {
    for (auto* b : s.pics) lv_draw_buf_destroy(b);
    s.pics.clear();
    s.overlays.clear();
}

// The widgets on lv_layer_top as pictures to blend over each frame. False when
// one is too big to blend every frame (a scrim, a sheet).
bool take_overlays(compose::Session& s) {
    lv_obj_t* top = lv_layer_top();
    lv_obj_update_layout(top);
    // The screen being left shows a full-screen view of its own: it is in the
    // picture of that screen already (a copy of the panel), and so is all it
    // hides. Only what lies above it is blended.
    uint32_t first = 0;
    if (lv_obj_t* cover = compose::cover_of(lv_screen_active())) first = lv_obj_get_index(cover) + 1;
    for (uint32_t i = first; i < lv_obj_get_child_count(top); i++) {
        lv_obj_t* c = lv_obj_get_child(top, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || lv_obj_get_style_opa(c, 0) == LV_OPA_TRANSP) continue;
        // Empty touch catchers (gesture strips, the wake cover) draw nothing
        if (lv_obj_get_child_count(c) == 0 && lv_obj_check_type(c, &lv_obj_class) &&
            lv_obj_get_style_bg_opa(c, 0) == LV_OPA_TRANSP && lv_obj_get_style_border_width(c, 0) == 0 &&
            lv_obj_get_style_shadow_width(c, 0) == 0)
            continue;
        lv_area_t a;
        lv_obj_get_coords(c, &a);
        if (a.x2 < 0 || a.y2 < 0 || a.x1 >= SCREEN_W || a.y1 >= SCREEN_H) continue;  // off screen
        if (lv_area_get_size(&a) > (uint32_t)SCREEN_W * SCREEN_H / 4) return false;
        lv_draw_buf_t* b = lv_snapshot_take(c, LV_COLOR_FORMAT_ARGB8888);
        if (!b) return false;
        s.pics.push_back(b);
        if (b->header.stride != b->header.w * 4) return false;
        bool any = false;
        for (uint32_t k = 3; k < b->data_size && !any; k += 4) any = b->data[k] != 0;
        if (!any) continue;  // all transparent
        // The snapshot also covers what the widget draws outside itself (shadows)
        s.overlays.push_back({b->data, a.x1 - ((int)b->header.w - lv_area_get_width(&a)) / 2,
                              a.y1 - ((int)b->header.h - lv_area_get_height(&a)) / 2, (int)b->header.w,
                              (int)b->header.h});
    }
    return true;
}

// ---------- Fast scrolling ----------

lv_obj_t* fs_obj = nullptr;
lv_obj_t* fs_prev = nullptr;  // the scroller before it (a full-screen overlay over a page): back to it when it goes
int32_t fs_drawn_y = 0;    // its scroll position in the last frame drawn
bool fs_armed = false;     // its next invalidation is the scroll's: shrink it
int32_t fs_dy = 0;         // how far the content moved since that frame
lv_area_t fs_area;         // its area on screen
lv_area_t fs_bar_drawn;    // its vertical scrollbar in the last frame drawn (empty: none shown)
uint32_t fs_scrolls = 0, fs_shrunk = 0;  // fast_scroll_report()

// What doesn't move with the content was copied along with it: draw it again
// where it is, and where its copy landed (dy further). Only the first left a
// trail of home bars down the page.
void invalidate_part(const lv_area_t& a, lv_obj_t* obj, int32_t dy) {
    lv_area_t o, common;
    lv_obj_get_coords(obj, &o);
    int32_t ext = lv_obj_get_ext_draw_size(obj);  // shadows and the like
    lv_area_increase(&o, ext, ext);
    for (int k = 0; k < 2; k++) {
        if (lv_area_intersect(&common, &a, &o)) lv_inv_area(nullptr, &common);
        o.y1 += dy;
        o.y2 += dy;
    }
}

void scrollbar_now(lv_area_t& ver) {
    lv_area_t hor;
    lv_obj_get_scrollbar_area(fs_obj, &hor, &ver);
}

void invalidate_fixed(const lv_area_t& a, int32_t dy) {
    // The scrollbar thumb: where its copy landed (it moved with the rows) and
    // where it is now. Redrawing the whole column instead cost one render pass
    // per strip over the full height, every frame.
    lv_area_t now, moved = fs_bar_drawn;
    scrollbar_now(now);
    moved.y1 += dy;
    moved.y2 += dy;
    for (lv_area_t b : {fs_bar_drawn, moved, now}) {
        if (lv_area_get_width(&b) <= 0 || lv_area_get_height(&b) <= 0) continue;
        lv_area_increase(&b, 2, 2);  // anti-aliased edges
        lv_area_t common;
        if (lv_area_intersect(&common, &b, &a)) lv_inv_area(nullptr, &common);
    }
    for (lv_obj_t* parent : {lv_obj_get_parent(fs_obj), lv_layer_top()}) {
        if (!parent) continue;
        for (uint32_t i = 0; i < lv_obj_get_child_count(parent); i++) {
            lv_obj_t* c = lv_obj_get_child(parent, i);
            if (c != fs_obj && !lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) invalidate_part(a, c, dy);
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(fs_obj); i++) {  // floating children stay put
        lv_obj_t* c = lv_obj_get_child(fs_obj, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_FLOATING)) invalidate_part(a, c, dy);
    }
}

// The scroll invalidates the whole scroller: only the rows that came into view
void fs_invalidate(lv_event_t* e) {
    if (!fs_armed || !fs_obj) return;
    auto* a = (lv_area_t*)lv_event_get_param(e);
    if (a->x1 != fs_area.x1 || a->x2 != fs_area.x2 || a->y1 != fs_area.y1 || a->y2 != fs_area.y2) return;
    fs_armed = false;
    fs_shrunk++;
    if (fs_dy < 0) a->y1 = LV_MAX(a->y1, a->y2 + fs_dy + 1);  // moved up: new rows at the bottom
    else a->y2 = LV_MIN(a->y2, a->y1 + fs_dy - 1);           // moved down: at the top
    invalidate_fixed(fs_area, fs_dy);
}

void fs_frame_drawn(lv_event_t*) {
    fs_armed = false;
    if (!fs_obj) return;
    fs_drawn_y = lv_obj_get_scroll_y(fs_obj);
    scrollbar_now(fs_bar_drawn);
}

void fs_scrolled(lv_event_t* e) {
    lv_obj_t* obj = lv_event_get_target_obj(e);
    if (obj != fs_obj) return;
    fs_dy = fs_drawn_y - lv_obj_get_scroll_y(obj);  // the content moves up as the position grows
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    a.y1 = LV_MAX(a.y1, 0);
    a.y2 = LV_MIN(a.y2, SCREEN_H - 1);
    fs_scrolls++;
    fs_armed = a.x1 == 0 && a.x2 == SCREEN_W - 1 && a.y1 < a.y2 && hal::scroll_shift(a.y1, a.y2, fs_dy);
    fs_area = a;
}

} // namespace

void compose::fast_scroll_report() {
    logs::add("perf", "fast scroll: %u of %u scroll steps drew only the new rows", (unsigned)fs_shrunk, (unsigned)fs_scrolls);
    fs_shrunk = fs_scrolls = 0;
}

void compose::fast_scroll(lv_obj_t* scroller) {
    static bool hooked = false;
    if (!hooked) {
        hooked = true;
        lv_display_add_event_cb(lv_display_get_default(), fs_invalidate, LV_EVENT_INVALIDATE_AREA, nullptr);
        lv_display_add_event_cb(lv_display_get_default(), fs_frame_drawn, LV_EVENT_REFR_READY, nullptr);
    }
    if (fs_obj && fs_obj != scroller) fs_prev = fs_obj;
    fs_obj = scroller;
    fs_armed = false;
    fs_drawn_y = lv_obj_get_scroll_y(scroller);
    scrollbar_now(fs_bar_drawn);
    lv_obj_add_event_cb(scroller, fs_scrolled, LV_EVENT_SCROLL, nullptr);
    lv_obj_add_event_cb(scroller, [](lv_event_t* e) {
        lv_obj_t* gone = lv_event_get_target_obj(e);
        if (gone == fs_prev) fs_prev = nullptr;
        if (gone != fs_obj) return;
        fs_obj = fs_prev;
        fs_prev = nullptr;
        fs_armed = false;
        if (!fs_obj) return;
        fs_drawn_y = lv_obj_get_scroll_y(fs_obj);
        scrollbar_now(fs_bar_drawn);
    }, LV_EVENT_DELETE, nullptr);
}

lv_obj_t* compose::cover_of(lv_obj_t* scr) {
    if (!scr) return nullptr;
    lv_obj_t* top = lv_layer_top();
    for (int32_t i = (int32_t)lv_obj_get_child_count(top) - 1; i >= 0; i--) {
        lv_obj_t* c = lv_obj_get_child(top, i);
        if (lv_obj_get_user_data(c) != scr || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_obj_update_layout(c);  // just built: no size yet
        lv_area_t a;
        lv_obj_get_coords(c, &a);
        if (a.x1 <= 0 && a.y1 <= 0 && a.x2 >= SCREEN_W - 1 && a.y2 >= SCREEN_H - 1 &&
            lv_obj_get_style_bg_opa(c, 0) == LV_OPA_COVER && lv_obj_get_style_opa(c, 0) == LV_OPA_COVER &&
            lv_obj_get_style_translate_x(c, 0) == 0 && lv_obj_get_style_translate_y(c, 0) == 0)
            return c;
    }
    return nullptr;
}

bool compose::usable(const lv_draw_buf_t* b) {
    return b && b->header.w == SCREEN_W && b->header.h == SCREEN_H && b->header.cf == LV_COLOR_FORMAT_RGB565 &&
           b->header.stride == SCREEN_W * 2;
}

bool compose::begin(Session& s, bool overlays) {
    if (s.on || !hal::compose_supported()) return false;
    if (overlays && !take_overlays(s)) {
        free_pics(s);
        return false;
    }
    s.on = true;
    lv_inv_area(nullptr, nullptr);  // nor what changed just before (the status bar): it's in the overlays
    lv_display_enable_invalidation(nullptr, false);
    return true;
}

void compose::frame(Session& s, const hal::Span* spans, int n, const hal::SpriteAt* sprites, int n_sprites, int y_from,
                    int y_to) {
    if (!s.on) return;
    if (!hal::compose(spans, n, s.overlays.data(), (int)s.overlays.size(), sprites, n_sprites, y_from, y_to)) return end(s);
#ifdef TONYOS_PERF_AT_BOOT
    lv_display_send_event(lv_display_get_default(), LV_EVENT_RENDER_READY, nullptr);  // the frame counters
#endif
}

void compose::end(Session& s) {
    if (!s.on) return;
    s.on = false;
    free_pics(s);
    lv_display_enable_invalidation(nullptr, true);
    lv_area_t all = {0, 0, SCREEN_W - 1, SCREEN_H - 1};  // not via the screen: it may be hidden (shade)
    lv_inv_area(nullptr, &all);
}
