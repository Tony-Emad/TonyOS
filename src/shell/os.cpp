#include "shell/os.h"
#include "shell/pinpad.h"
#include "shell/remote.h"
#include "shell/screens.h"
#include "shell/apps.h"
#include "config.h"
#include "shell/backgesture.h"
#include "shell/compose.h"
#include "core/devbattery.h"
#include "core/audio.h"
#include "core/powersave.h"
#include "core/bluetooth.h"
#include "core/tonyx.h"
#include "core/clocksvc.h"
#include "core/events.h"
#include "shell/homebar.h"
#include "core/logs.h"
#include "core/media.h"
#include "core/network.h"
#include "core/notify.h"
#include "shell/perf.h"
#include "shell/tour.h"
#include "core/settings.h"
#include "shell/shade.h"
#include "shell/statusbar.h"
#include "ui/theme.h"
#include "core/timeutil.h"
#include "core/update.h"
#include "shell/web.h"
#include "ui/ui.h"
#include "hal/hal.h"

#if defined(TONYOS_PERF_AT_BOOT) && defined(ESP_PLATFORM)
#include "esp_heap_caps.h"  // the memory-low test fills PSRAM
#endif

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

enum class Mode { Boot, Lock, Home, Page };

struct Page {
    std::string title;
    os::Builder build;
    std::shared_ptr<lv_draw_buf_t> pic;  // its picture when it was left (instant "back")
    uint32_t pic_at = 0;
    int scroll_y = 0;  // where it was scrolled when left: built again there (back, refresh)
};

Mode mode = Mode::Boot;
std::vector<Page> stack;
// Screen power: dims a few seconds before the timeout, then the backlight goes off
enum class Power { Awake, Dim, Asleep };
Power power = Power::Awake;
lv_timer_t* sleep_timer = nullptr;
lv_obj_t* wake_cover = nullptr;  // swallows the touch that wakes the screen
uint32_t slept_at = 0;            // the touch that put it to sleep must not wake it
constexpr uint32_t DIM_MS = 10000;
// Slides move pre-rendered pictures (cheap per frame), so they can take a
// little longer and ease out softly instead of snapping
constexpr uint32_t SCREEN_TRANSITION_MS = 260;
constexpr int PARALLAX = 30;   // % of the width the page underneath travels
constexpr int RISE = 36;       // px the home screen rises while the lock screen slides up

// PIN lock: set when the lock screen shows, cleared by the right PIN
bool secured = false;
int wrong_tries = 0;
uint32_t locked_out_until = 0;  // lv_tick_get() ms
constexpr int MAX_TRIES = 5;
constexpr uint32_t LOCKOUT_MS = 30000;

// Page slides move two pictures instead of two live screens: each frame is a
// plain copy of two RGB565 images (redrawing both widget trees every frame was
// the stuttery Settings). What makes a slide feel slow is the wait before it
// moves, so the pictures are made as cheaply as possible:
//  - the screen being left: a copy of the frame buffer (~10 ms), not rendered
//    again (45-70 ms on the board);
//  - going back: the picture saved when that page was left, no rendering at
//    all; the real screen is built once the motion is over (the last picture
//    stays on screen meanwhile, so nobody sees the wait);
//  - opening a page again soon after leaving it: the same, from the picture
//    taken as it was left (reopen_pics).
// On the board the frames themselves are drawn by hal::compose (DMA straight
// into the frame buffer, ~2x faster than LVGL drawing the two images), with
// LVGL not drawing meanwhile; the stage below is what LVGL shows otherwise.
struct Slide {
    lv_obj_t* stage = nullptr;  // the screen shown while sliding
    lv_obj_t* target = nullptr; // the real new screen, loaded at the end
    std::function<lv_obj_t*()> make_target;  // or: built at the end (going back)
    lv_obj_t* old_img = nullptr;
    lv_obj_t* new_img = nullptr;
    lv_draw_buf_t* old_pic = nullptr;
    lv_draw_buf_t* new_pic = nullptr;
    std::shared_ptr<lv_draw_buf_t> new_pic_kept;  // a saved picture (not freed here)
    lv_obj_t* keep_old = nullptr; // interactive: the old screen, kept until the drag ends
    bool left = true;      // new screen comes in from the right (open), else from the left (back)
    bool vertical = false;
    int32_t at = 0;        // progress 0..SCREEN_W
    int save_old_to = -2;  // stack index whose picture the old one becomes, -1 = home, -2 = none
    std::function<void()> on_commit;  // what finishing does (interactive drags, built-at-end targets)
    std::string reopen_as;  // committed: the old picture is kept for opening this page again
    compose::Session drawing;  // frames drawn by hal::compose, without LVGL
};
Slide* slide = nullptr;

void free_pic(lv_draw_buf_t* b) {
    if (!b) return;
    lv_image_cache_drop(b);
    lv_draw_buf_destroy(b);
}

std::shared_ptr<lv_draw_buf_t> keep_pic(lv_draw_buf_t* b) {
    return std::shared_ptr<lv_draw_buf_t>(b, [](lv_draw_buf_t* x) { free_pic(x); });
}

// Saved pictures of the screens below the current one, for instant "back"
std::shared_ptr<lv_draw_buf_t> home_pic;
std::string home_pic_clock;  // the time it shows: stale after a minute changes
constexpr uint32_t PIC_MAX_AGE = 60000;

// Pictures of pages as they were left (scrolled to the top), by title: opening
// one again slides that picture in at once and builds the page at the end
struct Reopen {
    std::string title;
    std::shared_ptr<lv_draw_buf_t> pic;
    uint32_t at = 0;
    std::string clock;  // pages may show the time
};
std::vector<Reopen> reopen_pics;  // newest last
constexpr size_t REOPEN_MAX = 1;  // 450 KB of PSRAM each (with the others: PSRAM ran out)

void drop_saved_pictures();  // below (needs the page stack)
bool free_a_picture();

// Full-screen pictures need one free 450 KB block of PSRAM each. When there is
// none, kept pictures go first (the slide fell back to LVGL's 8 FPS one).
// Checked first: a failed try fragments nothing but logs an LVGL warning each time.
constexpr uint32_t PICTURE_BYTES = SCREEN_W * SCREEN_H * 2 + 64;
bool room_for_picture() {
    uint32_t largest = hal::mem_info().psram_largest;
    return largest == 0 || largest >= PICTURE_BYTES;  // 0: unknown (simulator)
}

