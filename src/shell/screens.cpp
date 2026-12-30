#include "shell/screens.h"
#include "config.h"
#include "core/bluetooth.h"
#include "core/clocksvc.h"
#include "core/tonyx.h"
#include "core/update.h"
#include "shell/os.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <memory>

namespace {

// Full-screen layer that swallows touches
lv_obj_t* cover(lv_color_t bg, lv_opa_t opa) {
    lv_obj_t* r = ui::box(lv_layer_top());
    lv_obj_set_size(r, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(r, bg, 0);
    lv_obj_set_style_bg_opa(r, opa, 0);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    return r;
}

// Centered card with the Bluetooth icon (pairing code, file transfer)
lv_obj_t* bt_card(lv_obj_t* parent) {
    auto& p = theme::p();
    lv_obj_t* d = ui::box(parent);
    lv_obj_set_size(d, 380, LV_SIZE_CONTENT);
    lv_obj_center(d);
    lv_obj_set_style_bg_color(d, p.surface2, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(d, 28, 0);
    lv_obj_set_style_pad_all(d, 24, 0);
    lv_obj_set_style_pad_row(d, 12, 0);
    lv_obj_set_flex_flow(d, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(d, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui::icon_tile(d, ICON_BLUETOOTH, 56, p.accent_container, p.on_accent_container, FONT_ICON_L);
    return d;
}

// ---------- Alarm ringing ----------

lv_obj_t* ring_obj = nullptr;

void pulse(void* obj, int32_t v) {
    lv_obj_set_size((lv_obj_t*)obj, v, v);
    lv_obj_center((lv_obj_t*)obj);
}

void close_ring() {
    if (ring_obj) lv_obj_delete_async(ring_obj);
    ring_obj = nullptr;
}

lv_obj_t* ring_button(lv_obj_t* parent, const char* icon, const char* text, lv_color_t bg, lv_color_t fg,
                      std::function<void()> fn) {
    lv_obj_t* b = ui::box(parent);
    lv_obj_set_size(b, 196, 64);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_darken(bg, 30), LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    std::string t = std::string(icon) + "  " + text;
    lv_obj_t* l = ui::label(b, t.c_str(), fg, FONT_TITLE);
    lv_obj_center(l);
    ui::on_click(b, std::move(fn));
    return b;
}

void ring(const std::string& time, const char* sub) {
    auto& p = theme::p();
    os::wake();
    if (ring_obj) lv_obj_delete(ring_obj);

    lv_obj_t* r = cover(p.bg, LV_OPA_COVER);
    ring_obj = r;

    // Pulsing circle behind the time, centered above the buttons
    lv_obj_t* stage = ui::box(r);
    lv_obj_set_size(stage, SCREEN_W, 330);
    lv_obj_t* halo = ui::box(stage);
    lv_obj_set_style_radius(halo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(halo, p.accent_container, 0);
    lv_obj_set_style_bg_opa(halo, LV_OPA_COVER, 0);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, halo);
    lv_anim_set_exec_cb(&a, pulse);
    lv_anim_set_values(&a, 240, 290);
    lv_anim_set_duration(&a, 900);
    lv_anim_set_playback_duration(&a, 900);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    pulse(halo, 240);
    lv_anim_start(&a);

    lv_obj_t* k = ui::label(stage, "Alarm", p.on_accent_container, FONT_TITLE);
    lv_obj_align(k, LV_ALIGN_CENTER, 0, -62);
    lv_obj_t* b = ui::label(stage, time.c_str(), p.on_accent_container, FONT_CLOCK_M);
    lv_obj_align(b, LV_ALIGN_CENTER, 0, 0);
    lv_obj_t* s = ui::label(stage, sub, p.on_accent_container, FONT_BODY);
    lv_obj_align(s, LV_ALIGN_CENTER, 0, 52);

    lv_obj_t* row = ui::box(r);
    lv_obj_set_size(row, SCREEN_W, 80);
    lv_obj_align(row, LV_ALIGN_BOTTOM_MID, 0, -40);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ring_button(row, ICON_SNOOZE, "Snooze", p.surface3, p.text, [] { clocksvc::snooze(); });
    ring_button(row, ICON_ALARM_OFF, "Stop", p.accent, p.on_accent, [] { clocksvc::stop_ringing(); });

    ui::on_event(r, LV_EVENT_DELETE, [r](lv_event_t*) {
        if (ring_obj == r) ring_obj = nullptr;
    });
}

// ---------- Bluetooth pairing code ----------

lv_obj_t* code_dialog = nullptr;

void close_code() {
    if (code_dialog) lv_obj_delete_async(code_dialog);
    code_dialog = nullptr;
}

// Full-screen card with the 6-digit code the phone asks for
void show_code(uint32_t key) {
    close_code();
    if (!key) return;  // pairing finished or cancelled
    os::wake();
    auto& p = theme::p();
    code_dialog = cover(lv_color_black(), LV_OPA_50);
    lv_obj_t* d = bt_card(code_dialog);
    ui::label(d, "Pair with " OS_NAME, p.text, FONT_HEADLINE);
    char buf[16];
    lv_snprintf(buf, sizeof(buf), "%03u %03u", (unsigned)(key / 1000), (unsigned)(key % 1000));
    ui::label(d, buf, p.accent, FONT_DISPLAY);
    lv_obj_t* t = ui::label(d, "Type this code on your phone or Mac. Only pair devices you trust: they can control TonyOS.",
                            p.text_dim, FONT_BODY);
    lv_obj_set_width(t, lv_pct(100));
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    ui::text_button(d, "Hide", [] { close_code(); });
}

// ---------- Bluetooth file transfer ----------

struct Transfer {
    lv_obj_t* root;
    lv_obj_t* bar;
    lv_obj_t* pct;
};
Transfer* transfer = nullptr;

void close_transfer() {
    if (!transfer) return;
    lv_obj_delete(transfer->root);
    delete transfer;
    transfer = nullptr;
}

void show_transfer(const std::string& title, const std::string& name) {
    close_transfer();
    os::wake();
    auto& p = theme::p();
    transfer = new Transfer{};
    transfer->root = cover(lv_color_black(), LV_OPA_50);
    lv_obj_t* d = bt_card(transfer->root);
    ui::label(d, title.c_str(), p.text, FONT_HEADLINE);
    lv_obj_t* n = ui::label(d, name.c_str(), p.text_dim, FONT_BODY);
    lv_obj_set_width(n, lv_pct(100));
    lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    transfer->bar = lv_bar_create(d);
    lv_obj_set_size(transfer->bar, 300, 10);
    lv_obj_set_style_bg_color(transfer->bar, p.surface3, 0);
    lv_obj_set_style_bg_color(transfer->bar, p.accent, LV_PART_INDICATOR);
    lv_bar_set_range(transfer->bar, 0, 100);
    transfer->pct = ui::label(d, "0%", p.text_dim, FONT_BODY);
}

void transfer_progress(int pct) {
    if (!transfer) return;
    lv_bar_set_value(transfer->bar, pct, LV_ANIM_OFF);
    lv_label_set_text_fmt(transfer->pct, "%d%%", pct);
    lv_display_trigger_activity(nullptr);  // no sleeping mid-transfer
}

// ---------- Update progress ----------

struct UpdatePage {
    lv_obj_t* root;
    lv_obj_t* title;
    lv_obj_t* bar;
    lv_obj_t* pct;
    lv_obj_t* note;
    lv_obj_t* ok;
};
UpdatePage* up = nullptr;

void set_hidden(lv_obj_t* o, bool hidden) {
    if (hidden) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
}

void open_update() {
    auto& p = theme::p();
    os::wake();
    up = new UpdatePage{};
    lv_obj_t* r = cover(p.bg, LV_OPA_COVER);  // nothing behind it can be touched
    up->root = r;
    lv_obj_remove_flag(r, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(r, 14, 0);
    lv_obj_set_style_pad_hor(r, 40, 0);

    ui::icon_tile(r, ICON_SYSTEM_UPDATE, 96, p.accent_container, p.on_accent_container, FONT_ICON_XL);
    up->title = ui::label(r, "", p.text, FONT_HEADLINE);
    up->bar = lv_bar_create(r);
    lv_obj_set_size(up->bar, 320, 10);
    lv_obj_set_style_bg_color(up->bar, p.surface3, 0);
    lv_obj_set_style_bg_color(up->bar, p.accent, LV_PART_INDICATOR);
    lv_bar_set_range(up->bar, 0, 100);
    up->pct = ui::label(r, "", p.text_dim, FONT_TITLE_S);
    up->note = ui::label(r, "", p.text_dim, FONT_BODY);
    lv_obj_set_width(up->note, lv_pct(100));
    lv_obj_set_style_text_align(up->note, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(up->note, LV_LABEL_LONG_WRAP);
}

void show_update(const update::Page& pg) {
    if (!up) open_update();
    lv_label_set_text(up->title, pg.title.c_str());
    lv_label_set_text(up->note, pg.note.c_str());
    set_hidden(up->bar, !pg.bar);
    set_hidden(up->pct, !pg.bar);
    lv_bar_set_value(up->bar, pg.value, LV_ANIM_ON);
    if (pg.show_pct) lv_label_set_text_fmt(up->pct, "%d%%", pg.value);
    else lv_label_set_text(up->pct, "");
    if (pg.failed && !up->ok) {
        up->ok = ui::button(up->root, "OK", theme::p().accent, [] { update::dismiss(); });
        lv_obj_set_width(up->ok, 160);
    }
    lv_display_trigger_activity(nullptr);  // no auto sleep while installing
}

void close_update() {
    if (!up) return;
    lv_obj_delete_async(up->root);  // may be closing from its own OK button
    delete up;
    up = nullptr;
}

// ---------- TonyX: a Mac asks to pair ----------

lv_obj_t* pair_dialog = nullptr;

void close_pair() {
    if (pair_dialog) lv_obj_delete_async(pair_dialog);
    pair_dialog = nullptr;
}

void ask_pair(const std::string& mac, std::function<void(bool)> answer) {
    close_pair();
    os::wake();
    auto& p = theme::p();
    pair_dialog = cover(lv_color_black(), LV_OPA_50);
    lv_obj_t* d = bt_card(pair_dialog);
    ui::label(d, "Pair this Mac?", p.text, FONT_HEADLINE);
    lv_obj_t* n = ui::label(d, mac.c_str(), p.accent, FONT_TITLE_S);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    lv_obj_set_width(n, lv_pct(100));
    lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t* t = ui::label(d, "TonyX will show its data here and can start its registered projects and actions. "
                               "Only allow your own Mac.", p.text_dim, FONT_BODY);
    lv_obj_set_width(t, lv_pct(100));
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_t* row = ui::box(d);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 10, 0);
    auto shared = std::make_shared<std::function<void(bool)>>(std::move(answer));
    lv_obj_t* no = ui::tonal_button(row, "Don't allow", [shared] {
        close_pair();
        if (*shared) (*shared)(false);
        *shared = nullptr;
    });
    lv_obj_set_flex_grow(no, 1);
    lv_obj_t* yes = ui::button(row, "Allow", p.accent, [shared] {
        close_pair();
        if (*shared) (*shared)(true);
        *shared = nullptr;
    });
    lv_obj_set_flex_grow(yes, 1);
}

} // namespace

void screens::install() {
    tonyx::set_view({show_code, ask_pair});
    clocksvc::set_view({ring, close_ring});
    bluetooth::set_view({show_code, show_transfer, transfer_progress, close_transfer});
    update::set_view({show_update, close_update});
}
