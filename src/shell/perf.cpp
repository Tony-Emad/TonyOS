#include "shell/perf.h"
#include "shell/apps.h"
#include "core/logs.h"
#include "shell/os.h"
#include "core/settings.h"
#include "hal/hal.h"
#include "lvgl.h"

#if defined(ESP_PLATFORM) && defined(TONYOS_PERF_AT_BOOT)
extern uint32_t tonyos_flush_us;
void tonyos_task_cpu(bool report);
extern uint32_t tonyos_touch_us, tonyos_touch_max, tonyos_touch_n;
extern uint32_t tonyos_loop_busy_us, tonyos_loop_naps, tonyos_loop_nap_ms;
#define PERF_LOOP 1
#else
uint32_t tonyos_flush_us = 0;
void tonyos_task_cpu(bool) {}
#endif

namespace {

constexpr uint32_t TEST_MS = 10000;
constexpr uint32_t SWIPE_MS = 600;   // one page change per step (tileview animation ~ 300 ms)
constexpr uint32_t SAMPLE_MS = 1000;  // heap walks take time: don't disturb the frames

struct Test {
    std::function<void(const perf::Result&)> done;
    perf::Result r{};
    uint32_t frames = 0;
    uint32_t start = 0;
    // FPS counts only while something moves: from each swipe to its last frame
    uint32_t window_start = 0, window_frames = 0, last_frame = 0, active_ms = 0;
    int page = 0;
    lv_timer_t* swipe = nullptr;
    lv_timer_t* sample = nullptr;
};

Test* test = nullptr;
// Per drawn frame: before drawing (layout), drawing + copy to the screen, and
// the gap since the previous drawn frame ended (timers, scrolling, idle)
uint32_t t_refr = 0, t_render = 0, t_prev_end = 0;
uint32_t flush0 = 0;
uint32_t pre_us = 0, render_us = 0, gap_us = 0, render_n = 0;
void on_refr_start(lv_event_t*) { t_refr = hal::micros(); }
void on_render_start(lv_event_t*) { t_render = hal::micros(); }
void on_render_ready(lv_event_t*) {
    uint32_t now = hal::micros();
    if (!t_render) return;  // a frame drawn without LVGL (hal::compose): no layout / draw times
    struct Clear { ~Clear() { t_refr = t_render = 0; } } clear;
    pre_us += t_render - t_refr;
    render_us += now - t_render;
    if (t_prev_end && t_refr - t_prev_end < 100000) gap_us += t_refr - t_prev_end;
    t_prev_end = now;
    render_n++;
}

void on_frame(lv_event_t*) {
    if (!test) return;
    test->window_frames++;
    test->last_frame = lv_tick_get();
}

void close_window() {
    if (test->window_frames > 1) {
        test->active_ms += test->last_frame - test->window_start;
        test->frames += test->window_frames - 1;  // the first frame starts the window
    }
    test->window_frames = 0;
    test->window_start = lv_tick_get();
}

void sample(lv_timer_t*) {
    hal::MemInfo m = hal::mem_info();
    if (m.internal_total && m.internal_free < test->r.internal_min) test->r.internal_min = m.internal_free;
    if (m.psram_total && m.psram_free < test->r.psram_min) test->r.psram_min = m.psram_free;
    lv_display_trigger_activity(nullptr);  // no dimming mid-test
}

void finish() {
    lv_display_t* d = lv_display_get_default();
    lv_display_remove_event_cb_with_user_data(d, on_frame, nullptr);
    lv_timer_delete(test->swipe);
    lv_timer_delete(test->sample);
    close_window();
    perf::Result r = test->r;
    r.fps = test->active_ms ? (int)(test->frames * 1000 / test->active_ms) : 0;
    hal::MemInfo m = hal::mem_info();
    r.internal_min_boot = m.internal_min_free;
    if (r.internal_min == UINT32_MAX) r.internal_min = 0;
    if (r.psram_min == UINT32_MAX) r.psram_min = 0;
    if (render_n)
        logs::add("perf", "per frame: layout %u us, draw %u us (copy %u), gap %u us (%u frames)", (unsigned)(pre_us / render_n),
                  (unsigned)(render_us / render_n), (unsigned)((tonyos_flush_us - flush0) / render_n),
                  (unsigned)(gap_us / render_n), (unsigned)render_n);
    lv_display_remove_event_cb_with_user_data(d, on_refr_start, nullptr);
    lv_display_remove_event_cb_with_user_data(d, on_render_start, nullptr);
    lv_display_remove_event_cb_with_user_data(d, on_render_ready, nullptr);
    tonyos_task_cpu(true);
#ifdef PERF_LOOP
    logs::add("perf", "touch reads: %u, avg %u us, max %u us", (unsigned)tonyos_touch_n,
              (unsigned)(tonyos_touch_n ? tonyos_touch_us / tonyos_touch_n : 0), (unsigned)tonyos_touch_max);
    logs::add("perf", "ui loop: busy %u ms, %u naps asking %u ms", (unsigned)(tonyos_loop_busy_us / 1000),
              (unsigned)tonyos_loop_naps, (unsigned)tonyos_loop_nap_ms);
#endif
    logs::add("perf", "%d FPS at %d deg, internal min %u (boot min %u), PSRAM min %u, wifi %d bt %d", r.fps, r.rotation,
              (unsigned)r.internal_min, (unsigned)r.internal_min_boot, (unsigned)r.psram_min, r.wifi, r.bt);
    auto done = std::move(test->done);
    delete test;
    test = nullptr;
    home::show_page(0, false);
    done(r);
}

void step(lv_timer_t*) {
    if (lv_tick_elaps(test->start) >= TEST_MS) return finish();
    close_window();
    int n = home::page_count();
    if (n >= 2) {
        test->page = (test->page + 1) % n;
        home::show_page(test->page, true);
    } else if (home::drawer_open()) {  // one page only: open and close the drawer instead
        home::close_drawer();
    } else {
        home::open_drawer();
    }
}

} // namespace

bool perf::running() { return test != nullptr; }

void perf::run(std::function<void(const Result&)> done) {
    if (test) return;
    os::show_home(LV_SCR_LOAD_ANIM_NONE);
    test = new Test();
    test->done = std::move(done);
    test->r.internal_min = UINT32_MAX;
    test->r.psram_min = UINT32_MAX;
    test->r.rotation = settings::get_int(settings::key::rotation, 0);
    test->r.wifi = hal::wifi_status().connected;
    test->r.bt = settings::bt();
    test->start = test->window_start = lv_tick_get();
    lv_display_add_event_cb(lv_display_get_default(), on_frame, LV_EVENT_RENDER_READY, nullptr);
    pre_us = render_us = gap_us = render_n = t_prev_end = 0;
    flush0 = tonyos_flush_us;
    lv_display_add_event_cb(lv_display_get_default(), on_refr_start, LV_EVENT_REFR_START, nullptr);
    lv_display_add_event_cb(lv_display_get_default(), on_render_start, LV_EVENT_RENDER_START, nullptr);
    lv_display_add_event_cb(lv_display_get_default(), on_render_ready, LV_EVENT_RENDER_READY, nullptr);
    test->swipe = lv_timer_create(step, SWIPE_MS, nullptr);
    test->sample = lv_timer_create(sample, SAMPLE_MS, nullptr);
    tonyos_task_cpu(false);
#ifdef PERF_LOOP
    tonyos_touch_us = tonyos_touch_max = tonyos_touch_n = 0;
    tonyos_loop_busy_us = tonyos_loop_naps = tonyos_loop_nap_ms = 0;
#endif
    logs::add("perf", "test started");
}
