#include "shell/apps.h"
#include "config.h"
#include "ui/theme.h"
#include "fonts/logo.h"

namespace {

std::function<void()> on_done;

void logo_anim(void* obj, int32_t v) {  // v: 0..256
    lv_obj_set_style_opa((lv_obj_t*)obj, (lv_opa_t)(v > 255 ? 255 : v), 0);
    lv_obj_set_style_transform_scale((lv_obj_t*)obj, 180 + (76 * v) / 256, 0);
}

void bar_anim(void* obj, int32_t v) { lv_bar_set_value((lv_obj_t*)obj, v, LV_ANIM_OFF); }

void finished(lv_timer_t*) {
    // Keep the transition one-shot even if the timer is ever reused or a
    // second callback is queued while the screen is being replaced.
    auto done = std::move(on_done);
    on_done = nullptr;
    if (done) done();
}

lv_obj_t* word(lv_obj_t* parent, const char* text, lv_color_t color) {
    lv_obj_t* l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_font(l, FONT_LOGO, 0);
    return l;
}

} // namespace

lv_obj_t* boot::create_screen(std::function<void()> done) {
    on_done = std::move(done);
    auto& p = theme::p();

    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Emblem above the "TonyOS" wordmark; both zoom in together
    lv_obj_t* logo = lv_obj_create(scr);
    lv_obj_remove_style_all(logo);
    lv_obj_set_size(logo, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(logo, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(logo, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(logo, 18, 0);
    lv_obj_align(logo, LV_ALIGN_CENTER, 0, -36);
    lv_obj_set_style_transform_pivot_x(logo, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(logo, lv_pct(50), 0);
    lv_obj_t* emblem = lv_image_create(logo);
    lv_image_set_src(emblem, &logo_160);
    lv_obj_t* name = lv_obj_create(logo);
    lv_obj_remove_style_all(name);
    lv_obj_set_size(name, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(name, LV_FLEX_FLOW_ROW);
    word(name, "Tony", lv_color_white());
    word(name, "OS", p.accent);

    lv_obj_t* ver = lv_label_create(scr);
    lv_label_set_text(ver, "v" OS_VERSION);
    lv_obj_set_style_text_color(ver, lv_color_hex(0x8A8F98), 0);
    lv_obj_set_style_text_font(ver, FONT_SMALL, 0);
    lv_obj_align_to(ver, logo, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);

    lv_obj_t* bar = lv_bar_create(scr);
    lv_obj_set_size(bar, 120, 4);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -64);
    lv_obj_set_style_radius(bar, 2, 0);
    lv_obj_set_style_radius(bar, 2, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x26282C), 0);
    lv_obj_set_style_bg_color(bar, p.accent, LV_PART_INDICATOR);
    lv_bar_set_range(bar, 0, 100);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, logo);
    lv_anim_set_exec_cb(&a, logo_anim);
    lv_anim_set_values(&a, 0, 256);
    lv_anim_set_duration(&a, 700);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    logo_anim(logo, 0);
    lv_anim_start(&a);

    lv_anim_init(&a);
    lv_anim_set_var(&a, bar);
    lv_anim_set_exec_cb(&a, bar_anim);
    lv_anim_set_values(&a, 0, 100);
    lv_anim_set_duration(&a, 1400);
    lv_anim_set_delay(&a, 400);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);

    lv_timer_t* t = lv_timer_create(finished, 2100, nullptr);
    lv_timer_set_repeat_count(t, 1);
    return scr;
}