lv_draw_buf_t* new_picture() {
    while (!room_for_picture() && free_a_picture()) {}
    while (true) {
        lv_draw_buf_t* b = lv_draw_buf_create(SCREEN_W, SCREEN_H, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
        if (b || !free_a_picture()) return b;
    }
}

lv_draw_buf_t* picture_of(lv_obj_t* scr) {
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t0 = hal::micros();
#endif
    lv_obj_update_layout(scr);
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t1 = hal::micros();
#endif
    while (!room_for_picture() && free_a_picture()) {}
    lv_draw_buf_t* b = lv_snapshot_take(scr, LV_COLOR_FORMAT_RGB565);
    while (!b && free_a_picture()) b = lv_snapshot_take(scr, LV_COLOR_FORMAT_RGB565);
#ifdef TONYOS_PERF_AT_BOOT
    logs::add("perf", "picture: layout %u us, render %u us", (unsigned)(t1 - t0), (unsigned)(hal::micros() - t1));
#endif
    return b;
}

// What the active screen shows now, from the frame buffer. The status bar
// (drawn over every screen) is in it too: its rows are put back from the
// screen's own background, else a second status bar would slide along.
// Screens with a full-screen background picture keep it as user data
// (ui::wallpaper); others have a plain color.
lv_draw_buf_t* picture_now(lv_obj_t* scr) {
    if (scr != lv_screen_active() || shade::on_screen() || pinpad::is_open()) return picture_of(scr);
    // Draw what changed since the last frame first (usually only the row or
    // icon that was just released): a copy taken before showed it still
    // pressed, and that picture came back on "back"
    lv_refr_now(nullptr);
    lv_draw_buf_t* b = new_picture();
    if (!b) return picture_of(scr);
    if (b->header.stride != SCREEN_W * 2 || !hal::screen_copy(b->data)) {
        free_pic(b);
        return picture_of(scr);
    }
    if (compose::cover_of(scr)) {  // its own full-screen view hides the status bar: nothing to put back
        lv_image_cache_drop(b);
        return b;
    }
    auto* bg = (const lv_image_dsc_t*)lv_obj_get_user_data(scr);
    bool bg_ok = bg && bg->data && bg->header.cf == LV_COLOR_FORMAT_RGB565 && bg->header.w == SCREEN_W &&
                 bg->header.h >= ui::STATUS_H && bg->header.stride == SCREEN_W * 2;
    uint16_t fill = lv_color_to_u16(lv_obj_get_style_bg_color(scr, 0));
    for (int y = 0; y < ui::STATUS_H; y++) {
        auto* row = (uint16_t*)(b->data + y * SCREEN_W * 2);
        if (bg_ok) memcpy(row, bg->data + y * SCREEN_W * 2, SCREEN_W * 2);
        else for (int x = 0; x < SCREEN_W; x++) row[x] = fill;
    }
    lv_image_cache_drop(b);
    return b;
}

// x: 0..SCREEN_W. The page on top moves the full way; the one under it only
// PARALLAX % (depth).
#ifdef TONYOS_PERF_AT_BOOT
uint32_t perf_steps[64], perf_frames[64];
int perf_nsteps = 0, perf_nframes = 0;
uint32_t perf_compose_us = 0, perf_composed = 0;
void perf_frame_cb(lv_event_t*) { if (perf_nframes < 64) perf_frames[perf_nframes++] = lv_tick_get(); }
#endif

void start_composing(Slide* s) {
    lv_draw_buf_t* n = s->new_pic_kept ? s->new_pic_kept.get() : s->new_pic;
    if (compose::usable(s->old_pic) && compose::usable(n)) compose::begin(s->drawing);
}

// One frame of the slide straight into the frame buffer (same layout as slide_step)
void compose_frame(Slide* s) {
    const uint8_t* o = s->old_pic->data;
    const uint8_t* n = (s->new_pic_kept ? s->new_pic_kept.get() : s->new_pic)->data;
    int x = s->at;
    hal::Span sp[2];
    if (s->left) {
        sp[0] = {o, x * PARALLAX / 100, 0, 0, 0, SCREEN_W - x, SCREEN_H};
        sp[1] = {n, 0, 0, SCREEN_W - x, 0, x, SCREEN_H};
    } else {
        sp[0] = {n, (SCREEN_W - x) * PARALLAX / 100, 0, 0, 0, x, SCREEN_H};
        sp[1] = {o, 0, 0, x, 0, SCREEN_W - x, SCREEN_H};
    }
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t0 = hal::micros();
#endif
    compose::frame(s->drawing, sp, 2);
    if (!s->drawing.on) return;  // failed: LVGL draws the stage from now on
#ifdef TONYOS_PERF_AT_BOOT
    perf_compose_us += hal::micros() - t0;
    perf_composed++;
#endif
}

void slide_step(int32_t x) {
#ifdef TONYOS_PERF_AT_BOOT
    if (perf_nsteps < 64) perf_steps[perf_nsteps++] = lv_tick_get();
#endif
    slide->at = x;
    // The page underneath is cropped to the part that shows (fewer pixels to copy)
    if (slide->left) {  // open: the new page comes in from the right over the old one
        int32_t ox = -x * PARALLAX / 100;
        lv_obj_set_pos(slide->old_img, ox, 0);
        lv_obj_set_width(slide->old_img, LV_MAX(1, SCREEN_W - x - ox));
        lv_obj_set_x(slide->new_img, SCREEN_W - x);
    } else {            // back: the old page leaves to the right, uncovering the new one
        int32_t nx = -(SCREEN_W - x) * PARALLAX / 100;
        lv_obj_set_x(slide->old_img, x);
        lv_obj_set_pos(slide->new_img, nx, 0);
        lv_obj_set_width(slide->new_img, LV_MAX(1, x - nx));
    }
    if (slide->drawing.on) compose_frame(slide);
}

void perf_slide_report() {
#ifdef TONYOS_PERF_AT_BOOT
    lv_display_remove_event_cb_with_user_data(lv_display_get_default(), perf_frame_cb, nullptr);
    std::string f = "slide frames(ms):";
    for (int i = 1; i < perf_nframes; i++) f += " " + std::to_string(perf_frames[i] - perf_frames[i - 1]);
    if (perf_composed) f += " (composed, avg " + std::to_string(perf_compose_us / perf_composed) + " us)";
    logs::add("perf", "%s", f.c_str());
    perf_nsteps = perf_nframes = 0;
    perf_compose_us = perf_composed = 0;
#endif
}

void keep_reopen_picture(Slide* s) {
    if (s->reopen_as.empty() || !s->old_pic) return;
    auto pic = keep_pic(s->old_pic);
    s->old_pic = nullptr;
    reopen_pics.erase(std::remove_if(reopen_pics.begin(), reopen_pics.end(),
                                     [&](const Reopen& r) { return r.title == s->reopen_as; }),
                      reopen_pics.end());
    reopen_pics.push_back({s->reopen_as, pic, lv_tick_get(), timeutil::clock()});
    if (reopen_pics.size() > REOPEN_MAX) reopen_pics.erase(reopen_pics.begin());
}

void save_old_picture(Slide* s) {
    if (s->save_old_to == -2 || !s->old_pic) return;
    auto pic = keep_pic(s->old_pic);
    s->old_pic = nullptr;
    if (s->save_old_to == -1) {
        home_pic = pic;
        home_pic_clock = timeutil::clock();
    } else if (s->save_old_to < (int)stack.size()) {
        stack[s->save_old_to].pic = pic;
        stack[s->save_old_to].pic_at = lv_tick_get();
    }
}

void slide_finish() {
    if (!slide) return;
    perf_slide_report();
    Slide* s = slide;
    slide = nullptr;
    lv_anim_delete(s, nullptr);
    compose::end(s->drawing);
    bool commit = !s->keep_old || s->at >= SCREEN_W / 2;
    if (commit) {
        if (s->on_commit) s->on_commit();
        lv_obj_t* scr = s->target ? s->target : s->make_target ? s->make_target() : nullptr;
        if (scr) lv_screen_load(scr);
        if (s->keep_old) lv_obj_delete_async(s->keep_old);
        save_old_picture(s);
        keep_reopen_picture(s);
    } else {  // a drag let go early: the old screen stays, the prepared one goes
        lv_screen_load(s->keep_old);
        if (s->target) lv_obj_delete_async(s->target);
    }
    lv_obj_delete(s->stage);  // its images go first, then the pictures they showed
    free_pic(s->old_pic);
    free_pic(s->new_pic);
    delete s;
    os::back_gesture_refresh();
}

void slide_animate(int32_t to);

// Shows the stage with the two pictures (both owned by the slide unless
// `kept` holds the new one). The caller animates or drags it.
void stage_start(lv_draw_buf_t* old_pic, lv_draw_buf_t* new_pic, std::shared_ptr<lv_draw_buf_t> kept, bool left) {
    slide = new Slide;
    slide->left = left;
    slide->old_pic = old_pic;
    slide->new_pic = kept ? nullptr : new_pic;
    slide->new_pic_kept = kept;
    slide->stage = lv_obj_create(nullptr);
    lv_obj_remove_style_all(slide->stage);
    lv_obj_remove_flag(slide->stage, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(slide->stage, LV_OBJ_FLAG_CLICKABLE);
    slide->old_img = lv_image_create(slide->stage);
    lv_image_set_src(slide->old_img, old_pic);
    slide->new_img = lv_image_create(slide->stage);
    lv_image_set_src(slide->new_img, kept ? kept.get() : new_pic);
    if (!left) lv_obj_move_foreground(slide->old_img);  // going back: the old page is on top
    // No shadow strip on the moving edge: on the 16-bit panel its gradient
    // showed as a banded "column" running across with the page
#ifdef TONYOS_PERF_AT_BOOT
    perf_nsteps = perf_nframes = 0;
    lv_display_add_event_cb(lv_display_get_default(), perf_frame_cb, LV_EVENT_RENDER_READY, nullptr);
#endif
    slide_step(0);
    // The panel already shows the first frame (the old screen): nothing to draw yet
    start_composing(slide);
    lv_screen_load(slide->stage);
}

// Slide from the active screen to `scr` (already built). interactive: a finger
// drives it (os::drag_move / drag_end) and the old screen is kept for a cancel.
bool slide_start(lv_obj_t* scr, lv_obj_t* old, bool left, bool interactive = false) {
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t0 = lv_tick_get();
#endif
    lv_draw_buf_t* old_pic = picture_now(old);
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t1 = lv_tick_get();
#endif
    lv_draw_buf_t* new_pic = old_pic ? picture_of(scr) : nullptr;
#ifdef TONYOS_PERF_AT_BOOT
    logs::add("perf", "slide pictures: old %u ms, new %u ms", (unsigned)(t1 - t0), (unsigned)(lv_tick_get() - t1));
#endif
    if (!new_pic) {  // out of memory: let LVGL slide the screens
        free_pic(old_pic);
        return false;
    }
    stage_start(old_pic, new_pic, nullptr, left);
    slide->target = scr;
    if (interactive) {
        slide->keep_old = old;
        return true;
    }
    lv_obj_delete_async(old);  // we may be inside an event of a widget on it
    slide_animate(SCREEN_W);
    return true;
}

// To a screen whose picture was saved: slides at once, builds the real screen
// at the end. left: it comes in from the right (opening), else going back.
// False when there is no usable picture.
bool slide_saved(std::shared_ptr<lv_draw_buf_t> pic, std::function<lv_obj_t*()> make,
                 std::function<void()> commit, bool interactive, bool left = false) {
    if (!pic) return false;
    lv_obj_t* old = lv_screen_active();
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t0 = lv_tick_get();
#endif
    lv_draw_buf_t* old_pic = picture_now(old);
#ifdef TONYOS_PERF_AT_BOOT
    logs::add("perf", "slide from saved picture: old %u ms", (unsigned)(lv_tick_get() - t0));
#endif
    if (!old_pic) return false;
    stage_start(old_pic, nullptr, pic, left);
    slide->make_target = std::move(make);
    slide->on_commit = std::move(commit);
    if (interactive) {
        slide->keep_old = old;
        return true;
    }
    lv_obj_delete_async(old);
    slide_animate(SCREEN_W);
    return true;
}

// Animates the current slide from where it is to `to` (0 or SCREEN_W), then finishes
void slide_animate(int32_t to) {
    if (!slide) return;
    int32_t from = slide->at;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, slide);
    lv_anim_set_custom_exec_cb(&a, [](lv_anim_t* a, int32_t v) {
        if (a->var == slide) slide_step(v);
    });
    lv_anim_set_values(&a, from, to);
    // The rest of the way: shorter when a drag already covered most of it
    lv_anim_set_duration(&a, LV_MAX(120, SCREEN_TRANSITION_MS * LV_ABS(to - from) / SCREEN_W));
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);  // fast start, gentle stop, like a phone
    // Finish outside the animation; only this slide (a newer one may have started)
    lv_anim_set_completed_cb(&a, [](lv_anim_t* a) {
        lv_async_call([](void* s) { if (s == slide) slide_finish(); }, a->var);
    });
    lv_anim_start(&a);
}

