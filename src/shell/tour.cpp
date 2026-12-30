#include "shell/tour.h"
#include "shell/apps.h"
#include "shell/os.h"
#include "shell/compose.h"
#include "core/logs.h"
#include "hal/hal.h"
#include "lvgl.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

namespace {

constexpr uint32_t TICK_MS = 50;
constexpr uint32_t SETTLE_MS = 1500;  // after opening: first build, async work, images
constexpr uint32_t IDLE_MS = 3000;    // nothing moves: every frame here is a redraw nobody asked for
constexpr uint32_t SCROLL_MS = 1400;  // one scroll animation (down, then up)
constexpr uint32_t SLOW_FRAME_US = 40000;

// One step: open a screen (or nothing), then measure it
struct Stop {
    std::string name;
    std::function<void()> open;  // nullptr = measure what is on screen now
    bool back_after = true;
};

struct Stats {
    uint32_t frames = 0, render_us = 0, max_us = 0, slow = 0, area = 0, refreshes = 0;
    uint32_t pre_us = 0, refr_us = 0;  // layout before drawing; whole refresh (layout + draw + handing to the panel)
    void clear() { *this = {}; }
};

std::vector<Stop> stops;
size_t at = 0;
int phase = 0;
uint32_t phase_at = 0, open_at = 0, first_frame_ms = 0;
lv_timer_t* timer = nullptr;
Stats st;
lv_obj_t* scroller = nullptr;
std::string refresh_pages;
uint32_t t_render = 0, t_refr = 0;

void on_refr_start(lv_event_t*) { t_refr = hal::micros(); }
void on_refr_ready(lv_event_t*) {
    if (t_refr) st.refr_us += hal::micros() - t_refr;
    t_refr = 0;
}
void on_render_start(lv_event_t*) {
    t_render = hal::micros();
    if (t_refr) st.pre_us += t_render - t_refr;
}
void on_render_ready(lv_event_t*) {
    if (!t_render) return;
    uint32_t us = hal::micros() - t_render;
    t_render = 0;
    st.frames++;
    st.render_us += us;
    st.max_us = std::max(st.max_us, us);
    if (us > SLOW_FRAME_US) st.slow++;
    if (!first_frame_ms && open_at) first_frame_ms = lv_tick_elaps(open_at);
}
void on_invalidate(lv_event_t* e) {
    auto* a = (lv_area_t*)lv_event_get_param(e);
    if (a) st.area += (uint32_t)lv_area_get_size(a);
}

// The page's main scrolling list: the scrollable object with the longest way to scroll
void find_scroller(lv_obj_t* o, lv_obj_t*& best, int32_t& most) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) {
        lv_obj_update_layout(o);
        int32_t range = lv_obj_get_scroll_top(o) + lv_obj_get_scroll_bottom(o);
        if (range > most) {
            most = range;
            best = o;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) find_scroller(lv_obj_get_child(o, (int32_t)i), best, most);
}

uint32_t avg_ms_x10(const Stats& s) { return s.frames ? s.render_us / s.frames / 100 : 0; }

void report(const char* what, const Stats& s, uint32_t ms) {
    logs::add("tour", "  %-6s %3u frames in %4u ms (%2u fps), draw avg %u.%u ms max %u ms, slow %u, area %u kpx, rebuilds %u",
              what, (unsigned)s.frames, (unsigned)ms, (unsigned)(ms ? s.frames * 1000 / ms : 0),
              (unsigned)(avg_ms_x10(s) / 10), (unsigned)(avg_ms_x10(s) % 10), (unsigned)(s.max_us / 1000),
              (unsigned)s.slow, (unsigned)(s.area / 1000), (unsigned)s.refreshes);
    if (s.frames)
        logs::add("tour", "         per frame: layout %u us, whole refresh %u us, rest of the frame %u us",
                  (unsigned)(s.pre_us / s.frames), (unsigned)(s.refr_us / s.frames),
                  (unsigned)(ms * 1000 / s.frames > s.refr_us / s.frames ? ms * 1000 / s.frames - s.refr_us / s.frames : 0));
}

