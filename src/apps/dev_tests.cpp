// Developer options: touch test, screen test and the logs viewer.
#include "apps/apps.h"
#include "config.h"
#include "core/logs.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <string>

namespace {

constexpr int MAX_DOTS = 300;  // oldest dots are reused, keeps memory flat
constexpr int TARGET = 56;

// Full-screen black layer above everything (status bar, shade, banners)
lv_obj_t* full_screen(lv_color_t color) {
    lv_obj_t* o = ui::box(lv_layer_top());
    lv_obj_set_size(o, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(o, color, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

struct TouchTest {
    lv_obj_t* root;
    lv_obj_t* coords;
    lv_obj_t* targets[5];
    lv_obj_t* dots[MAX_DOTS] = {};
    int next_dot = 0;
    int hit = 0;
};

void touch_at(TouchTest* t, lv_point_t pt) {
    lv_label_set_text_fmt(t->coords, "x %d   y %d", (int)pt.x, (int)pt.y);

    lv_obj_t*& dot = t->dots[t->next_dot];
    t->next_dot = (t->next_dot + 1) % MAX_DOTS;
    if (!dot) {
        dot = ui::box(t->root);
        lv_obj_set_size(dot, 8, 8);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, theme::p().accent, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_set_pos(dot, pt.x - 4, pt.y - 4);

    for (lv_obj_t*& target : t->targets) {
        if (!target) continue;
        lv_area_t a;
        lv_obj_get_coords(target, &a);
        if (pt.x >= a.x1 && pt.x <= a.x2 && pt.y >= a.y1 && pt.y <= a.y2) {
            lv_obj_set_style_bg_color(target, lv_color_hex(0x3E9B5F), 0);
            lv_obj_set_style_border_width(target, 0, 0);
            target = nullptr;  // counted once
            t->hit++;
        }
    }
}

void screen_step(lv_obj_t* o, int step);

} // namespace

void dev_tests::touch() {
    auto* t = new TouchTest{};
    t->root = full_screen(lv_color_black());
    ui::on_event(t->root, LV_EVENT_DELETE, [t](lv_event_t*) { delete t; });

    // Corners + center: each turns green once touched
    const lv_align_t where[] = {LV_ALIGN_TOP_LEFT, LV_ALIGN_TOP_RIGHT, LV_ALIGN_BOTTOM_LEFT,
                                LV_ALIGN_BOTTOM_RIGHT, LV_ALIGN_CENTER};
    for (int i = 0; i < 5; i++) {
        lv_obj_t* o = ui::box(t->root);
        lv_obj_set_size(o, TARGET, TARGET);
        lv_obj_align(o, where[i], 0, 0);
        lv_obj_set_style_radius(o, 12, 0);
        lv_obj_set_style_border_width(o, 2, 0);
        lv_obj_set_style_border_color(o, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(o, lv_color_hex(0x202020), 0);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
        t->targets[i] = o;
    }

    lv_obj_t* hint = ui::label(t->root, "Draw anywhere. Touch the 5 squares.", lv_color_white(), FONT_BODY);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 90);
    t->coords = ui::label(t->root, "", lv_color_hex(0xA0A0A0), FONT_SMALL);
    lv_obj_align(t->coords, LV_ALIGN_TOP_MID, 0, 116);

    lv_obj_t* done = ui::button(t->root, "Close", theme::p().accent, [t] { lv_obj_delete_async(t->root); });
    lv_obj_set_width(done, 160);
    lv_obj_align(done, LV_ALIGN_BOTTOM_MID, 0, -90);

    auto track = [t](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        touch_at(t, pt);
    };
    ui::on_event(t->root, LV_EVENT_PRESSED, track);
    ui::on_event(t->root, LV_EVENT_PRESSING, track);
}

namespace {

// Solid colors, then gradients; tap for the next one
void screen_step(lv_obj_t* o, int step) {
    struct Look { uint32_t a, b; bool grad; const char* name; };
    static const Look looks[] = {
        {0xFF0000, 0, false, "Red"},       {0x00FF00, 0, false, "Green"},
        {0x0000FF, 0, false, "Blue"},      {0xFFFFFF, 0, false, "White"},
        {0x000000, 0, false, "Black"},     {0x000000, 0xFFFFFF, true, "Gray gradient"},
        {0xFF0000, 0x0000FF, true, "Color gradient"},
    };
    constexpr int COUNT = sizeof(looks) / sizeof(looks[0]);
    if (step >= COUNT) {
        lv_obj_delete_async(o);
        return;
    }
    const Look& l = looks[step];
    lv_obj_set_style_bg_color(o, lv_color_hex(l.a), 0);
    lv_obj_set_style_bg_grad_color(o, lv_color_hex(l.b), 0);
    lv_obj_set_style_bg_grad_dir(o, l.grad ? LV_GRAD_DIR_HOR : LV_GRAD_DIR_NONE, 0);

    lv_obj_t* label = lv_obj_get_child(o, 0);
    std::string text = std::string(l.name) + "  \xE2\x80\xA2  " + std::to_string(step + 1) + "/" +
                       std::to_string(COUNT) + "  \xE2\x80\xA2  tap for next";
    lv_label_set_text(label, text.c_str());
    lv_obj_set_style_text_color(label, l.a == 0xFFFFFF || l.a == 0x00FF00 ? lv_color_black() : lv_color_white(), 0);
    ui::anim_fade(label, LV_OPA_COVER, LV_OPA_TRANSP, 400, 1500);  // gets out of the way
}

} // namespace

void dev_tests::screen() {
    lv_obj_t* o = full_screen(lv_color_black());
    lv_obj_t* label = ui::label(o, "", lv_color_white(), FONT_BODY);
    lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -24);
    auto* step = new int(0);
    ui::on_event(o, LV_EVENT_DELETE, [step](lv_event_t*) { delete step; });
    ui::on_click(o, [o, step] { screen_step(o, ++*step); });
    screen_step(o, 0);
}

void dev_tests::build_logs(lv_obj_t* c) {
    auto& p = theme::p();
    const auto& lines = logs::lines();
    lv_obj_t* card = ui::card(c);
    lv_obj_set_style_pad_all(card, 14, 0);
    lv_obj_set_style_pad_row(card, 6, 0);
    if (lines.empty()) ui::label(card, "Nothing logged yet", p.text_dim, FONT_BODY);
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {  // newest first
        lv_obj_t* l = ui::label(card, it->c_str(), p.text, FONT_SMALL);
        lv_obj_set_width(l, lv_pct(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    }
}