// save_old_to: where the picture of the screen being left is kept for "back"
void load(lv_obj_t* scr, lv_screen_load_anim_t anim, int save_old_to = -2) {
    // Under the PIN pad nobody sees a transition: the pad's own slide is it
    if (pinpad::is_open()) anim = LV_SCR_LOAD_ANIM_NONE;
    slide_finish();  // a new screen while sliding: jump to the end of the slide first
    bool move = anim == LV_SCR_LOAD_ANIM_MOVE_LEFT || anim == LV_SCR_LOAD_ANIM_MOVE_RIGHT;
    // The new screen opened a full-screen view over everything (TonyX):
    // nobody sees a slide under it, and LVGL drew that view again for every
    // frame of it (~70 ms each on the board, on top of two pictures)
    lv_obj_t* current = lv_screen_active();
    if (move && compose::cover_of(scr)) move = false;
    if (move && current && current != scr && slide_start(scr, current, anim == LV_SCR_LOAD_ANIM_MOVE_LEFT)) {
        slide->save_old_to = save_old_to;
        os::back_gesture_refresh();
        return;
    }
    // Delete later: we may be inside an event of a widget on the old screen
    lv_obj_t* old = lv_screen_active();
    lv_screen_load(scr);
    if (old && old != scr) lv_obj_delete_async(old);
    os::back_gesture_refresh();
}

void page_chrome() {
    statusbar::set_on_wallpaper(false);  // pages have a plain background
    statusbar::set_clock_visible(true);  // no big clock on pages: show the time up here
}

void home_chrome() {
    statusbar::set_visible(true);
    statusbar::set_clock_visible(false);  // home has its own big clock
    statusbar::set_on_wallpaper(true);
}

// Page screens alive now and their scrolling content, to read the scroll
// position of the page being left
std::vector<std::pair<lv_obj_t*, lv_obj_t*>> page_contents;

lv_obj_t* content_of(lv_obj_t* scr) {
    for (const auto& [s, c] : page_contents)
        if (s == scr) return c;
    return nullptr;
}

// The shown page's scroll position into its stack entry
void remember_scroll() {
    if (mode != Mode::Page || stack.empty()) return;
    if (lv_obj_t* c = content_of(lv_screen_active())) stack.back().scroll_y = lv_obj_get_scroll_y(c);
}

lv_obj_t* make_page(const Page& page) {
    auto& p = theme::p();
    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, p.bg, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui::on_event(scr, LV_EVENT_GESTURE, [](lv_event_t*) {
        if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_RIGHT) os::back();
    });

    lv_obj_t* header = lv_obj_create(scr);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, SCREEN_W, ui::HEADER_H);
    lv_obj_set_pos(header, 0, ui::STATUS_H);

    // TonyOS module bar: a compact back control and clean title. The identity
    // comes from the palette and surfaces, not decorative accent lines.
    lv_obj_t* back = lv_button_create(header);
    lv_obj_remove_style_all(back);
    lv_obj_set_size(back, 48, 48);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(back, p.surface3, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(back, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_t* arrow = ui::label(back, ICON_ARROW_BACK, p.text, FONT_ICON);
    lv_obj_center(arrow);
    ui::on_click(back, [] { os::back(); });

    lv_obj_t* title = ui::label(header, page.title.c_str(), p.text, FONT_HEADLINE);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 64, 0);

    lv_obj_t* content = lv_obj_create(scr);
    lv_obj_remove_style_all(content);
    int top = ui::STATUS_H + ui::HEADER_H;
    lv_obj_set_pos(content, 0, top);
    lv_obj_set_size(content, SCREEN_W, SCREEN_H - top);
    lv_obj_set_style_pad_hor(content, 16, 0);
    lv_obj_set_style_pad_bottom(content, 32, 0);  // clear of the home bar
    lv_obj_set_style_pad_row(content, 6, 0);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(content, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_ACTIVE);

#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t0 = lv_tick_get();
#endif
    page.build(content);
#ifdef TONYOS_PERF_AT_BOOT
    logs::add("perf", "build %s: %u ms", page.title.c_str(), (unsigned)(lv_tick_get() - t0));
#endif
    compose::fast_scroll(content);
    page_contents.push_back({scr, content});
    lv_obj_add_event_cb(scr, [](lv_event_t* e) {
        lv_obj_t* gone = (lv_obj_t*)lv_event_get_current_target(e);
        page_contents.erase(std::remove_if(page_contents.begin(), page_contents.end(),
                                           [gone](const auto& pc) { return pc.first == gone; }),
                            page_contents.end());
    }, LV_EVENT_DELETE, nullptr);
    // Back where it was left (scroll_to_y stops at the end if the page got shorter)
    if (page.scroll_y > 0) {
        lv_obj_update_layout(content);
        lv_obj_scroll_to_y(content, page.scroll_y, LV_ANIM_OFF);
    }
    return scr;
}

