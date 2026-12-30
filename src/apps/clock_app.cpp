#include "apps/apps.h"
#include "config.h"
#include "core/clocksvc.h"
#include "core/timeutil.h"
#include "shell/os.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <string>

namespace {

// ---------- Alarm ----------

// The live time and date on top, so the app is a clock and not only a list
void now_header(lv_obj_t* c) {
    auto& p = theme::p();
    lv_obj_t* h = ui::box(c);
    lv_obj_set_size(h, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(h, 6, 0);
    lv_obj_set_style_pad_bottom(h, 14, 0);
    lv_obj_set_style_pad_row(h, 8, 0);  // the numeral font's line box is tight below the digits
    lv_obj_set_flex_flow(h, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* time = ui::label(h, timeutil::clock().c_str(), p.text, FONT_CLOCK_M);
    ui::label(h, timeutil::date_long().c_str(), p.text_dim, FONT_BODY);  // the time's next sibling
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        lv_obj_t* tl = (lv_obj_t*)lv_timer_get_user_data(t);
        std::string now = timeutil::clock();
        if (now != lv_label_get_text(tl)) {
            lv_label_set_text(tl, now.c_str());
            lv_label_set_text(lv_obj_get_sibling(tl, 1), timeutil::date_long().c_str());
        }
    }, 1000, time);
    ui::on_event(time, LV_EVENT_DELETE, [t](lv_event_t*) { lv_timer_delete(t); });
}

void add_alarm() {
    ui::time_picker("New alarm", 7, 0, [](int h, int m) {
        clocksvc::alarms().push_back({h, m, true});
        clocksvc::save_alarms();
        os::refresh();
    });
}

void alarms_page(lv_obj_t* c) {
    auto& p = theme::p();
    auto& list = clocksvc::alarms();
    now_header(c);

    if (list.empty()) {
        ui::empty_state(c, ICON_ALARM, "No alarms", "Add one and it rings even when the Clock app is closed.");
        lv_obj_t* add = ui::button(c, ICON_ALARM_ADD "  Add alarm", p.accent, add_alarm);
        lv_obj_set_style_margin_top(add, 8, 0);
        return;
    }
    lv_obj_t* cap = ui::label(c, ui::upper("Alarms").c_str(), p.text_dim, FONT_SMALL);
    lv_obj_set_style_text_letter_space(cap, 1, 0);
    lv_obj_set_style_pad_left(cap, 16, 0);

    for (size_t i = 0; i < list.size(); i++) {
        const auto& a = list[i];
        lv_obj_t* card = ui::card(c);
        lv_obj_set_style_pad_hor(card, 20, 0);
        lv_obj_set_style_pad_ver(card, 14, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(card, p.surface3, LV_STATE_PRESSED);

        lv_obj_t* texts = ui::box(card);
        lv_obj_set_size(texts, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(texts, 6, 0);
        ui::label(texts, clocksvc::format(a.hour, a.minute).c_str(), a.on ? p.text : p.text_dim, FONT_CLOCK_S);
        ui::label(texts, a.on ? "Every day" : "Off", p.text_dim, FONT_SMALL);

        lv_obj_t* sw = lv_switch_create(card);
        ui::style_switch(sw);
        lv_obj_remove_flag(sw, LV_OBJ_FLAG_GESTURE_BUBBLE);
        if (a.on) lv_obj_add_state(sw, LV_STATE_CHECKED);
        ui::on_event(sw, LV_EVENT_VALUE_CHANGED, [i](lv_event_t* e) {
            clocksvc::alarms()[i].on = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
            clocksvc::save_alarms();
            os::refresh();
        });

        ui::on_click(card, [i] {
            auto& al = clocksvc::alarms()[i];
            ui::time_picker("Edit alarm", al.hour, al.minute,
                      [i](int h, int m) {
                          clocksvc::alarms()[i] = {h, m, true};
                          clocksvc::save_alarms();
                          os::refresh();
                      },
                      [i] {
                          auto& l = clocksvc::alarms();
                          l.erase(l.begin() + i);
                          clocksvc::save_alarms();
                          os::refresh();
                      });
        });
    }

    if ((int)list.size() < clocksvc::MAX_ALARMS) {
        // Secondary once alarms exist: the list is the page's content
        lv_obj_t* add = ui::tonal_button(c, ICON_ALARM_ADD "  Add alarm", add_alarm);
        lv_obj_set_style_margin_top(add, 8, 0);
    }
}

} // namespace

void clock_app::build(lv_obj_t* c) { alarms_page(c); }