void finish() {
    lv_display_t* d = lv_display_get_default();
    lv_display_remove_event_cb_with_user_data(d, on_render_start, nullptr);
    lv_display_remove_event_cb_with_user_data(d, on_render_ready, nullptr);
    lv_display_remove_event_cb_with_user_data(d, on_invalidate, nullptr);
    lv_display_remove_event_cb_with_user_data(d, on_refr_start, nullptr);
    lv_display_remove_event_cb_with_user_data(d, on_refr_ready, nullptr);
    lv_timer_delete(timer);
    timer = nullptr;
    hal::MemInfo m = hal::mem_info();
    logs::add("tour", "done: %u screens, internal free %u (min %u), PSRAM free %u", (unsigned)stops.size(),
              (unsigned)m.internal_free, (unsigned)m.internal_min_free, (unsigned)m.psram_free);
    stops.clear();
    os::show_home();
}

uint32_t last_tick = 0;

void tick(lv_timer_t*) {
    lv_display_trigger_activity(nullptr);  // no dimming mid-tour
    // The UI task didn't run this timer for a long time: a freeze the user sees
    uint32_t gap = last_tick ? lv_tick_elaps(last_tick) : 0;
    last_tick = lv_tick_get();
    if (gap > 300) logs::add("tour", "  UI STALLED %u ms (%s)", (unsigned)gap, at < stops.size() ? stops[at].name.c_str() : "");
    uint32_t in = lv_tick_elaps(phase_at);
    auto next_phase = [&] {
        phase++;
        phase_at = lv_tick_get();
    };
    switch (phase) {
    case 0: {  // open
        if (at >= stops.size()) return finish();
        st.clear();
        refresh_pages.clear();
        first_frame_ms = 0;
        open_at = lv_tick_get();
        if (stops[at].open) stops[at].open();
        next_phase();
        break;
    }
    case 1:  // settle
        if (in < SETTLE_MS) return;
        {
            hal::MemInfo m = hal::mem_info();
            std::string title = os::top_title();
            logs::add("tour", "%s%s%s: first frame %u ms, internal free %u", stops[at].name.c_str(),
                      title.empty() || title == stops[at].name ? "" : " -> ", title == stops[at].name ? "" : title.c_str(),
                      (unsigned)first_frame_ms, (unsigned)m.internal_free);
        }
        report("open", st, in);
        st.clear();
        next_phase();
        break;
    case 2:  // idle
        if (in < IDLE_MS) return;
        report("idle", st, in);
        if (!refresh_pages.empty()) logs::add("tour", "  rebuilt by itself: %s", refresh_pages.c_str());
        st.clear();
        refresh_pages.clear();
        {
            lv_obj_t* best = nullptr;
            int32_t most = 40;  // less than this isn't a scrolling page
            find_scroller(lv_screen_active(), best, most);
            find_scroller(lv_layer_top(), best, most);
            scroller = best;
            if (best) {
                logs::add("tour", "  scroll range %d px", (int)most);
                compose::fast_scroll_report();  // zero the counters
                lv_obj_scroll_to_y(best, lv_obj_get_scroll_y(best) + lv_obj_get_scroll_bottom(best), LV_ANIM_ON);
            }
        }
        next_phase();
        break;
    case 3:  // scrolled down
        if (in < SCROLL_MS) return;
        if (scroller) {
            report("down", st, in);
            lv_obj_scroll_to_y(scroller, 0, LV_ANIM_ON);
        }
        st.clear();
        next_phase();
        break;
    case 4:  // scrolled up
        if (in < SCROLL_MS) return;
        if (scroller) {
            report("up", st, in);
            compose::fast_scroll_report();
        }
        if (st.refreshes) logs::add("tour", "  rebuilt while scrolling: %s", refresh_pages.c_str());
        scroller = nullptr;
        // Back only when the stop opened something (a row that did nothing must not leave Settings)
        if (stops[at].back_after && (stops[at].name.rfind("Settings row", 0) != 0 || os::top_title() != "Settings"))
            os::back();
        next_phase();
        break;
    default:  // after back
        if (in < 800) return;
        at++;
        phase = 0;
        phase_at = lv_tick_get();
        break;
    }
}

