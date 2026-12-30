// TonyX: a pocket monitor and remote for a Mac running TonyX
// Companion (docs/tonyx/). Five tabs: Home, System, AI usage, Projects,
// Developer, plus a settings page. All data comes from the tonyx:: service
// (core/tonyx), which keeps it while the app is closed; this file only draws.
// Home and System update their widgets in place every second; the list tabs
// rebuild when their data changes.
#include "apps/apps.h"
#include "apps/tonyx_ui.h"
#include "core/events.h"
#include "core/tonyx.h"
#include "core/settings.h"
#include "fonts/fonts.h"
#include "shell/os.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "config.h"
#include "shell/compose.h"

#include <algorithm>
#include <memory>

using namespace tonyx_ui;

namespace {

constexpr const char* APP = "TonyX";
constexpr int TABS = 5;
enum { TAB_HOME, TAB_SYSTEM, TAB_AI, TAB_PROJECTS, TAB_DEV };
constexpr const char* TAB_NAMES[TABS] = {"Home", "System", "AI", "Projects", "Dev"};
const char* const TAB_ICONS[TABS] = {ICON_HOME, ICON_MEMORY, ICON_SPEED, ICON_FOLDER, ICON_CODE};

int start_tab() {
    int t = settings::get_int(settings::key::tonyx_tab, 0);
    return t >= 0 && t < TABS ? t : 0;
}

struct State {
    int banner_tick = -1;  // st.ticks when the link banner was last rebuilt
    bool alive = true;
    int tab = 0;
    lv_obj_t* tab_btn[TABS] = {};
    lv_obj_t* lamp = nullptr;
    lv_obj_t* body = nullptr;
    lv_obj_t* banner = nullptr;   // link notice box at the top of every tab
    lv_obj_t* content = nullptr;  // the tab below it
    uint32_t seen[tonyx::P_COUNT] = {};
    lv_timer_t* timer = nullptr;
    int ticks = 0;
    std::shared_ptr<tonyx_glance::Glance> glance;  // the Home tab
    std::weak_ptr<State> self;

