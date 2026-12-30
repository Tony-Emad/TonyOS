#include <cstdlib>
#include <cstring>
#include "apps/tonyx_ui.h"

#include "core/settings.h"
#include "fonts/fonts.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <algorithm>
#include <cstdio>

namespace tonyx_ui {

uint32_t level(double pct) { return pct >= 85 ? RED : pct >= 70 ? AMBER : CYAN; }

lv_obj_t* panel(lv_obj_t* parent) {
    auto& p = theme::p();
    lv_obj_t* c = ui::box(parent);
    lv_obj_set_size(c, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, p.surface, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, p.outline, 0);
    lv_obj_set_style_border_opa(c, 150, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_radius(c, theme::RADIUS_M, 0);
    lv_obj_set_style_pad_all(c, 14, 0);
    lv_obj_set_style_pad_row(c, 8, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

lv_obj_t* row(lv_obj_t* parent, int gap) {
    lv_obj_t* r = ui::box(parent);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, gap, 0);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    return r;
}

lv_obj_t* col(lv_obj_t* parent, int gap) {
    lv_obj_t* c = ui::box(parent);
    lv_obj_set_width(c, 0);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, gap, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

lv_obj_t* caption(lv_obj_t* parent, const char* t) {
    lv_obj_t* c = ui::label(parent, ui::upper(t).c_str(), theme::p().text_dim, FONT_SMALL);
    lv_obj_set_style_text_letter_space(c, 1, 0);
    return c;
}

lv_obj_t* text(lv_obj_t* parent, const std::string& s, lv_color_t color, const lv_font_t* font, bool wrap) {
    lv_obj_t* l = ui::label(parent, s.c_str(), color, font);
    if (wrap) {
        lv_obj_set_width(l, lv_pct(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    }
    return l;
}

void cut_at(lv_obj_t* label, int32_t max_w) {
    const lv_font_t* font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    lv_point_t size;
    lv_text_get_size(&size, lv_label_get_text(label), font, lv_obj_get_style_text_letter_space(label, LV_PART_MAIN), 0,
                     LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_size(label, std::min<int32_t>(size.x + 1, max_w), lv_font_get_line_height(font));
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
}

lv_obj_t* dot(lv_obj_t* parent, int size, uint32_t color) {
    lv_obj_t* d = ui::box(parent);
    lv_obj_set_size(d, size, size);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    return d;
}

lv_obj_t* chip(lv_obj_t* parent, const std::string& s, uint32_t color) {
    lv_obj_t* c = ui::box(parent);
    lv_obj_set_size(c, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(c, 46, 0);
    lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(c, 10, 0);
    lv_obj_set_style_pad_ver(c, 3, 0);
    ui::label(c, s.c_str(), lv_color_hex(color), FONT_SMALL);
    return c;
}

lv_obj_t* hbar(lv_obj_t* parent, uint32_t color, int height) {
    lv_obj_t* b = lv_bar_create(parent);
    lv_obj_set_size(b, lv_pct(100), height);
    lv_bar_set_range(b, 0, 1000);
    lv_obj_set_style_bg_color(b, theme::p().surface3, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_radius(b, height / 2, LV_PART_MAIN);
    lv_obj_set_style_radius(b, height / 2, LV_PART_INDICATOR);
    lv_obj_set_style_anim_duration(b, 450, 0);
    return b;
}

void set_bar(lv_obj_t* bar, double pct, uint32_t color) {
    int v = (int)(pct * 10);
    v = v < 0 ? 0 : v > 1000 ? 1000 : v;
    if (lv_bar_get_value(bar) != v) lv_bar_set_value(bar, v, LV_ANIM_ON);
    set_bg(bar, color, LV_PART_INDICATOR);
}

void set_label(lv_obj_t* label, const std::string& s) {
    if (strcmp(lv_label_get_text(label), s.c_str())) lv_label_set_text(label, s.c_str());
}

void set_bg(lv_obj_t* obj, uint32_t color, lv_part_t part) {
    lv_color_t c = lv_color_hex(color);
    if (!lv_color_eq(lv_obj_get_style_bg_color(obj, part), c)) lv_obj_set_style_bg_color(obj, c, part);
}

lv_obj_t* icon_button(lv_obj_t* parent, const char* icon, uint32_t color, std::function<void()> fn, int size) {
    auto& p = theme::p();
    lv_obj_t* b = ui::box(parent);
    lv_obj_set_size(b, size, size);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, p.surface2, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, p.surface3, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* i = ui::label(b, icon, color ? lv_color_hex(color) : p.text, FONT_ICON);
    lv_obj_center(i);
    ui::on_click(b, std::move(fn));
    return b;
}

lv_obj_t* action(lv_obj_t* parent, const char* t, uint32_t color, std::function<void()> fn, bool filled) {
    lv_obj_t* b = ui::box(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 40);
    lv_obj_set_style_pad_hor(b, 16, 0);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(b, filled ? LV_OPA_COVER : 40, 0);
    lv_obj_set_style_bg_opa(b, filled ? 200 : 80, LV_STATE_PRESSED);
    lv_obj_set_style_opa(b, 110, LV_STATE_DISABLED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t* l = ui::label(b, t, filled ? lv_color_hex(0x0B0F14) : lv_color_hex(color), FONT_LABEL);
    lv_obj_center(l);
    ui::on_click(b, std::move(fn));
    return b;
}

void enable(lv_obj_t* button, bool on) {
    if (on) lv_obj_remove_state(button, LV_STATE_DISABLED);
    else lv_obj_add_state(button, LV_STATE_DISABLED);
}

namespace {
void arc_anim(void* arc, int32_t v) { lv_arc_set_value((lv_obj_t*)arc, v); }
}

Ring ring(lv_obj_t* parent, int size, const char* title, uint32_t color) {
    auto& p = theme::p();
    Ring r;
    r.arc = lv_arc_create(parent);
    lv_obj_set_size(r.arc, size, size);
    lv_arc_set_rotation(r.arc, 135);
    lv_arc_set_bg_angles(r.arc, 0, 270);
    lv_arc_set_range(r.arc, 0, 1000);
    lv_arc_set_value(r.arc, 0);
    lv_obj_remove_style(r.arc, nullptr, LV_PART_KNOB);
    lv_obj_remove_flag(r.arc, LV_OBJ_FLAG_CLICKABLE);
    int w = size >= 150 ? 12 : 9;
    lv_obj_set_style_arc_width(r.arc, w, LV_PART_MAIN);
    lv_obj_set_style_arc_width(r.arc, w, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(r.arc, p.surface3, LV_PART_MAIN);
    lv_obj_set_style_arc_color(r.arc, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(r.arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(r.arc, true, LV_PART_INDICATOR);
    r.value = ui::label(r.arc, "--", p.text, size >= 150 ? FONT_DISPLAY : FONT_TITLE);
    lv_obj_align(r.value, LV_ALIGN_CENTER, 0, -8);
    lv_obj_t* t = caption(r.arc, title);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, size >= 150 ? 24 : 18);
    r.sub = ui::label(r.arc, "", p.text_dim, FONT_SMALL);
    lv_obj_align(r.sub, LV_ALIGN_BOTTOM_MID, 0, 0);
    return r;
}

void set_ring(Ring& r, double pct, const std::string& value, const std::string& sub, uint32_t color) {
    int to = pct < 0 ? 0 : pct > 100 ? 1000 : (int)(pct * 10);
    int from = lv_arc_get_value(r.arc);
    if (std::abs(from - to) >= 10 || ((to == 0 || to == 1000) && from != to)) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, r.arc);
        lv_anim_set_exec_cb(&a, arc_anim);
        lv_anim_set_values(&a, from, to);
        lv_anim_set_duration(&a, 450);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_start(&a);  // deleted with the arc
    }
    // Less than 1 % of change: not worth a 450 ms animation (it kept redrawing every second)
    lv_color_t c = lv_color_hex(color);
    if (!lv_color_eq(lv_obj_get_style_arc_color(r.arc, LV_PART_INDICATOR), c)) lv_obj_set_style_arc_color(r.arc, c, LV_PART_INDICATOR);
    set_label(r.value, value);
    set_label(r.sub, sub);
}

History history(lv_obj_t* parent, int chart_h, const char* title) {
    auto& p = theme::p();
    History h;
    lv_obj_t* head = row(parent, 6);
    lv_obj_add_flag(head, LV_OBJ_FLAG_EVENT_BUBBLE);
    caption(head, title);
    lv_obj_t* f = ui::box(head);
    lv_obj_set_size(f, 1, 1);
    lv_obj_set_flex_grow(f, 1);
    dot(head, 7, CYAN);
    h.cpu_now = ui::label(head, "CPU --", p.text, FONT_SMALL);
    lv_obj_set_style_margin_right(h.cpu_now, 8, 0);
    dot(head, 7, VIOLET);
    h.ram_now = ui::label(head, "RAM --", p.text, FONT_SMALL);

    lv_obj_t* box = ui::box(parent);
    lv_obj_set_size(box, lv_pct(100), chart_h);
    lv_obj_add_flag(box, LV_OBJ_FLAG_EVENT_BUBBLE);
    auto make = [&](lv_chart_type_t type) {
        lv_obj_t* c = lv_chart_create(box);
        lv_obj_set_size(c, lv_pct(100), lv_pct(100));
        lv_chart_set_type(c, type);
        lv_chart_set_point_count(c, tonyx::HISTORY);
        lv_chart_set_range(c, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
        lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(c, 0, 0);
        lv_obj_set_style_pad_all(c, 0, 0);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(c, LV_OBJ_FLAG_EVENT_BUBBLE);
        return c;
    };
    // Columns: CPU, a vertical gradient from cyan to its dim tint
    h.cpu = make(LV_CHART_TYPE_BAR);
    lv_chart_set_div_line_count(h.cpu, 5, 0);  // 0 / 25 / 50 / 75 / 100
    lv_obj_set_style_line_color(h.cpu, p.outline, LV_PART_MAIN);
    lv_obj_set_style_line_opa(h.cpu, 70, LV_PART_MAIN);
    lv_obj_set_style_pad_column(h.cpu, 1, 0);               // between columns
    lv_obj_set_style_radius(h.cpu, 1, LV_PART_ITEMS);
    lv_obj_set_style_bg_grad_dir(h.cpu, LV_GRAD_DIR_VER, LV_PART_ITEMS);
    lv_obj_set_style_bg_grad_color(h.cpu, lv_color_mix(lv_color_hex(CYAN), p.surface, 70), LV_PART_ITEMS);
    h.s_cpu = lv_chart_add_series(h.cpu, lv_color_hex(CYAN), LV_CHART_AXIS_PRIMARY_Y);
    // Line: memory, on top
    h.ram = make(LV_CHART_TYPE_LINE);
    lv_chart_set_div_line_count(h.ram, 0, 0);
    lv_obj_set_style_line_width(h.ram, 2, LV_PART_ITEMS);
    lv_obj_set_style_line_rounded(h.ram, true, LV_PART_ITEMS);
    lv_obj_set_style_size(h.ram, 0, 0, LV_PART_INDICATOR);
    h.s_ram = lv_chart_add_series(h.ram, lv_color_hex(VIOLET), LV_CHART_AXIS_PRIMARY_Y);
    return h;
}

void set_history(History& h) {
    const auto& hc = tonyx::cpu_history();
    const auto& hr = tonyx::ram_history();
    lv_chart_set_all_value(h.cpu, h.s_cpu, LV_CHART_POINT_NONE);
    lv_chart_set_all_value(h.ram, h.s_ram, LV_CHART_POINT_NONE);
    int start = tonyx::HISTORY - (int)hc.size();
    for (size_t i = 0; i < hc.size(); i++)
        lv_chart_set_value_by_id(h.cpu, h.s_cpu, start + i, std::max<int32_t>(1, (int32_t)hc[i]));  // a 1 % floor keeps idle visible
    for (size_t i = 0; i < hr.size(); i++) lv_chart_set_value_by_id(h.ram, h.s_ram, start + i, (int32_t)hr[i]);
    lv_chart_refresh(h.cpu);
    lv_chart_refresh(h.ram);
    if (!hc.empty()) set_label(h.cpu_now, fmt("CPU %.0f%%", hc.back()));
    if (!hr.empty()) set_label(h.ram_now, fmt("RAM %.0f%%", hr.back()));
}

std::string fmt(const char* f, double v) {
    char b[48];
    snprintf(b, sizeof b, f, v);
    return b;
}

std::string rate(uint32_t b) {
    if (b >= 1000000) return fmt("%.1f MB/s", b / 1e6);
    if (b >= 1000) return fmt("%.0f KB/s", b / 1e3);
    return std::to_string(b) + " B/s";
}

std::string memory(long mb) { return mb >= 1024 ? fmt("%.1f GB", mb / 1024.0) : std::to_string(mb) + " MB"; }

std::string duration(long s) {
    if (s < 0) return "--";
    if (s >= 86400) return std::to_string(s / 86400) + " d " + std::to_string(s % 86400 / 3600) + " h";
    if (s >= 3600) return std::to_string(s / 3600) + " h " + std::to_string(s % 3600 / 60) + " min";
    if (s >= 60) return std::to_string(s / 60) + " min";
    return std::to_string(s) + " s";
}

std::string ago(long s) {
    if (s < 0) return "never";
    return s < 10 ? "just now" : duration(s) + " ago";
}

std::string countdown(long until, long now) {
    if (until <= 0) return "";
    long d = until - now;
    return d <= 0 ? "resetting now" : "resets in " + duration(d);
}

std::string tokens(long n) {
    if (n >= 1000000000) return fmt("%.1fB", n / 1e9);
    if (n >= 1000000) return fmt(n >= 10000000 ? "%.0fM" : "%.1fM", n / 1e6);
    if (n >= 1000) return fmt(n >= 10000 ? "%.0fK" : "%.1fK", n / 1e3);
    return std::to_string(n);
}

// ---------- Toast ----------

namespace {
lv_obj_t* toast_obj = nullptr;
}

void toast(const std::string& s, bool ok) {
    if (toast_obj) lv_obj_delete(toast_obj);
    auto& p = theme::p();
    lv_obj_t* t = ui::box(lv_layer_top());
    toast_obj = t;
    lv_obj_set_size(t, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(t, 420, 0);
    lv_obj_set_style_bg_color(t, p.surface2, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(t, lv_color_hex(ok ? GREEN : RED), 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_radius(t, theme::RADIUS_M, 0);
    lv_obj_set_style_pad_hor(t, 16, 0);
    lv_obj_set_style_pad_ver(t, 10, 0);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(t, 8, 0);
    ui::label(t, ok ? ICON_CHECK_CIRCLE : ICON_WARNING, lv_color_hex(ok ? GREEN : RED), FONT_ICON_S);
    lv_obj_t* l = ui::label(t, s.c_str(), p.text, FONT_BODY);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_max_width(l, 360, 0);
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -40);
    ui::on_event(t, LV_EVENT_DELETE, [t](lv_event_t*) {
        if (toast_obj == t) toast_obj = nullptr;
    });
    ui::anim_fade(t, LV_OPA_TRANSP, LV_OPA_COVER, theme::ANIM_FAST);
    lv_obj_delete_delayed(t, 2600);
}

void report(const std::string& what, const std::string& status, const std::string& error) {
    if (status == "ok") return toast(what + ": done", true);
    std::string why = !error.empty() ? error
                      : status == "denied" ? "turned off in TonyX for Mac"
                      : status == "unknown" ? "not set up on the Mac"
                      : status;
    toast(what + ": " + why, false);
}

// ---------- Link banner ----------

lv_obj_t* link_banner(lv_obj_t* parent) {
    using tonyx::Link;
    Link l = tonyx::link();
    std::string title, body;
    uint32_t color = AMBER;
    const char* icon = ICON_BLUETOOTH;
    switch (l) {
    case Link::Off:
        title = "TonyX is off";
        body = "Turn it on in settings (top right) so your Mac can connect.";
        icon = ICON_BLUETOOTH_DISABLED;
        color = GRAY;
        break;
    case Link::Waiting:
        title = "Waiting for your Mac";
        body = tonyx::paired() ? "Open TonyX for Mac on " + tonyx::mac_name() + ". It connects by itself."
                                 : "Open TonyX for Mac on your Mac and choose \"TonyX\".";
        color = CYAN;
        break;
    case Link::Handshake:
        title = "Connecting";
        body = "Checking the Mac's key...";
        color = CYAN;
        break;
    case Link::Unpaired:
        title = "Mac not paired";
        body = tonyx::fw_note() + ". Click Pair in TonyX for Mac, then allow it here.";
        break;
    case Link::Ready:
        if (!tonyx::stale()) return nullptr;
        title = "Updates stopped";
        body = tonyx::has_system() ? "Last update " + ago(tonyx::last_update_age_s()) + ". Values below are old."
                                     : "Connected. Waiting for the first update...";
        break;
    }
    return ui::notice(parent, icon, title.c_str(), body.c_str(), color);
}

} // namespace tonyx_ui