void build_page(const Page& page, lv_screen_load_anim_t anim, int save_old_to = -2) {
    page_chrome();
    load(make_page(page), anim, save_old_to);
}

// Saved pictures, if still true to their screens
std::shared_ptr<lv_draw_buf_t> saved_home_pic() {
    return home_pic && home_pic_clock == timeutil::clock() ? home_pic : nullptr;
}

std::shared_ptr<lv_draw_buf_t> saved_page_pic(size_t i) {
    if (i >= stack.size() || !stack[i].pic || lv_tick_elaps(stack[i].pic_at) > PIC_MAX_AGE) return nullptr;
    return stack[i].pic;
}

std::shared_ptr<lv_draw_buf_t> saved_reopen_pic(const std::string& title) {
    for (auto& r : reopen_pics)
        if (r.title == title && lv_tick_elaps(r.at) <= PIC_MAX_AGE && r.clock == timeutil::clock()) return r.pic;
    return nullptr;
}

// Scrolled anywhere: a page built again starts at the top, so its picture would jump
bool scrolled(lv_obj_t* obj) {
    if (lv_obj_get_scroll_x(obj) || lv_obj_get_scroll_y(obj)) return true;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++)
        if (scrolled(lv_obj_get_child(obj, i))) return true;
    return false;
}

// The root page being left for home, if its picture can open it again
std::string reopen_title() {
    if (mode != Mode::Page || stack.size() != 1 || scrolled(lv_screen_active())) return "";
    return stack[0].title;
}

// Frees one kept picture, the least useful first; false when none is left
bool free_a_picture() {
    if (!reopen_pics.empty()) {
        reopen_pics.erase(reopen_pics.begin());
        return true;
    }
    for (auto& page : stack)
        if (page.pic) {
            page.pic.reset();
            return true;
        }
    if (home_pic) {
        home_pic.reset();
        return true;
    }
    if (shade::has_snapshot()) {
        shade::release_snapshot();
        return true;
    }
    return false;
}

void drop_saved_pictures() {
    home_pic.reset();
    for (auto& page : stack) page.pic.reset();
    reopen_pics.clear();
}

// The PIN screen of the unlock flow (lock -> PIN -> home, sliding right to left)
lv_obj_t* make_unlock_pad(std::function<void()> then);

void remove_wake_cover() {
    if (!wake_cover) return;
    lv_obj_delete_async(wake_cover);  // may be inside its own press event
    wake_cover = nullptr;
}

// Full-screen catcher over everything: the tap that turns the screen on must
// not also press whatever is under the finger on the lock screen
void add_wake_cover() {
    if (wake_cover) return lv_obj_move_foreground(wake_cover);  // stay above new banners
    wake_cover = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(wake_cover);
    lv_obj_set_size(wake_cover, SCREEN_W, SCREEN_H);
    lv_obj_add_flag(wake_cover, LV_OBJ_FLAG_CLICKABLE);
    ui::on_event(wake_cover, LV_EVENT_PRESSED, [](lv_event_t*) { os::wake(); });
}

// Backlight level for the active power source. Battery brightness defaults to
// 70%, but is stored separately when the user changes it.
int screen_brightness() { return powersave::display_brightness(); }

// Tells the board what to save. While the screen is off LVGL doesn't draw at
// all (its refresh timer is paused; changes are drawn on wake), so the CPU
// can run slow and the panel scan can slow down.
void apply_power() {
    static bool drawing_paused = false;
    hal::PowerState s;
    s.screen_off = power == Power::Asleep;
    devbattery::set_heavy_load(!s.screen_off);
    s.battery = powersave::on_battery();
    s.saver = powersave::active();
    lv_display_t* disp = lv_display_get_default();
    lv_timer_t* refr = disp ? lv_display_get_refr_timer(disp) : nullptr;
    if (s.screen_off && !drawing_paused) {
        drawing_paused = true;
        if (refr) lv_timer_pause(refr);
    }
    hal::set_power(s);  // waking: full speed again before the redraw
    if (!s.screen_off && drawing_paused) {
        drawing_paused = false;
        if (refr) lv_timer_resume(refr);
        lv_obj_invalidate(lv_screen_active());  // one fresh frame: the backlight waits for it
    }
}

// Backlight off, lock screen, wake cover
void go_to_sleep() {
    power = Power::Asleep;
    slept_at = lv_tick_get();
    hal::set_brightness(0);
    shade::close(false);
    if (mode != Mode::Lock) os::show_lock(LV_SCR_LOAD_ANIM_NONE);
    add_wake_cover();
    apply_power();
}

// "Turn off when unplugged" (Settings > Display > Battery): the cable going
// away starts a 10 s countdown, then the device powers off and wakes again
// when the charger starts charging. Only an unplug seen in this run counts:
// a full cell on the cable reads "not charging" after a restart (TP4056 CHRG
// lets go when full), and powering off then would leave it off on the cable.
lv_timer_t* unplug_timer = nullptr;

void cancel_unplug_off() {
    if (!unplug_timer) return;
    lv_timer_delete(unplug_timer);
    unplug_timer = nullptr;
    logs::add("power", "unplug power-off cancelled");
}

void cable_check() {
    static int last_chg = -1;
    int chg = devbattery::present() ? devbattery::charging() : -1;
    int was = last_chg;
    last_chg = chg;
    if (chg == 1 || !settings::get_int(settings::key::cable_only, 0)) return cancel_unplug_off();
    if (chg != 0 || was != 1 || unplug_timer) return;  // not an unplug just now
    logs::add("power", "cable unplugged: turning off in 10 s");
    notify::post("System", ICON_POWER_SETTINGS_NEW, 0xE0A43A, "Cable unplugged",
                 "Turning off in 10 s. Plug it back in to stay on.");
    unplug_timer = lv_timer_create([](lv_timer_t*) {
        unplug_timer = nullptr;
        if (devbattery::charging() == 1) return;
        logs::add("power", "powered off: cable unplugged");
        hal::power_off(true);
    }, 10000, nullptr);
    lv_timer_set_repeat_count(unplug_timer, 1);
}

// Every 2 s: charger plugged in / out, Battery saver on / off (new brightness right away).
// USB and battery keep separate brightness levels, so a power source change
// alone also needs the backlight and the open sliders updated.
void power_check() {
    static int last_source = -1;
    bool saver_changed = powersave::update();
    int source = powersave::on_battery() ? 1 : 0;
    bool source_changed = last_source != -1 && source != last_source;
    last_source = source;
    cable_check();
    if (saver_changed) events::emit(events::Event::StatusIcons);  // battery icon color
    if (saver_changed || source_changed) {
        if (power == Power::Awake) hal::set_brightness(screen_brightness());
        else if (power == Power::Dim) hal::set_brightness((uint8_t)std::max(1, screen_brightness() / 3));
    }
    if (source_changed) {
        // Sliders show (and save to) the current source's level
        if (shade::is_open()) shade::rebuild();
        printf("OSPOWER source changed to %d\n", source);
        if (mode == Mode::Page) lv_async_call([](void*) { os::refresh(); }, nullptr);
    }
    apply_power();
}

