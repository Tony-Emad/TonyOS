// Photos: a photo frame for the pictures in TonyOS/photos on the SD card
// (added from the web panel). Full screen, next picture every few seconds,
// swipe left / right, tap for the controls. Keeps the screen on while open.
#include "apps/apps.h"
#include "config.h"
#include "core/media.h"
#include "shell/os.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "hal/hal.h"

#include <memory>
#include <string>
#include <vector>

namespace {

constexpr uint32_t SLIDE_MS = 8000;

struct Frame {
    std::vector<std::string> names;
    int index = 0;
    media::Image image;
    lv_obj_t* view = nullptr;
    lv_obj_t* controls = nullptr;
    lv_obj_t* caption = nullptr;
    lv_timer_t* timer = nullptr;
    bool playing = true;
};

void show(Frame* f, int index) {
    if (f->names.empty()) return;
    int n = (int)f->names.size();
    f->index = (index % n + n) % n;
    if (!media::load_photo(f->names[f->index], f->image)) return;
    lv_image_set_src(f->view, &f->image.dsc);
    lv_obj_invalidate(f->view);
    lv_label_set_text_fmt(f->caption, "%d / %d", f->index + 1, n);
    if (f->timer) lv_timer_reset(f->timer);
}

lv_obj_t* control(lv_obj_t* parent, const char* icon, std::function<void()> fn) {
    lv_obj_t* b = ui::icon_tile(parent, icon, 56, lv_color_black(), lv_color_white(), FONT_ICON);
    lv_obj_set_style_bg_opa(b, LV_OPA_50, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    ui::on_click(b, std::move(fn));
    return b;
}

} // namespace

void photos_app::build(lv_obj_t* c) {
    auto& p = theme::p();
    auto names = media::photos();
    if (names.empty()) {
        ui::coming_soon(c, ICON_PHOTO_LIBRARY, hal::sd_present() ? "No photos yet" : "Insert an SD card",
                        "Add pictures from the web panel (Wallpaper & photos). They're saved in TonyOS/photos.");
        (void)p;
        return;
    }

    // Covers the page header: a frame is just the picture
    lv_obj_t* scr = lv_obj_get_screen(c);
    auto* f = new Frame();
    f->names = std::move(names);
    f->view = lv_image_create(scr);
    lv_obj_set_pos(f->view, 0, 0);
    lv_obj_set_size(f->view, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(f->view, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(f->view, LV_OPA_COVER, 0);
    lv_obj_add_flag(f->view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(f->view, LV_OBJ_FLAG_GESTURE_BUBBLE);  // left / right swipes change the picture

    f->controls = ui::box(f->view);
    lv_obj_set_size(f->controls, SCREEN_W, SCREEN_H);
    lv_obj_add_flag(f->controls, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t* back = control(f->controls, ICON_ARROW_BACK, [] { os::back(); });
    lv_obj_set_pos(back, 16, ui::STATUS_H + 8);
    lv_obj_t* bar = ui::box(f->controls);
    lv_obj_set_size(bar, SCREEN_W, 72);
    lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, -28);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    control(bar, ICON_ARROW_BACK, [f] { show(f, f->index - 1); });
    lv_obj_t* play = control(bar, ICON_PAUSE, nullptr);
    ui::on_click(play, [f, play] {
        f->playing = !f->playing;
        lv_label_set_text(lv_obj_get_child(play, 0), f->playing ? ICON_PAUSE : ICON_PLAY_ARROW);
        if (f->playing) lv_timer_resume(f->timer);
        else lv_timer_pause(f->timer);
    });
    control(bar, ICON_DELETE, [f] {
        ui::confirm("Delete this photo?", "It's removed from the SD card.", [f] {
            if (!media::remove_photo(f->names[f->index])) return;
            f->names.erase(f->names.begin() + f->index);
            if (f->names.empty()) return os::back();
            show(f, f->index);
        });
    });
    lv_obj_t* next = control(bar, ICON_CHEVRON_RIGHT, [f] { show(f, f->index + 1); });
    (void)next;
    f->caption = ui::label(f->controls, "", lv_color_white(), FONT_BODY);
    lv_obj_align(f->caption, LV_ALIGN_TOP_MID, 0, ui::STATUS_H + 22);

    ui::on_event(f->view, LV_EVENT_SHORT_CLICKED, [f](lv_event_t*) {
        if (lv_obj_has_flag(f->controls, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(f->controls, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(f->controls, LV_OBJ_FLAG_HIDDEN);
    });
    ui::on_event(f->view, LV_EVENT_GESTURE, [f](lv_event_t*) {
        lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_active());
        if (d == LV_DIR_LEFT) show(f, f->index + 1);
        else if (d == LV_DIR_RIGHT) show(f, f->index - 1);
    });

    // Next picture on a timer; also keeps the screen from going to sleep
    f->timer = lv_timer_create([](lv_timer_t* t) {
        auto* f = (Frame*)lv_timer_get_user_data(t);
        show(f, f->index + 1);
    }, SLIDE_MS, f);
    lv_timer_t* awake = lv_timer_create([](lv_timer_t*) { lv_display_trigger_activity(nullptr); }, 5000, nullptr);
    ui::on_event(f->view, LV_EVENT_DELETE, [f, awake](lv_event_t*) {
        lv_timer_delete(f->timer);
        lv_timer_delete(awake);
        lv_image_cache_drop(&f->image.dsc);
        delete f;
    });
    show(f, 0);
}
