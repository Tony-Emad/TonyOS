#include "shell/backgesture.h"
#include "config.h"
#include "shell/os.h"
#include "ui/theme.h"
#include "ui/ui.h"

namespace {

constexpr int EDGE_W = 16;      // touch strip width
constexpr int TRIGGER = 72;     // drag distance that counts as "back"
constexpr int BUBBLE = 44;

lv_obj_t* strips[2] = {nullptr, nullptr};  // left, right
lv_obj_t* bubble = nullptr;
bool enabled = false;
int32_t start_x = 0;
// Left edge on a page: the page itself follows the finger (os::back_drag_*).
// Elsewhere (right edge, app drawer) the arrow bubble shows instead.
enum class Drag { None, Page, Bubble };
Drag drag = Drag::None;
int32_t last_x = 0;
uint32_t last_t = 0;
int32_t speed = 0;  // px per 100 ms, for flicks

lv_point_t pointer() {
    lv_point_t pt;
    lv_indev_get_point(lv_indev_active(), &pt);
    return pt;
}

void bubble_hidden(lv_anim_t*) {
    if (bubble) lv_obj_add_flag(bubble, LV_OBJ_FLAG_HIDDEN);
}

// Distance dragged inwards, 0 if moving the wrong way
int32_t pulled(bool left) {
    int32_t dx = pointer().x - start_x;
    return LV_MAX(0, left ? dx : -dx);
}

void place_bubble(bool left, int32_t d) {
    auto& p = theme::p();
    // Moves in at half the finger speed, stops once "back" is armed
    int32_t inset = LV_MIN(d / 2, TRIGGER / 2) - BUBBLE / 2;
    int32_t x = left ? inset : SCREEN_W - BUBBLE - inset;
    int32_t y = LV_CLAMP(ui::STATUS_H, pointer().y - BUBBLE / 2, SCREEN_H - BUBBLE);
    lv_obj_set_pos(bubble, x, y);
    bool armed = d >= TRIGGER;
    lv_obj_set_style_bg_color(bubble, armed ? p.accent : p.surface3, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(bubble, 0), armed ? p.on_accent : p.text, 0);
}

void make_strip(int side) {
    bool left = side == 0;
    lv_obj_t* s = ui::box(lv_layer_top());
    strips[side] = s;
    lv_obj_set_size(s, EDGE_W, SCREEN_H - ui::STATUS_H);
    lv_obj_set_pos(s, left ? 0 : SCREEN_W - EDGE_W, ui::STATUS_H);
    lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_GESTURE_BUBBLE);

    ui::on_event(s, LV_EVENT_PRESSED, [](lv_event_t*) {
        start_x = last_x = pointer().x;
        last_t = lv_tick_get();
        speed = 0;
        drag = Drag::None;
        lv_anim_delete(bubble, nullptr);
        lv_obj_move_foreground(bubble);
    });
    ui::on_event(s, LV_EVENT_PRESSING, [left](lv_event_t*) {
        int32_t d = pulled(left);
        int32_t x = pointer().x;
        uint32_t dt = lv_tick_elaps(last_t);
        if (dt >= 16) {
            speed = (x - last_x) * 100 / (int32_t)dt;
            last_x = x;
            last_t = lv_tick_get();
        }
        if (drag == Drag::None) {
            if (d < 8) return;
            drag = left && os::back_drag_begin() ? Drag::Page : Drag::Bubble;
        }
        if (drag == Drag::Page) {
            os::drag_move(d);
            return;
        }
        lv_obj_remove_flag(bubble, LV_OBJ_FLAG_HIDDEN);
        place_bubble(left, d);
    });
    auto release = [left](lv_event_t*) {
        int32_t d = pulled(left);
        if (drag == Drag::Page) {
            drag = Drag::None;
            // A third of the way, or a quick flick to the right, goes back
            os::drag_end(d > SCREEN_W / 3 || speed > 60);
            return;
        }
        drag = Drag::None;
        // Slide the bubble back out to the edge
        int32_t x = lv_obj_get_x(bubble);
        int32_t out = left ? -BUBBLE : SCREEN_W;
        lv_obj_set_x(bubble, out);
        ui::anim_translate_x(bubble, x - out, 0, theme::ANIM_FAST, bubble_hidden);
        if (d >= TRIGGER) os::back();
    };
    ui::on_event(s, LV_EVENT_RELEASED, release);
    ui::on_event(s, LV_EVENT_PRESS_LOST, release);
}

void apply_enabled() {
    for (lv_obj_t* s : strips) {
        if (!s) continue;
        if (enabled) lv_obj_remove_flag(s, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s, LV_OBJ_FLAG_HIDDEN);
    }
}

} // namespace

void backgesture::rebuild() {
    for (lv_obj_t*& s : strips) {
        if (s) lv_obj_delete(s);
        s = nullptr;
    }
    if (bubble) lv_obj_delete(bubble);

    auto& p = theme::p();
    bubble = ui::icon_tile(lv_layer_top(), ICON_ARROW_BACK, BUBBLE, p.surface3, p.text, FONT_ICON);
    lv_obj_add_flag(bubble, LV_OBJ_FLAG_HIDDEN);
    make_strip(0);
    make_strip(1);
    apply_enabled();
}

void backgesture::set_enabled(bool on) {
    enabled = on;
    apply_enabled();
}