// Dim the screen after inactivity, then turn it off and go to the lock screen
void sleep_check(lv_timer_t*) {
    if (mode == Mode::Boot) return;
    uint32_t idle = lv_display_get_inactive_time(nullptr);
    uint32_t timeout = (uint32_t)powersave::timeout(settings::timeout()) * 1000;

    if (power == Power::Asleep) {
        if (idle < 1000 && lv_tick_elaps(slept_at) > 1500) os::wake();  // e.g. a key or other input than the cover
        else add_wake_cover();
        return;
    }
    // Dashboards (TonyX): on screen = always on (unless Battery saver is active)
    if (mode == Mode::Page && !stack.empty()) {
        const AppInfo* app = apps::find(stack[0].title);
        bool keep_awake = app && app->keep_awake;
        if (keep_awake && app->keep_awake_setting) keep_awake = app->keep_awake_setting();
        // Battery saver wins: a dashboard left open must not drain the cell
        if (powersave::active()) keep_awake = false;
        if (keep_awake) {
            lv_display_trigger_activity(nullptr);
            if (power == Power::Dim) {
                power = Power::Awake;
                hal::set_brightness(screen_brightness());
            }
            return;
        }
    }
    if (power == Power::Dim && idle < 1000) {
        power = Power::Awake;
        hal::set_brightness(screen_brightness());
        return;
    }
    if (timeout == 0) return;
    if (idle > timeout) {
        go_to_sleep();
    } else if (power == Power::Awake && idle > timeout - std::min(DIM_MS, timeout / 2)) {
        power = Power::Dim;
        hal::set_brightness((uint8_t)std::max(1, screen_brightness() / 3));
    }
}

// Post a notification when the SD card is inserted or removed
void sd_check() {
    static int last = -1;
    int now = hal::sd_present();
    if (last != -1 && now != last) {
        logs::add("sd", now ? "card inserted" : "card removed");
        if (now) notify::post("Storage", ICON_SD_CARD, 0x3E9B5F, "SD card inserted",
                              "Backups and media can now use the card.");
        else notify::post("Storage", ICON_SD_CARD, 0x3E9B5F, "SD card removed",
                          "Insert it again to use backups and media.");
        if (mode == Mode::Page) os::refresh();  // e.g. the Storage page
    }
    last = now;
}

// Auto theme: switch at NIGHT_START / NIGHT_END
void theme_check() {
    if (mode != Mode::Boot && settings::dark() != theme::p().dark) os::apply_theme();
}

// Low-memory guard: free caches early, warn only when memory stays really low.
// Inactive in the simulator (no board RAM numbers there).
// Internal RAM: Wi-Fi / Bluetooth and the display's DMA buffers live there.
// With both radios on it settles at ~24-30 KB (the Bluetooth controller keeps
// ~35 KB once started), so a 24 KB warning came up just for turning Bluetooth
// on. Allocations start failing well below 16 KB.
constexpr uint32_t LOW_INTERNAL = 24 * 1024;   // trim: stop idle background apps
constexpr uint32_t WARN_INTERNAL = 16 * 1024;
constexpr uint32_t LOW_PSRAM = 512 * 1024;     // free the kept screen pictures (~450 KB each)
constexpr uint32_t WARN_PSRAM = 256 * 1024;
// Free internal RAM in pieces too small to use: Wi-Fi, TLS and the SD card
// need blocks of a few KB, so they fail with plenty "free" in crumbs
constexpr uint32_t WARN_INTERNAL_BLOCK = 6 * 1024;
constexpr uint32_t WARN_AGAIN_MS = 10 * 60000;  // still low (or low again): remind at most this often

}  // namespace
bool os::memory_low = false;
namespace {

void memory_check() {
    static uint32_t warned_at = 0;
    static bool warned_once = false;
    static int low_checks = 0;  // in a row: a short dip (a radio starting) is no reason to warn
    hal::MemInfo m = hal::mem_info();
    if (!m.internal_total) return;
    if (m.psram_total && m.psram_free < LOW_PSRAM && !slide) {
        // Caches first: they are only a speed-up
        lv_image_cache_drop(nullptr);
        drop_saved_pictures();
        if (!shade::on_screen()) shade::release_snapshot();
        // Wallpapers when neither home nor lock shows them (made again when they come back)
        if (mode == Mode::Page && !shade::on_screen()) {
            ui::release_wallpaper();
            media::release_wallpaper();
        }
        m = hal::mem_info();
    }
    bool low = m.internal_free < LOW_INTERNAL || (m.psram_total && m.psram_free < LOW_PSRAM);
    apps::trim(low);  // stop apps left running in the background
    bool very_low = m.internal_free < WARN_INTERNAL || (m.psram_total && m.psram_free < WARN_PSRAM) ||
                    (m.largest_block && m.largest_block < WARN_INTERNAL_BLOCK);
    low_checks = very_low ? low_checks + 1 : 0;
    bool was = os::memory_low;
    os::memory_low = low_checks >= 2 || (was && very_low);
    if (os::memory_low != was) events::emit(events::Event::StatusIcons);  // the status bar's memory icon
    if (os::memory_low && !was) {
        logs::add("mem", "low memory: internal %u free (largest block %u), PSRAM %u free", (unsigned)m.internal_free,
                  (unsigned)m.largest_block, (unsigned)m.psram_free);
        // An update download dips memory on purpose (Bluetooth is paused for it)
        if (!update::installing() && (!warned_once || lv_tick_elaps(warned_at) >= WARN_AGAIN_MS)) {
            warned_once = true;
            warned_at = lv_tick_get();
            // Urgent: shown with Do Not Disturb on too, the device may stop working soon
            notify::post("System", ICON_MEMORY, 0xD0548E, "Memory is low",
                         "Close apps or turn off Bluetooth if you don't need it.", true);
        }
    }
    if (!os::memory_low && was) logs::add("mem", "memory back to normal: internal %u free, PSRAM %u free",
                                          (unsigned)m.internal_free, (unsigned)m.psram_free);
}

// Leak hunt: once a minute, a new lowest internal RAM (2 KB or more under the
// last low) goes to Settings > Logs with what ran that minute (HTTP, scans,
// Bluetooth links...). A slow drain shows up as a run of new lows; the work
// listed next to each one is the suspect. Short dips only log once.
void memory_trend() {
    static uint32_t last_ms = 0;
    static uint32_t low = 0;
    if (last_ms && lv_tick_elaps(last_ms) < 60000) return;
    last_ms = lv_tick_get();
    hal::MemInfo m = hal::mem_info();
    std::string did = hal::mem_activity();
    if (!m.internal_total) return;
    if (!low) low = m.internal_free;  // first reading: the baseline
    if (m.internal_free + 2048 > low) return;
    logs::add("mem", "internal RAM new low: %u KB free (-%u KB, largest block %u KB); last minute: %s",
              (unsigned)(m.internal_free / 1024), (unsigned)((low - m.internal_free) / 1024),
              (unsigned)(m.largest_block / 1024), did.empty() ? "nothing tracked" : did.c_str());
    low = m.internal_free;
}

// Do Not Disturb schedule: update the status bar icon when it starts / ends
void dnd_check() {
    static int last = -1;
    int now = settings::dnd();
    if (last != -1 && now != last) events::emit(events::Event::StatusIcons);
    last = now;
}

// On battery, radios nobody uses are turned off after RADIO_IDLE_MS and come
// back by themselves when something needs them:
// - Wi-Fi: off after the screen has been off that long; on (and reconnects)
//   as soon as the screen wakes.
// - Bluetooth (remote + TonyX advertising): off after that long with no
//   connected device and no Bluetooth app open; on again when a Bluetooth
//   app (TonyX, Settings) opens or a Bluetooth switch is touched.
// On USB / charger both are always on.
constexpr uint32_t RADIO_IDLE_MS = 3 * 60000;

bool bluetooth_in_use() {
    if (bluetooth::connected()) return true;  // phone remote
    tonyx::Link l = tonyx::link();
    if (l != tonyx::Link::Off && l != tonyx::Link::Waiting) return true;  // a Mac is connected
    for (const auto& a : all_apps())
        if (a.uses_bluetooth && a.busy && a.busy()) return true;
    if (mode == Mode::Page && !stack.empty()) {
        const AppInfo* app = apps::find(stack[0].title);
        if (app && app->uses_bluetooth) return true;
    }
    return false;
}

// `since`: when the radio became idle (0 = in use). True once idle long enough.
bool idle_long_enough(bool used, uint32_t& since) {
    if (used) {
        since = 0;
        return false;
    }
    if (!since) since = std::max<uint32_t>(lv_tick_get(), 1);
    return lv_tick_elaps(since) >= RADIO_IDLE_MS;
}

void radio_check() {
    static uint32_t wifi_idle = 0, bt_idle = 0;
    static int switches = -1;
    if (update::installing()) {
        // The download needs the internal RAM Bluetooth links use; Wi-Fi stays on
        network::set_paused(false);
        bluetooth::set_paused(true);
        tonyx::set_paused(true);
        wifi_idle = bt_idle = 0;
        return;
    }
    bool battery = powersave::on_battery();
    int now_switches = (settings::bt() ? 2 : 0) + (tonyx::enabled() ? 1 : 0);
    bool switch_touched = switches != -1 && now_switches != switches;
    switches = now_switches;

    bool wifi_off = idle_long_enough(!battery || power != Power::Asleep, wifi_idle);
    if (wifi_off != network::paused()) network::set_paused(wifi_off);

    bool bt_off = idle_long_enough(!battery || switch_touched || bluetooth_in_use(), bt_idle);
    bluetooth::set_paused(bt_off);
    tonyx::set_paused(bt_off);
}

void housekeeping(lv_timer_t*) {
    sd_check();
    theme_check();
    dnd_check();
    network::tick();
    memory_check();
    memory_trend();
    power_check();
    radio_check();
}

} // namespace