// Settings' first page: its tappable rows (each opens a sub page), found
// again each time: going back may rebuild the page with new objects
std::vector<lv_obj_t*> settings_rows() {
    lv_obj_t* best = nullptr;
    int32_t most = 0;
    find_scroller(lv_screen_active(), best, most);
    std::vector<lv_obj_t*> rows;
    std::function<void(lv_obj_t*)> walk = [&](lv_obj_t* o) {
        if (o != best && lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) && !lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && lv_obj_get_child_count(o) >= 2 && lv_obj_get_event_count(o) > 0)
            rows.push_back(o);
        for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) walk(lv_obj_get_child(o, (int32_t)i));
    };
    if (best) walk(best);
    return rows;
}

// Settings' first page opens only sub pages: tap each row once
void add_settings_pages() {
    stops.push_back({"Settings", [] { apps::open_named("Settings"); }, false});
    // The rows are found when the tour gets there (the page exists then)
    stops.push_back({"(Settings rows)", [] {
        auto rows = settings_rows();
        logs::add("tour", "Settings: %u rows to open", (unsigned)rows.size());
        // One stop per row, right after this one
        size_t pos = at + 1;
        for (size_t i = 0; i < rows.size(); i++) {
            stops.insert(stops.begin() + pos++, {"Settings row " + std::to_string(i + 1), [i] {
                auto now = settings_rows();
                if (i < now.size()) lv_obj_send_event(now[i], LV_EVENT_CLICKED, nullptr);
                else logs::add("tour", "  row %u gone", (unsigned)(i + 1));
            }});
        }
        // Leave Settings after its rows
        stops.insert(stops.begin() + pos, {"(leave Settings)", [] { os::back(); }, false});
    }, false});
}

} // namespace

bool tour::running() { return timer != nullptr; }

void tour::on_refresh(const std::string& page) {
    if (!timer) return;
    st.refreshes++;
    if (refresh_pages.size() < 200) refresh_pages += (refresh_pages.empty() ? "" : ", ") + page;
}

void tour::run(const std::string& only) {
    if (timer) return;
    last_tick = 0;
    os::wake();
    os::show_home(LV_SCR_LOAD_ANIM_NONE);
    stops.clear();
    auto wanted = [&](const std::string& n) { return only.empty() || ("," + only + ",").find("," + n + ",") != std::string::npos; };
    if (wanted("Home")) stops.push_back({"Home", nullptr, false});
    if (wanted("Drawer")) stops.push_back({"Drawer", [] { home::open_drawer(); }, true});
    if (wanted("Settings")) add_settings_pages();
    for (const auto& a : all_apps()) {
        if (!apps::installed(a) || std::string(a.name) == "Settings" || !wanted(a.name)) continue;
        std::string name = a.name;
        stops.push_back({name, [name] { apps::open_named(name); }});
    }
    lv_display_t* d = lv_display_get_default();
    lv_display_add_event_cb(d, on_render_start, LV_EVENT_RENDER_START, nullptr);
    lv_display_add_event_cb(d, on_render_ready, LV_EVENT_RENDER_READY, nullptr);
    lv_display_add_event_cb(d, on_invalidate, LV_EVENT_INVALIDATE_AREA, nullptr);
    lv_display_add_event_cb(d, on_refr_start, LV_EVENT_REFR_START, nullptr);
    lv_display_add_event_cb(d, on_refr_ready, LV_EVENT_REFR_READY, nullptr);
    at = 0;
    phase = 0;
    phase_at = lv_tick_get();
    logs::add("tour", "start: %u screens", (unsigned)stops.size());
    timer = lv_timer_create(tick, TICK_MS, nullptr);
}
