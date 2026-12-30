#include "shell/homebar.h"
#include "shell/apps.h"
#include "config.h"
#include "shell/os.h"
#include "ui/theme.h"
#include "ui/ui.h"

namespace {

constexpr int ZONE_W = 200;   // touch area, wider and taller than the line
constexpr int ZONE_H = 28;
constexpr int LINE_W = 96;
constexpr int LINE_H = 5;
constexpr int TRIGGER = 60;   // drag distance that counts as "home"

lv_obj_t* zone = nullptr;
lv_obj_t* line = nullptr;
bool enabled = false;
int32_t start_y = 0;

int32_t pulled() {
    lv_point_t pt;
    lv_indev_get_point(lv_indev_active(), &pt);
    return LV_MAX(0, start_y - pt.y);
}

void go_home() {
    if (home::drawer_open()) home::close_drawer();
    else os::show_home();
}

} // namespace

void homebar::rebuild() {
    if (zone) lv_obj_delete(zone);
    auto& p = theme::p();
    zone = ui::box(lv_layer_top());
    lv_obj_set_size(zone, ZONE_W, ZONE_H);
    lv_obj_align(zone, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(zone, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(zone, LV_OBJ_FLAG_GESTURE_BUBBLE);

    line = ui::box(zone);
    lv_obj_set_size(line, LINE_W, LINE_H);
    lv_obj_align(line, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_radius(line, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(line, p.text, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_60, 0);

    ui::on_event(zone, LV_EVENT_PRESSED, [](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        start_y = pt.y;
        lv_anim_delete(line, nullptr);
    });
    ui::on_event(zone, LV_EVENT_PRESSING, [](lv_event_t*) {
        // The line follows the finger at half speed, stops once "home" is armed
        int32_t d = pulled();
        lv_obj_set_style_translate_y(line, -LV_MIN(d / 2, TRIGGER / 2), 0);
        lv_obj_set_style_bg_opa(line, d >= TRIGGER ? LV_OPA_COVER : LV_OPA_60, 0);
    });
    auto release = [](lv_event_t*) {
        int32_t d = pulled();
        ui::anim_translate_y(line, lv_obj_get_style_translate_y(line, 0), 0, theme::ANIM_FAST);
        lv_obj_set_style_bg_opa(line, LV_OPA_60, 0);
        if (d >= TRIGGER) go_home();
    };
    ui::on_event(zone, LV_EVENT_RELEASED, release);
    ui::on_event(zone, LV_EVENT_PRESS_LOST, release);
    set_enabled(enabled);
}

void homebar::set_enabled(bool on) {
    enabled = on;
    if (!zone) return;
    if (on) {
        lv_obj_remove_flag(zone, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(zone);
    } else {
        lv_obj_add_flag(zone, LV_OBJ_FLAG_HIDDEN);
    }
}