void os::back_gesture_refresh() {
    backgesture::set_enabled(mode == Mode::Page || (mode == Mode::Home && home::drawer_open()));
    homebar::set_enabled(mode == Mode::Page || (mode == Mode::Home && home::drawer_open()));
}

void os::wake() {
    power = Power::Awake;
    remove_wake_cover();
    lv_display_trigger_activity(nullptr);
    apply_power();  // before the backlight: it waits for the fresh frame
    hal::set_brightness(screen_brightness());
    radio_check();  // Wi-Fi back on and reconnecting right away
}

void os::set_brightness(int pct) {
    pct = std::max(5, std::min(100, pct));
    if (powersave::active()) pct = std::min(pct, powersave::SAVER_MAX_BRIGHTNESS);
    hal::set_brightness((uint8_t)pct);
}

void os::power_settings_changed() { power_check(); }

std::string os::top_title() { return mode == Mode::Page && !stack.empty() ? stack.back().title : ""; }

#ifdef TONYOS_PERF_AT_BOOT
void page_test();
void memory_low_test();
// Measuring builds: open and close the shade 6 times, frames per second while it moves
void shade_test() {
    static uint32_t frames = 0, start = 0;
    static int step = 0;
    // Frames, and the time while frames come (gaps over 80 ms are pauses between slides)
    static uint32_t last = 0, active = 0;
    static lv_event_cb_t count = [](lv_event_t*) {
        uint32_t now = lv_tick_get();
        if (last && now - last < 80) active += now - last;
        last = now;
        frames++;
    };
    last = active = 0;
    frames = 0;
    step = 0;
    start = lv_tick_get();
    lv_display_add_event_cb(lv_display_get_default(), count, LV_EVENT_RENDER_READY, nullptr);
    lv_timer_create([](lv_timer_t* t) {
        if (step++ < 12) {
            if (step % 2) shade::open();
            else shade::close();
            return;
        }
        lv_timer_delete(t);
        uint32_t ms = lv_tick_elaps(start);
        logs::add("perf", "shade: %u frames in %u ms, %u ms moving = %u FPS while moving", (unsigned)frames, (unsigned)ms,
                  (unsigned)active, (unsigned)(active ? frames * 1000 / active : 0));
        lv_display_remove_event_cb_with_user_data(lv_display_get_default(), count, nullptr);
        page_test();
    }, 500, nullptr);
}

// Last: fill PSRAM until it is nearly gone, check "Memory is low" comes up
// (memory check every 2 s, two in a row), then free it and check it clears
void memory_low_test() {
#ifdef ESP_PLATFORM
    // Fills again after the check frees its caches (kept pictures): a real shortage
    static std::vector<void*> held;
    static auto fill = [] {
        while (hal::mem_info().psram_free > 160 * 1024) {
            void* b = heap_caps_malloc(64 * 1024, MALLOC_CAP_SPIRAM);
            if (!b) b = heap_caps_malloc(8 * 1024, MALLOC_CAP_SPIRAM);
            if (!b) break;
            held.push_back(b);
        }
        logs::add("perf", "memory test: PSRAM filled, %u free", (unsigned)hal::mem_info().psram_free);
    };
    fill();
    lv_timer_create([](lv_timer_t* t) {
        static int step = 0;
        switch (step++) {
        case 0: case 1: fill(); break;  // after each memory check freed what it could
        case 3: {
            bool posted = !notify::items().empty() && notify::items().front().title == "Memory is low";
            logs::add("perf", "memory test: memory_low %d, warning posted %d", (int)os::memory_low, (int)posted);
            for (void* b : held) heap_caps_free(b);
            held.clear();
            break;
        }
        case 6:
            logs::add("perf", "memory test: freed, memory_low %d", (int)os::memory_low);
            lv_timer_delete(t);
            break;
        default: break;
        }
    }, 2500, nullptr);
#endif
}

// Then: open Settings (time to its first frame, FPS while sliding), scroll
// Settings > Apps down and up, and go back home
void page_test() {
    struct Run {
        uint32_t frames = 0, first = 0, last = 0, start = 0;
        int step = 0;
    };
    static Run run;
    static lv_event_cb_t count = [](lv_event_t*) {
        uint32_t now = lv_tick_get();
        if (!run.first) run.first = now;
        run.last = now;
        run.frames++;
    };
    static auto begin = [] {
        run.frames = run.first = run.last = 0;
        run.start = lv_tick_get();
    };
    static auto report = [](const char* what) {
        uint32_t moving = run.last - run.first;
        logs::add("perf", "%s: first frame after %u ms, %u frames in %u ms = %u FPS", what,
                  (unsigned)(run.first - run.start), (unsigned)run.frames, (unsigned)moving,
                  (unsigned)(moving ? (run.frames - 1) * 1000 / moving : 0));
    };
    lv_display_add_event_cb(lv_display_get_default(), count, LV_EVENT_RENDER_READY, nullptr);
    run.step = 0;
    lv_timer_create([](lv_timer_t* t) {
        lv_obj_t* content = nullptr;
        switch (run.step++) {
            case 0: begin(); apps::open_named("Settings"); break;
            case 1: report("open Settings"); begin(); os::push("Apps", apps::build_list); break;
            case 2:
                report("open Apps");
                content = lv_obj_get_child(lv_screen_active(), 1);
                begin();
                lv_obj_scroll_to_y(content, LV_COORD_MAX, LV_ANIM_ON);
                break;
            case 3:
                report("scroll Apps down");
                compose::fast_scroll_report();
                content = lv_obj_get_child(lv_screen_active(), 1);
                begin();
                lv_obj_scroll_to_y(content, 0, LV_ANIM_ON);
                break;
            case 4: report("scroll Apps up"); compose::fast_scroll_report(); begin(); os::back(); break;
            case 5: report("back to Settings"); begin(); os::back(); break;
            case 6: report("back home"); begin(); apps::open_named("Settings"); break;
            case 7: report("reopen Settings"); begin(); os::back(); break;
            case 8: {  // Bluetooth on and off: the low-memory warning came up there
                report("back home again");
                static int bt_before = settings::bt();
                bt_before = settings::bt();
                settings::set_int(settings::key::bt, !bt_before);
                events::emit(events::Event::StatusIcons);
                break;
            }
            case 9: case 10: {  // after the switch, then after switching back (as it was)
                hal::MemInfo m = hal::mem_info();
                logs::add("perf", "Bluetooth %s: internal free %u (min %u), PSRAM free %u", settings::bt() ? "on" : "off",
                          (unsigned)m.internal_free, (unsigned)m.internal_min_free, (unsigned)m.psram_free);
                if (run.step == 10) {
                    settings::set_int(settings::key::bt, !settings::bt());
                    events::emit(events::Event::StatusIcons);
                }
                break;
            }
            default: {
                // Every app: time to its first frame, then frames per second for ~2.4 s
                static const char* const APPS[] = {"Clock", "Photos", "To-Do", "Quotes", "Files",
                                                   "TonyX", "Snake", "2048", "Breakout", "Unblock"};
                constexpr int N = sizeof(APPS) / sizeof(APPS[0]);
                int k = run.step - 12;  // 0.. after the memory steps
                if (k / 3 < N) {
                    const char* name = APPS[k / 3];
                    if (k % 3 == 0) {
                        begin();
                        if (!apps::open_named(name)) run.step += 2;  // not installed: skip
                    } else if (k % 3 == 2) {
                        report(name);
                        os::back();
                    }
                    break;
                }
                lv_timer_delete(t);
                lv_display_remove_event_cb_with_user_data(lv_display_get_default(), count, nullptr);
                hal::MemInfo m = hal::mem_info();
                logs::add("perf", "RAM: internal free %u (min %u, largest %u), PSRAM free %u (largest %u)", (unsigned)m.internal_free,
                          (unsigned)m.internal_min_free, (unsigned)m.largest_block, (unsigned)m.psram_free,
                          (unsigned)m.psram_largest);
                memory_low_test();
            }
        }
    }, 1200, nullptr);
}
#endif