    // Home
    Ring cpu;
    lv_obj_t *ram_val = nullptr, *ram_bar = nullptr, *bat_val = nullptr, *bat_bar = nullptr;
    lv_obj_t *net_val = nullptr, *home_ai = nullptr, *home_proj = nullptr, *home_profile = nullptr;
    // System
    std::vector<lv_obj_t*> cores;
    History hist;
    lv_obj_t *mem_val = nullptr, *mem_sub = nullptr, *mem_bar = nullptr, *pressure = nullptr;
    lv_obj_t *bat_big = nullptr, *bat_sub = nullptr, *down = nullptr, *up = nullptr;
    lv_obj_t *disk_val = nullptr, *disk_bar = nullptr, *uptime = nullptr, *procs = nullptr;
};

void clear_widgets(State& st) {
    State fresh;
    fresh.alive = st.alive;
    fresh.tab = st.tab;
    std::copy(st.tab_btn, st.tab_btn + TABS, fresh.tab_btn);
    fresh.lamp = st.lamp;
    fresh.body = st.body;
    fresh.timer = st.timer;
    fresh.ticks = st.ticks;
    fresh.self = st.self;
    st = fresh;  // drops the old tab's glance too
}

uint32_t lamp_color() {
    switch (tonyx::link()) {
    case tonyx::Link::Ready: return tonyx::stale() ? AMBER : GREEN;
    case tonyx::Link::Off: return GRAY;
    case tonyx::Link::Unpaired: return AMBER;
    default: return CYAN;
    }
}

// ---------- System ----------

lv_obj_t* tile(lv_obj_t* parent, const char* title, lv_obj_t** big, lv_obj_t** sub) {
    lv_obj_t* c = panel(parent);
    lv_obj_set_width(c, 0);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_style_pad_row(c, 2, 0);
    caption(c, title);
    *big = text(c, "--", theme::p().text, FONT_TITLE);
    *sub = text(c, " ", theme::p().text_dim, FONT_SMALL);
    lv_label_set_long_mode(*sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(*sub, lv_pct(100));
    return c;
}

void build_system(State& st, lv_obj_t* c) {
    auto& p = theme::p();
    const auto& s = tonyx::system();

    lv_obj_t* hero = panel(c);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hero, 16, 0);
    st.cpu = ring(hero, 150, "CPU", CYAN);
    lv_obj_t* right = col(hero, 6);
    caption(right, "Per core");
    lv_obj_t* bars = row(right, 4);
    lv_obj_set_flex_flow(bars, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(bars, 6, 0);
    size_t n = s.cores.size();
    int h = n > 12 ? 36 : 56;
    for (size_t i = 0; i < n; i++) {
        lv_obj_t* b = lv_bar_create(bars);
        lv_obj_set_size(b, n > 12 ? 10 : 14, h);
        lv_bar_set_range(b, 0, 100);
        lv_obj_set_style_bg_color(b, p.surface3, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(b, 3, LV_PART_MAIN);
        lv_obj_set_style_radius(b, 3, LV_PART_INDICATOR);
        lv_obj_set_style_anim_duration(b, 400, 0);
        st.cores.push_back(b);
    }
    if (!n) text(right, "Waiting for data", p.text_dim, FONT_SMALL);

    // History: CPU columns, memory line
    lv_obj_t* ch = panel(c);
    st.hist = history(ch, 120, "Last 2 minutes");

    // Memory
    lv_obj_t* mem = panel(c);
    lv_obj_t* mh = row(mem, 10);
    caption(mh, "Memory");
    lv_obj_t* mfill = ui::box(mh);
    lv_obj_set_flex_grow(mfill, 1);
    st.pressure = ui::box(mh);
    lv_obj_set_size(st.pressure, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    st.mem_val = text(mem, "--", p.text, FONT_TITLE);
    st.mem_bar = hbar(mem, VIOLET, 8);
    st.mem_sub = text(mem, " ", p.text_dim, FONT_SMALL);

    lv_obj_t* r1 = row(c, 10);
    lv_obj_set_flex_align(r1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    tile(r1, "Battery", &st.bat_big, &st.bat_sub);
    lv_obj_t* net = tile(r1, "Network", &st.down, &st.up);
    (void)net;
    lv_obj_t* r2 = row(c, 10);
    lv_obj_set_flex_align(r2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t* disk_sub = nullptr;
    lv_obj_t* dt = tile(r2, "Disk", &st.disk_val, &disk_sub);
    lv_obj_delete(disk_sub);
    st.disk_bar = hbar(dt, CYAN, 6);
    lv_obj_t* up_sub = nullptr;
    tile(r2, "Uptime", &st.uptime, &up_sub);
    lv_label_set_text(up_sub, "since the last start");

    // Sensors: no supported public API on macOS
    if ((s.cpu_temp_x10 == INT32_MIN && s.gpu_temp_x10 == INT32_MIN && s.gpu_x10 < 0) || !tonyx::has_system()) {
        lv_obj_t* sens = panel(c);
        caption(sens, "Temperature and GPU");
        text(sens, "Unavailable: macOS has no supported way to read them, so TonyX for Mac doesn't guess.",
             p.text_dim, FONT_SMALL, true);
    }

    st.procs = panel(c);
}

void fill_system_sys(State& st) {
    if (!tonyx::has_system()) return;
    const auto& s = tonyx::system();
    double cpu = s.cpu_x10 / 10.0;
    set_ring(st.cpu, cpu, s.cpu_x10 < 0 ? "--" : fmt("%.0f%%", cpu), "", level(cpu));
    for (size_t i = 0; i < st.cores.size(); i++) {
        lv_bar_set_value(st.cores[i], s.cores[i], LV_ANIM_ON);
        lv_obj_set_style_bg_color(st.cores[i], lv_color_hex(level(s.cores[i])), LV_PART_INDICATOR);
    }
    set_history(st.hist);

    double ram = s.mem_total_mb ? 100.0 * s.mem_used_mb / s.mem_total_mb : 0;
    lv_label_set_text(st.mem_val, (memory(s.mem_used_mb) + " of " + memory(s.mem_total_mb)).c_str());
    set_bar(st.mem_bar, ram, s.pressure >= 2 ? RED : s.pressure == 1 ? AMBER : VIOLET);
    lv_label_set_text(st.mem_sub, (memory(s.mem_avail_mb) + " available").c_str());
    lv_obj_clean(st.pressure);
    if (s.pressure >= 0)
        chip(st.pressure, s.pressure == 0 ? "Normal pressure" : s.pressure == 1 ? "Warning" : "Critical",
             s.pressure == 0 ? GREEN : s.pressure == 1 ? AMBER : RED);

    if (s.battery < 0) {
        lv_label_set_text(st.bat_big, "--");
        lv_label_set_text(st.bat_sub, "No battery");
    } else {
        lv_label_set_text(st.bat_big, (std::to_string(s.battery) + "%").c_str());
        std::string sub = s.charging ? "Charging" : s.on_ac ? "Plugged in" : "On battery";
        if (s.battery_min > 0) sub += " - " + duration(s.battery_min * 60L) + (s.charging ? " to full" : " left");
        lv_label_set_text(st.bat_sub, sub.c_str());
    }
    lv_label_set_text(st.down, ("Down " + rate(s.net_down_bps)).c_str());
    lv_label_set_text(st.up, ("Up " + rate(s.net_up_bps)).c_str());
    if (s.disk_total_gb_x10) {
        lv_label_set_text(st.disk_val, (fmt("%.0f", s.disk_free_gb_x10 / 10.0) + " GB free").c_str());
        double used = 100.0 * (s.disk_total_gb_x10 - s.disk_free_gb_x10) / s.disk_total_gb_x10;
        set_bar(st.disk_bar, used, level(used));
    }
    lv_label_set_text(st.uptime, duration(s.uptime_s).c_str());
}

void proc_list(lv_obj_t* parent, const char* title, const std::vector<tonyx::Proc>& list, bool cpu) {
    auto& p = theme::p();
    caption(parent, title);
    if (list.empty()) {
        text(parent, "No data yet", p.text_dim, FONT_SMALL);
        return;
    }
    for (size_t i = 0; i < list.size() && i < 5; i++) {
        lv_obj_t* r = row(parent, 10);
        lv_obj_t* n = text(r, list[i].name, p.text, FONT_BODY);
        lv_obj_set_width(n, 0);
        lv_obj_set_flex_grow(n, 1);
        lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
        text(r, cpu ? fmt("%.1f%%", list[i].cpu) : memory(list[i].mem_mb),
             lv_color_hex(cpu ? level(list[i].cpu) : VIOLET), FONT_LABEL);
    }
}

void fill_procs(State& st) {
    lv_obj_clean(st.procs);
    proc_list(st.procs, "Top CPU", tonyx::top_cpu(), true);
    lv_obj_t* gap = ui::box(st.procs);
    lv_obj_set_size(gap, 1, 6);
    proc_list(st.procs, "Top memory", tonyx::top_mem(), false);
}

// ---------- Tabs ----------

void style_tabs(State& st) {
    auto& p = theme::p();
    for (int i = 0; i < TABS; i++) {
        bool on = i == st.tab;
        lv_obj_t* b = st.tab_btn[i];
        lv_obj_set_style_bg_color(b, on ? lv_color_hex(CYAN) : p.surface2, 0);
        lv_obj_set_style_bg_opa(b, on ? 46 : 0, 0);
        lv_color_t fg = on ? lv_color_hex(CYAN) : p.text_dim;
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), fg, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 1), fg, 0);
    }
}

void refresh(State& st);

void show_tab(State& st, int tab) {
    st.tab = tab;
    style_tabs(st);
    lv_obj_clean(st.body);
    clear_widgets(st);
    st.banner = ui::box(st.body);
    lv_obj_set_size(st.banner, lv_pct(100), LV_SIZE_CONTENT);
    st.content = ui::box(st.body);
    lv_obj_set_size(st.content, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(st.content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(st.content, 10, 0);
    if (tab == TAB_HOME) {
        lv_obj_update_layout(st.body);
        int w = lv_obj_get_content_width(st.body);
        std::weak_ptr<State> self = st.self;
        // A tapped tile is deleted by the tab change: switch on the next frame
        st.glance = tonyx_glance::create(st.content, false, w > 100 ? w : 440, [self](int t) {
            auto* job = new std::pair<std::weak_ptr<State>, int>(self, t);
            lv_async_call([](void* a) {
                std::unique_ptr<std::pair<std::weak_ptr<State>, int>> j((std::pair<std::weak_ptr<State>, int>*)a);
                if (auto sp = j->first.lock(); sp && sp->alive) show_tab(*sp, j->second);
            }, job);
        }, nullptr);
    }
    else if (tab == TAB_SYSTEM) build_system(st, st.content);
    lv_obj_t* scroller = lv_obj_get_parent(st.body);
    if (scroller) lv_obj_scroll_to_y(scroller, 0, LV_ANIM_OFF);
    refresh(st);
}

void refresh(State& st) {
    using namespace tonyx;
    auto changed = [&st](Part p) {
        uint32_t v = tonyx::version(p);
        if (st.seen[p] == v && v) return false;
        st.seen[p] = v ? v : 1;
        return true;
    };
    // Link change, else once every 5 s (was: every Mac update during that whole second)
    bool link = changed(P_LINK);
    if (link || (st.ticks % 5 == 0 && st.banner_tick != st.ticks)) {
        st.banner_tick = st.ticks;
        tonyx_ui::set_bg(st.lamp, lamp_color());
        lv_obj_clean(st.banner);
        lv_obj_t* b = link_banner(st.banner);
        lv_obj_set_style_margin_bottom(st.banner, b ? 10 : 0, 0);
        if (b) lv_obj_set_width(b, lv_pct(100));
    }
    switch (st.tab) {
    case TAB_HOME:
        if (st.glance) tonyx_glance::update(*st.glance, false);
        break;
    case TAB_SYSTEM:
        if (changed(P_SYS)) {
            // First data (or another Mac): the core bars are built for the real count
            if (tonyx::has_system() && st.cores.size() != tonyx::system().cores.size())
                return show_tab(st, TAB_SYSTEM);
            fill_system_sys(st);
        }
        if (changed(P_PROCS)) fill_procs(st);
        break;
    case TAB_AI:
        if (changed(P_AI) || st.ticks % 30 == 0) {
            lv_obj_clean(st.content);
            tonyx_pages::build_ai(st.content);
        }
        break;
    case TAB_PROJECTS:
        if (changed(P_PROJECTS)) {
            lv_obj_clean(st.content);
            tonyx_pages::build_projects(st.content);
        }
        break;
    case TAB_DEV: {
        bool a = changed(P_DEV), b = changed(P_CTX);
        if (a || b) {
            lv_obj_clean(st.content);
            tonyx_pages::build_dev(st.content);
        }
        break;
    }
    }
}

// ---------- Full screen ----------
// The Glance over the whole display (lv_layer_top).
// -1 = follow the setting, 0 / 1 = switched while open (kept through our own rebuild).
lv_obj_t* fs_root = nullptr;
int fs_mode = -1, fs_tab = -1;
bool fs_rebuilding = false;

void close_full() {
    lv_obj_t* r = fs_root;
    fs_root = nullptr;
    if (r) lv_obj_delete(r);
}

void rebuild_full(int mode, int tab) {
    fs_mode = mode;
    fs_tab = tab;
    fs_rebuilding = true;
    lv_async_call([](void*) {
        close_full();
        os::refresh();
    }, nullptr);
}

void build_full(lv_obj_t* page) {
    auto& p = theme::p();
    lv_obj_t* note = ui::label(page, "TonyX is showing in full screen.", p.text_dim, FONT_BODY);
    lv_obj_t* b = ui::button(page, ICON_FULLSCREEN "  Full screen", p.accent, [] { rebuild_full(1, -1); });
    lv_obj_set_width(b, lv_pct(100));
    ui::text_button(page, "Show tabs", [] { rebuild_full(0, -1); });
    close_full();
    lv_obj_t* root = ui::box(lv_layer_top());
    fs_root = root;
    ui::on_event(note, LV_EVENT_DELETE, [root](lv_event_t*) {  // app closed
        if (fs_root == root) close_full();
    });
    lv_obj_set_user_data(root, lv_obj_get_screen(page));  // only over this screen
    lv_obj_set_size(root, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(root, p.bg, 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(root, 8, 0);
    lv_obj_set_style_pad_row(root, 6, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_GESTURE_BUBBLE);  // no shade / back swipes underneath
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    ui::on_event(root, LV_EVENT_DELETE, [](lv_event_t* e) {
        if (fs_root == lv_event_get_target_obj(e)) fs_root = nullptr;
    });
    auto g = tonyx_glance::create(root, true, SCREEN_W - 16, [](int tab) { rebuild_full(0, tab); }, [] {
        if (!tonyx::enabled()) tonyx::set_enabled(true);  // "off - tap to turn on"
        else rebuild_full(0, -1);
    });
    events::bind(root, events::Event::TonyX, [g] { tonyx_glance::update(*g, false); });
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        auto& gp = *(std::shared_ptr<tonyx_glance::Glance>*)lv_timer_get_user_data(t);
        tonyx_glance::update(*gp, false);
        // Over another screen (lock screen, another app): hide the overlay
        if (fs_root) {
            bool mine = lv_screen_active() == (lv_obj_t*)lv_obj_get_user_data(fs_root);
            if (mine == lv_obj_has_flag(fs_root, LV_OBJ_FLAG_HIDDEN)) {
                if (mine) lv_obj_remove_flag(fs_root, LV_OBJ_FLAG_HIDDEN);
                else lv_obj_add_flag(fs_root, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }, 1000, new std::shared_ptr<tonyx_glance::Glance>(g));
    ui::on_event(root, LV_EVENT_DELETE, [t](lv_event_t*) {
        delete (std::shared_ptr<tonyx_glance::Glance>*)lv_timer_get_user_data(t);
        lv_timer_delete(t);
        tonyx::set_foreground(false);
    });
    tonyx::set_foreground(true);
}

void build_header(lv_obj_t* c, std::shared_ptr<State> st) {
    auto& p = theme::p();
    lv_obj_t* bar = row(c, 6);
    lv_obj_t* seg = row(bar, 2);
    lv_obj_set_width(seg, 0);
    lv_obj_set_flex_grow(seg, 1);
    lv_obj_set_style_bg_color(seg, p.surface, 0);
    lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(seg, theme::RADIUS_M, 0);
    lv_obj_set_style_pad_all(seg, 4, 0);
    for (int i = 0; i < TABS; i++) {
        lv_obj_t* b = ui::box(seg);
        lv_obj_set_width(b, 0);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_height(b, 54);
        lv_obj_set_style_radius(b, theme::RADIUS_S + 2, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(b, 0, 0);
        ui::label(b, TAB_ICONS[i], p.text_dim, FONT_ICON);
        ui::label(b, TAB_NAMES[i], p.text_dim, FONT_SMALL);
        st->tab_btn[i] = b;
        ui::on_click(b, [st, i] {
            if (st->tab != i) show_tab(*st, i);
        });
    }
    lv_obj_t* side = col(bar, 6);
    lv_obj_set_width(side, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(side, 0);
    lv_obj_set_flex_align(side, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    icon_button(side, ICON_FULLSCREEN, 0, [] { rebuild_full(1, -1); }, 44);
    icon_button(side, ICON_TUNE, 0, [] { os::push("TonyX settings", tonyx_app::build_settings); }, 44);
    st->lamp = dot(side, 10, lamp_color());
}

} // namespace

void tonyx_app::build(lv_obj_t* c) {
    // The app is the link's reason to exist: opening it turns the link on,
    // unless the user switched it off in its settings
    if (!tonyx::enabled() && settings::get(settings::key::tonyx, "").empty()) tonyx::set_enabled(true);
    if (!fs_rebuilding) fs_mode = -1, fs_tab = -1;  // opened fresh: follow the setting
    fs_rebuilding = false;
    bool full = fs_mode == -1 ? settings::get_int(settings::key::tonyx_full, 1) != 0 : fs_mode == 1;
    if (full) return build_full(c);
    auto st = std::make_shared<State>();
    st->self = st;
    build_header(c, st);
    st->body = ui::box(c);
    lv_obj_set_size(st->body, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(st->body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_margin_top(st->body, 4, 0);

    tonyx::set_foreground(true);
    events::bind(st->body, events::Event::TonyX, [st] {
        if (st->alive) refresh(*st);
    });
    // 1 s: countdowns, stale badge, keeping the screen on
    st->timer = lv_timer_create([](lv_timer_t* t) {
        auto& sp = *(std::shared_ptr<State>*)lv_timer_get_user_data(t);
        sp->ticks++;
        if (sp->ticks % 5 == 0 || sp->ticks % 30 == 0) refresh(*sp);
    }, 1000, new std::shared_ptr<State>(st));
    ui::on_event(st->lamp, LV_EVENT_DELETE, [st](lv_event_t*) {
        st->alive = false;
        tonyx::set_foreground(false);
        auto* held = (std::shared_ptr<State>*)lv_timer_get_user_data(st->timer);
        lv_timer_delete(st->timer);
        delete held;
    });
    show_tab(*st, fs_tab >= 0 ? fs_tab : start_tab());
    fs_tab = -1;
}

// ---------- Settings ----------

namespace {
constexpr int IV[] = {1000, 2000, 5000};
int iv_index() {
    int v = settings::get_int(settings::key::tonyx_iv, 1000);
    return v >= 5000 ? 2 : v >= 2000 ? 1 : 0;
}
const char* link_text() {
    switch (tonyx::link()) {
    case tonyx::Link::Off: return "Off";
    case tonyx::Link::Waiting: return "Waiting for the Mac";
    case tonyx::Link::Handshake: return "Connecting";
    case tonyx::Link::Unpaired: return "Connected, not paired";
    case tonyx::Link::Ready: return tonyx::stale() ? "Connected, no updates" : "Connected";
    }
    return "";
}
} // namespace

void tonyx_app::build_settings(lv_obj_t* c) {
    auto& p = theme::p();
    lv_obj_t* card = ui::card(c, "Connection");
    ui::row_switch(card, ICON_BLUETOOTH, "TonyX", tonyx::enabled(), [](bool on) {
        tonyx::set_enabled(on);
        lv_async_call([](void*) { os::refresh(); }, nullptr);
    }, "Visible to your Mac as \"TonyX\"");
    lv_obj_t* status = ui::row_value(card, ICON_SYNC, "Status", link_text());
    events::bind(status, events::Event::TonyX, [status] { lv_label_set_text(status, link_text()); });
    std::string mac = tonyx::paired() ? tonyx::mac_name() : "None";
    ui::row_value(card, ICON_DEVICES, "Paired Mac", mac.empty() ? "Mac" : mac.c_str());
    if (tonyx::paired()) {
        lv_obj_t* r = ui::row_nav(card, ICON_DELETE, "Forget this Mac", [] {
            ui::confirm("Forget this Mac?", "It loses access until you pair it again.", [] {
                tonyx::forget();
                os::refresh();
            });
        });
        (void)r;
    }

    card = ui::card(c, "Updates");
    ui::row_dropdown(card, ICON_TIMER, "While open", "Every second\nEvery 2 s\nEvery 5 s", iv_index(),
                     [](int i) { settings::set_int(settings::key::tonyx_iv, IV[i]); tonyx::set_foreground(true); });
    ui::row_dropdown(card, ICON_WARNING, "AI usage warnings", "Off\nAt 95%\nAt 85% and 95%\nAt 70%, 85% and 95%",
                     settings::get_int(settings::key::tonyx_warn, 3),
                     [](int i) { settings::set_int(settings::key::tonyx_warn, i); });

    card = ui::card(c, "Display");
    ui::row_switch(card, ICON_BRIGHTNESS_AUTO, "Keep screen on", settings::get_int(settings::key::tonyx_awake, 1) != 0,
                   [](bool on) { settings::set_int(settings::key::tonyx_awake, on); os::power_settings_changed(); },
                   "Keep TonyX visible; turn it off to let the normal screen timeout save battery");
    ui::row_switch(card, ICON_FULLSCREEN, "Full-screen Glance", settings::get_int(settings::key::tonyx_full, 1) != 0,
                   [](bool on) { settings::set_int(settings::key::tonyx_full, on); fs_mode = -1; },
                   "Everything on one screen; tap the top bar for tabs");
    ui::row_switch(card, ICON_APPS, "Smart app profiles", settings::get_int(settings::key::tonyx_profiles, 1) != 0,
                   [](bool on) { settings::set_int(settings::key::tonyx_profiles, on); },
                   "Home follows the app in front on the Mac");
    ui::row_dropdown(card, ICON_HOME, "Opens on", "Home\nSystem\nAI usage\nProjects\nDeveloper", start_tab(),
                     [](int i) { settings::set_int(settings::key::tonyx_tab, i); });
    ui::row_switch(card, ICON_RESTART_ALT, "Open at start-up", settings::get(settings::key::autostart, "") == APP,
                   [](bool on) { settings::set(settings::key::autostart, on ? APP : ""); });

    lv_obj_t* hint = ui::label(c,
        "To pair: install TonyX for Mac on the Mac, turn TonyX on here, then choose "
        "\"TonyX\" in the Companion's menu. Type the 6-digit code this screen shows into the Mac, "
        "then allow the Mac here. Its key stays on this device and is never backed up.",
        p.text_dim, FONT_SMALL);
    lv_obj_set_width(hint, lv_pct(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
}

void tonyx_app::clear() {
    tonyx::forget();
    for (const char* k : {settings::key::tonyx_iv, settings::key::tonyx_warn, settings::key::tonyx_tab,
                          settings::key::tonyx_awake, settings::key::tonyx_profiles, settings::key::tonyx_full})
        settings::set(k, "");
    if (settings::get(settings::key::autostart, "") == APP) settings::set(settings::key::autostart, "");
}
