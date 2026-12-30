#include "shell/statusbar.h"
#include "shell/os.h"
#include "core/devbattery.h"
#include "core/powersave.h"
#include "core/events.h"
#include "core/network.h"
#include "hal/hal.h"
#include "core/notify.h"
#include "core/settings.h"
#include "shell/shade.h"
#include "ui/theme.h"
#include "core/timeutil.h"
#include "ui/ui.h"
#include "config.h"

#include <set>
#include <string>

namespace {

constexpr int MAX_NOTIF_ICONS = 3;

lv_obj_t* bar = nullptr;
lv_obj_t* time_lbl = nullptr;
lv_obj_t* notif_lbl = nullptr;
lv_obj_t* system_lbl = nullptr;
lv_obj_t* batt_pct = nullptr;  // "87%", hidden without a battery
lv_obj_t* batt_icon = nullptr;
lv_timer_t* timer = nullptr;
bool subscribed = false;
bool visible = false;
bool clock_visible = true;
bool on_wallpaper = false;

void paint() {
    if (!bar) return;
    auto& p = theme::p();
    lv_obj_set_style_text_color(time_lbl, on_wallpaper ? p.on_wall : p.text, 0);
    lv_obj_set_style_text_color(notif_lbl, on_wallpaper ? p.on_wall_dim : p.text_dim, 0);
    lv_obj_set_style_text_color(system_lbl, on_wallpaper ? p.on_wall : p.text, 0);
    lv_obj_set_style_text_color(batt_pct, on_wallpaper ? p.on_wall : p.text, 0);
    // Low and not charging: red, like a phone
    bool low = devbattery::present() && devbattery::charging() != 1 && devbattery::percent() <= 15;
    // Battery saver on: amber
    lv_color_t c = low                   ? lv_color_hex(0xE5484D)
                   : powersave::active() ? lv_color_hex(0xE0A43A)
                   : on_wallpaper        ? p.on_wall
                                         : p.text;
    lv_obj_set_style_text_color(batt_icon, c, 0);
}
int32_t press_y = 0;

void tick(lv_timer_t*) {
    if (time_lbl) lv_label_set_text(time_lbl, timeutil::clock().c_str());
}

int32_t pointer_y() {
    lv_point_t pt;
    lv_indev_get_point(lv_indev_active(), &pt);
    return pt.y;
}

void refresh_icons();

} // namespace

void statusbar::rebuild() {
    auto& p = theme::p();
    if (bar) lv_obj_delete(bar);
    if (!subscribed) {
        subscribed = true;
        events::subscribe(events::Event::Notifications, refresh_icons);
        events::subscribe(events::Event::StatusIcons, refresh_icons);
    }

    bar = ui::box(lv_layer_top());
    lv_obj_set_size(bar, SCREEN_W, ui::STATUS_H);
    lv_obj_set_style_pad_hor(bar, 20, 0);
    lv_obj_add_flag(bar, LV_OBJ_FLAG_CLICKABLE);

    // Left: time + icons of apps with notifications
    lv_obj_t* left = ui::box(bar);
    lv_obj_set_size(left, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(left, 10, 0);
    lv_obj_align(left, LV_ALIGN_LEFT_MID, 0, 0);
    time_lbl = ui::label(left, "", p.text, FONT_LABEL);
    notif_lbl = ui::label(left, "", p.text_dim, FONT_SMALL);  // icons via fallback
    lv_obj_set_style_text_letter_space(notif_lbl, 6, 0);

    // Right: system icons, then the battery (only when one is connected)
    lv_obj_t* right = ui::box(bar);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 6, 0);
    lv_obj_align(right, LV_ALIGN_RIGHT_MID, 0, 0);
    system_lbl = ui::label(right, "", p.text, FONT_ICON_S);
    lv_obj_set_style_text_letter_space(system_lbl, 8, 0);
    lv_obj_set_style_margin_right(system_lbl, 4, 0);
    batt_pct = ui::label(right, "", p.text, FONT_SMALL);
    batt_icon = ui::label(right, "", p.text, FONT_ICON_S);

    // Pull down to open the shade
    ui::on_event(bar, LV_EVENT_PRESSED, [](lv_event_t*) {
        press_y = pointer_y();
        shade::drag_begin();
    });
    ui::on_event(bar, LV_EVENT_PRESSING, [](lv_event_t*) { shade::drag_move(pointer_y() - press_y); });
    ui::on_event(bar, LV_EVENT_RELEASED, [](lv_event_t*) { shade::drag_end(pointer_y() - press_y); });
    ui::on_event(bar, LV_EVENT_PRESS_LOST, [](lv_event_t*) { shade::drag_end(pointer_y() - press_y); });

    if (!timer) timer = lv_timer_create(tick, 1000, nullptr);
    tick(nullptr);
    refresh_icons();
    set_visible(visible);
    set_clock_visible(clock_visible);
    paint();
}

namespace {

void refresh_icons() {
    if (!bar) return;

    // One icon per app, newest first
    std::string icons;
    std::set<std::string> seen;
    int shown = 0;
    for (const auto& n : notify::items()) {
        if (seen.count(n.app)) continue;
        seen.insert(n.app);
        if (shown++ == MAX_NOTIF_ICONS) {
            icons += "\xE2\x80\xA2";  // bullet: more
            break;
        }
        icons += n.icon;
    }
    lv_label_set_text(notif_lbl, icons.c_str());

    std::string sys;
    if (os::memory_low) sys += ICON_MEMORY;  // stays while memory is low (the notification can be dismissed)
    if (settings::dnd()) sys += ICON_DO_NOT_DISTURB_ON;
    if (settings::bt()) sys += ICON_BLUETOOTH;
    hal::WifiStatus wifi = hal::wifi_status();
    if (!settings::wifi()) sys += ICON_WIFI_OFF;
    else if (wifi.connected) sys += network::signal_icon(wifi.rssi);
    lv_label_set_text(system_lbl, sys.c_str());

    bool batt = devbattery::present();
    for (lv_obj_t* o : {batt_pct, batt_icon}) {
        if (batt) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    if (batt) {
        lv_label_set_text_fmt(batt_pct, "%d%%", devbattery::percent());
        lv_label_set_text(batt_icon, devbattery::icon());
    }
    paint();
}

} // namespace

void statusbar::set_visible(bool v) {
    visible = v;
    if (!bar) return;
    if (v) lv_obj_remove_flag(bar, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
}

void statusbar::set_clock_visible(bool v) {
    clock_visible = v;
    if (!time_lbl) return;
    if (v) lv_obj_remove_flag(time_lbl, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(time_lbl, LV_OBJ_FLAG_HIDDEN);
}

void statusbar::set_on_wallpaper(bool on) {
    on_wallpaper = on;
    paint();
}