void os::sleep_now() {
    if (mode == Mode::Boot) return;
    go_to_sleep();
}

void os::show_perf(bool on) {
    if (on) lv_sysmon_show_performance(nullptr);
    else lv_sysmon_hide_performance(nullptr);
}

void os::start() {
    mode = Mode::Boot;
    stack.clear();
    power = Power::Awake;
    remove_wake_cover();
    apply_power();  // "restart" from asleep: drawing back on
    logs::start();
    // Before an update download: free internal RAM right away (radio_check keeps
    // Bluetooth paused until the install ends)
    update::set_before_download([] {
        bluetooth::set_paused(true);  // drops the phone remote's link
        tonyx::set_paused(true);      // drops the Mac's link
        apps::trim(true);             // stops idle background apps
        lv_image_cache_drop(nullptr);
        drop_saved_pictures();
        logs::add("update", "freed memory for the download (Bluetooth paused)");
    });
    logs::add("os", "%s %s starting on %s", OS_NAME, OS_VERSION, hal::platform_name());
    events::start();
    // Services stay below the shell: it gives them the pages and handlers they need
    screens::install();
    notify::on_post(shade::banner);
    bluetooth::set_commands(remote::run_json);
    timeutil::apply_zone();
    // Saved rotation: before anything is drawn (Settings showed 180 but the
    // screen booted at 0 after this line was lost in 6dc3747)
    hal::set_rotation(settings::get_int(settings::key::rotation, 0));
    theme::reload();
    hal::set_brightness(screen_brightness());
    statusbar::rebuild();
    statusbar::set_visible(false);
    audio::start();
    devbattery::start();  // after the status bar: it listens for StatusIcons
    powersave::update();  // Battery saver from the first reading
    hal::set_brightness(screen_brightness());
    apply_power();
    backgesture::rebuild();
    homebar::rebuild();
    shade::close(false);
    shade::rebuild();
    show_perf(settings::perf());
    network::start();
    web::start();
    bluetooth::start();
    tonyx::start();  // TonyX: the Mac companion link (off unless switched on)
    update::boot_check();
    clocksvc::start();

    // Update check: once per power-on (not on every restart from Settings),
    // as soon as there is a connection
    static bool update_hooked = false;
    if (!update_hooked) {
        update_hooked = true;
        auto try_check = [] {
            static bool checked = false;
            if (checked || !settings::auto_update() || !network::online()) return;
            checked = true;
            update::check([](update::Status s, const update::Release& r) {
                if (s == update::Status::Available)
                    notify::post("System", ICON_SYSTEM_UPDATE, 0x3E9B5F, "Update available",
                                 OS_NAME " " + r.version + " is ready to install.");
            });
        };
        events::subscribe(events::Event::StatusIcons, try_check);
        try_check();
        // USB serial: "gh_token <token>" ("gh_token" alone removes it), "update" checks and installs,
        // "mem" prints internal RAM per region
        hal::on_serial_line([](std::string line) {
            if (line.compare(0, 8, "gh_token") == 0) {
                std::string token = line.size() > 9 ? line.substr(9) : "";
                update::set_github_token(token);
                logs::add("update", token.empty() ? "GitHub token removed (serial)" : "GitHub token set (serial)");
            } else if (line.compare(0, 4, "tour") == 0) {
                tour::run(line.size() > 5 ? line.substr(5) : "");
            } else if (line == "mem") {
                hal::MemInfo m = hal::mem_info();
                logs::add("mem", "internal %u free (min %u, largest %u), PSRAM %u free (largest %u)",
                          (unsigned)m.internal_free, (unsigned)m.internal_min_free, (unsigned)m.largest_block,
                          (unsigned)m.psram_free, (unsigned)m.psram_largest);
                hal::mem_dump();
            } else if (line == "update") {
                update::check([](update::Status s, const update::Release& r) {
                    if (s == update::Status::Available) update::install_release(r);
                });
            }
        });
    }
    static bool pics_hooked = false;
    if (!pics_hooked) {  // pages may show these: a saved picture would show them the old way
        pics_hooked = true;
        events::subscribe(events::Event::StatusIcons, [] { reopen_pics.clear(); });
        events::subscribe(events::Event::Notifications, [] { reopen_pics.clear(); });
    }
    if (!sleep_timer) {
        sleep_timer = lv_timer_create(sleep_check, 500, nullptr);
        lv_timer_create(housekeeping, 2000, nullptr);
    }

    load(boot::create_screen([] {
        show_lock();
        // Start-up app (Settings > Apps): opens over the lock screen, after the PIN if one is set
        const AppInfo* app = apps::find(settings::get(settings::key::autostart, ""));
        if (app && apps::installed(*app)) {
            logs::add("os", "start-up app: %s", app->name);
            apps::open(*app);
        }
#ifdef TONYOS_PERF_AT_BOOT
        // Measuring builds: run the swipe test a few seconds after boot (result in the serial log)
        lv_timer_t* t = lv_timer_create([](lv_timer_t*) {
            secured = false;  // measuring build: a PIN must not cover the screens under test
            perf::run([](const perf::Result&) { shade_test(); });
        }, 5000, nullptr);
        lv_timer_set_repeat_count(t, 1);
#endif
    }), LV_SCR_LOAD_ANIM_NONE);
}

namespace {
lv_obj_t* make_unlock_pad(std::function<void()> then) {
    bool pattern = settings::lock_pattern();
    return pinpad::create_screen(pattern ? "Draw pattern" : "Enter PIN", [then, pattern](const std::string& digits) -> std::string {
        uint32_t now = lv_tick_get();
        if (locked_out_until && now < locked_out_until)
            return "Too many tries. Wait " + std::to_string((locked_out_until - now) / 1000 + 1) + " s";
        if (!settings::check_pin(digits)) {
            if (++wrong_tries >= MAX_TRIES) {
                wrong_tries = 0;
                locked_out_until = now + LOCKOUT_MS;
                return "Too many tries. Wait 30 s";
            }
            return pattern ? "Wrong pattern" : "Wrong PIN";
        }
        wrong_tries = 0;
        locked_out_until = 0;
        secured = false;
        then();  // slides on from the PIN screen (e.g. to home)
        return "";
    }, [] { os::show_lock(LV_SCR_LOAD_ANIM_MOVE_RIGHT); },  // cancel: back to the lock screen
       settings::pin_length(), pattern);
}
} // namespace

void os::unlock(std::function<void()> then) {
    if (!secured || !settings::has_pin()) {
        secured = false;
        then();
        return;
    }
    // The PIN screen comes in from the right
    load(make_unlock_pad(std::move(then)), LV_SCR_LOAD_ANIM_MOVE_LEFT);
}

bool os::unlock_drag_begin() {
    if (slide || shade::is_open() || mode != Mode::Lock) return false;
    bool pin = secured && settings::has_pin();
    lv_obj_t* target = pin ? make_unlock_pad([] { os::show_home(LV_SCR_LOAD_ANIM_MOVE_LEFT); })
                           : home::create_screen();
    if (!slide_start(target, lv_screen_active(), true, true)) {
        lv_obj_delete(target);
        return false;
    }
    if (!pin)
        slide->on_commit = [] {
            secured = false;
            mode = Mode::Home;
            stack.clear();
            home_chrome();
        };
    return true;
}

void os::show_lock(lv_screen_load_anim_t anim) {
    pinpad::close();
    drop_saved_pictures();
    secured = settings::has_pin();
    mode = Mode::Lock;
    stack.clear();
    statusbar::set_visible(true);
    statusbar::set_clock_visible(false);
    statusbar::set_on_wallpaper(true);
    load(lock::create_screen(), anim);
}

void os::show_home(lv_screen_load_anim_t anim) {
    if (secured) return unlock([anim] { show_home(anim); });
    mode = Mode::Home;
    stack.clear();
    home_chrome();
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t0 = lv_tick_get();
    lv_obj_t* scr = home::create_screen();
    logs::add("perf", "build home: %u ms", (unsigned)(lv_tick_get() - t0));
    load(scr, anim);
#else
    load(home::create_screen(), anim);
#endif
}

void os::title_icon(lv_obj_t* content, const void* src, int size) {
    // make_page(): the header is created just before the content; the title is its last child
    lv_obj_t* scr = lv_obj_get_parent(content);
    int at = scr ? (int)lv_obj_get_index(content) : -1;
    lv_obj_t* header = at > 0 ? lv_obj_get_child(scr, at - 1) : nullptr;
    lv_obj_t* title = header ? lv_obj_get_child(header, -1) : nullptr;
    if (!title || !lv_obj_check_type(title, &lv_label_class)) return;
    lv_obj_t* img = lv_image_create(header);
    lv_image_set_src(img, src);
    lv_image_header_t h;
    if (lv_image_decoder_get_info(src, &h) == LV_RESULT_OK && h.w > 0) lv_image_set_scale(img, 256 * size / h.w);
    lv_obj_set_size(img, size, size);
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_CENTER);
    lv_obj_align(img, LV_ALIGN_LEFT_MID, 64, 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 64 + size + 10, 0);
}

void os::push(const char* title, Builder build) {
    if (secured) {
        std::string t = title;
        return unlock([t, build] { push(t.c_str(), build); });
    }
    // The picture of the screen being left is kept for an instant "back"
    int save = mode == Mode::Home ? -1 : mode == Mode::Page && !stack.empty() ? (int)stack.size() - 1 : -2;
    bool from_home = mode == Mode::Home && !home::drawer_open();
    slide_finish();
    remember_scroll();  // "back" opens the page below where it was
    mode = Mode::Page;
    stack.push_back({title, std::move(build)});
    // Opened again soon: its picture slides in at once, the page is built at the end
    auto pic = from_home && !pinpad::is_open() ? saved_reopen_pic(title) : nullptr;

    if (pic) {
        page_chrome();
        if (slide_saved(pic, [] { return make_page(stack.back()); }, nullptr, false, true)) {
            slide->save_old_to = save;
            os::back_gesture_refresh();
            return;
        }
    }
    build_page(stack.back(), LV_SCR_LOAD_ANIM_MOVE_LEFT, save);
}

void os::back() {
    if (shade::is_open()) {
        shade::close();
        return;
    }
    if (mode == Mode::Home && home::drawer_open()) {
        home::close_drawer();
        return;
    }
    if (mode != Mode::Page || stack.empty()) return;
    slide_finish();
    if (stack.size() > 1) {
        auto pic = saved_page_pic(stack.size() - 2);
        stack.pop_back();
        page_chrome();
        if (!slide_saved(pic, [] { return make_page(stack.back()); }, nullptr, false))
            load(make_page(stack.back()), LV_SCR_LOAD_ANIM_MOVE_RIGHT);
        return;
    }
    auto pic = saved_home_pic();
    std::string reopen = reopen_title();
    stack.clear();
    mode = Mode::Home;
    home_chrome();
    if (slide_saved(pic, [] { return home::create_screen(); }, nullptr, false)) slide->reopen_as = reopen;
    else load(home::create_screen(), LV_SCR_LOAD_ANIM_MOVE_RIGHT);
}

bool os::back_drag_begin() {
    if (slide || shade::is_open() || mode != Mode::Page || stack.empty()) return false;
    bool to_page = stack.size() > 1;
    std::function<void()> commit = to_page ? std::function<void()>([] {
        stack.pop_back();
        page_chrome();
    }) : std::function<void()>([] {
        stack.clear();
        mode = Mode::Home;
        home_chrome();
    });
    // A saved picture: the drag starts at once, the screen is built when it ends
    auto pic = to_page ? saved_page_pic(stack.size() - 2) : saved_home_pic();
    std::function<lv_obj_t*()> make = to_page ? std::function<lv_obj_t*()>([] { return make_page(stack.back()); })
                                              : std::function<lv_obj_t*()>([] { return home::create_screen(); });
    std::string reopen = reopen_title();
    if (slide_saved(pic, make, commit, true)) {
        slide->reopen_as = reopen;
        return true;
    }
    lv_obj_t* target = to_page ? make_page(stack[stack.size() - 2]) : home::create_screen();
    if (!slide_start(target, lv_screen_active(), false, true)) {
        lv_obj_delete(target);
        return false;
    }
    slide->on_commit = std::move(commit);
    slide->reopen_as = reopen;
    return true;
}

void os::drag_move(int progress) {
    if (slide && slide->keep_old) slide_step(LV_CLAMP(0, progress, SCREEN_W));
}

void os::drag_end(bool go) {
    if (!slide || !slide->keep_old) return;
    // Past halfway counts as committed in slide_finish: go all the way, or back to 0
    slide_animate(go ? SCREEN_W : 0);
}

bool os::is_open(const char* title) {
    if (mode != Mode::Page) return false;
    for (const auto& page : stack)
        if (page.title == title) return true;
    return false;
}

void os::close(const char* title) {
    if (!is_open(title)) return;
    for (size_t i = 0; i < stack.size(); i++) {
        if (stack[i].title != title) continue;
        stack.resize(i);
        break;
    }
    if (stack.empty()) show_home(LV_SCR_LOAD_ANIM_NONE);
    else build_page(stack.back(), LV_SCR_LOAD_ANIM_NONE);
}

void os::back_to(const char* title) {
    if (!is_open(title)) return;
    size_t keep = stack.size();
    for (size_t i = stack.size(); i-- > 0;) {
        if (stack[i].title == title) {
            keep = i + 1;
            break;
        }
    }
    if (keep == stack.size()) return;
    stack.resize(keep);
    build_page(stack.back(), LV_SCR_LOAD_ANIM_MOVE_RIGHT);
}

void os::refresh() {
    printf("OSREFRESH mode=%d\n", (int)mode);
    tour::on_refresh(mode == Mode::Page && !stack.empty() ? stack.back().title : mode == Mode::Home ? "Home" : "Lock");
    drop_saved_pictures();  // something changed: saved pictures may show it the old way
    switch (mode) {
    case Mode::Boot: break;
    case Mode::Lock: show_lock(LV_SCR_LOAD_ANIM_NONE); break;
    case Mode::Home: show_home(LV_SCR_LOAD_ANIM_NONE); break;
    case Mode::Page:
        remember_scroll();  // a rebuild keeps the scroll position
        build_page(stack.back(), LV_SCR_LOAD_ANIM_NONE);
        break;
    }
}

void os::apply_theme() {
    theme::reload();
    statusbar::rebuild();
    backgesture::rebuild();
    homebar::rebuild();
    shade::rebuild();
    refresh();
}
