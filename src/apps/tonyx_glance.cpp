// TonyX Glance: everything on one 480 x 480 screen, no scrolling.
//   header   Mac name, link light, the Mac's front app, clock
//   row 1    CPU ring + per-core bars | memory ring | battery, network, disk, uptime
//   row 2    CPU / memory history (2 minutes)
//   row 3    Claude and Codex: limit windows with bars and reset times, tokens / credits
//   row 4    running projects | top processes
// Numbers update in place every second; lists rebuild only when they change.
// Tapping a tile opens its detailed tab.
#include "apps/tonyx_ui.h"
#include "core/tonyx.h"
#include "core/settings.h"
#include "fonts/fonts.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <algorithm>
#include <ctime>
#include <memory>

using namespace tonyx_ui;

namespace tonyx_glance {

struct Glance {
    bool full = false;
    int w = 0;  // usable width
    std::function<void(int)> open_tab;
    lv_obj_t *dot = nullptr, *mac = nullptr, *front = nullptr, *clock = nullptr, *stale = nullptr;
    Ring cpu, mem;
    lv_obj_t* cores_box = nullptr;
    std::vector<lv_obj_t*> cores;
    lv_obj_t *mem_sub = nullptr, *bat = nullptr, *net_d = nullptr, *net_u = nullptr, *disk = nullptr, *up = nullptr;
    History hist;
    lv_obj_t *ai[2] = {}, *proj = nullptr, *procs = nullptr;
    uint32_t seen[tonyx::P_COUNT] = {};
    int ticks = 0;
    std::string front_key;  // what the front-app chip shows now
};

namespace {

// Tabs of tonyx_app.cpp
constexpr int TAB_SYSTEM = 1, TAB_AI = 2, TAB_PROJECTS = 3;

lv_obj_t* tile(lv_obj_t* parent, int w, int h, int tab, Glance* g) {
    auto& p = theme::p();
    lv_obj_t* t = ui::box(parent);
    lv_obj_set_size(t, w, h);
    lv_obj_set_style_bg_color(t, p.surface, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(t, p.surface2, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(t, p.outline, 0);
    lv_obj_set_style_border_opa(t, 120, 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_radius(t, 14, 0);
    lv_obj_set_style_pad_all(t, 8, 0);
    lv_obj_set_style_pad_row(t, 2, 0);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_clip_corner(t, false, 0);
    if (tab >= 0 && g->open_tab) {
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        auto fn = g->open_tab;
        ui::on_click(t, [fn, tab] { fn(tab); });
    }
    return t;
}

lv_obj_t* hrow(lv_obj_t* parent, int gap) {
    lv_obj_t* r = row(parent, gap);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_EVENT_BUBBLE);
    return r;
}

lv_obj_t* small(lv_obj_t* parent, const std::string& s, lv_color_t c) {
    lv_obj_t* l = text(parent, s, c, FONT_SMALL);
    lv_obj_add_flag(l, LV_OBJ_FLAG_EVENT_BUBBLE);
    return l;
}

// One line, cut with "..." (a long name would wrap and push the tile apart)
lv_obj_t* one_line(lv_obj_t* l) {
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_height(l, lv_font_get_line_height(FONT_SMALL));
    return l;
}

lv_obj_t* fill(lv_obj_t* parent) {
    lv_obj_t* f = ui::box(parent);
    lv_obj_set_flex_grow(f, 1);
    lv_obj_set_height(f, 1);
    return f;
}

// A stat line in the third tile: caption on the left, value on the right
lv_obj_t* stat(lv_obj_t* parent, const char* name) {
    lv_obj_t* r = hrow(parent, 4);
    lv_obj_t* c = caption(r, name);
    lv_obj_set_style_text_font(c, FONT_SMALL, 0);
    fill(r);
    return small(r, "--", theme::p().text);
}

void fill_ai(Glance& g) {
    auto& p = theme::p();
    const auto& list = tonyx::ai();
    long now = tonyx::mac_now();
    for (int i = 0; i < 2; i++) {
        lv_obj_t* t = g.ai[i];
        lv_obj_clean(t);
        // Claude first, then Codex, then whatever else
        const tonyx::AiProvider* a = nullptr;
        const char* want = i == 0 ? "claude" : "codex";
        for (const auto& x : list) if (x.id == want) a = &x;
        if (!a && i < (int)list.size()) a = &list[i];
        lv_obj_t* head = hrow(t, 4);
        text(head, a ? a->name : (i == 0 ? "Claude" : "Codex"), p.text, FONT_LABEL);
        fill(head);
        if (!a) {
            small(t, tonyx::link() == tonyx::Link::Ready ? "No data yet" : "Not connected", p.text_dim);
            continue;
        }
        if (!a->account.empty()) {
            // "Your Plus plan" -> "Plus"
            std::string acc = a->account;
            if (acc.rfind("Your ", 0) == 0) acc = acc.substr(5);
            if (acc.size() > 5 && acc.compare(acc.size() - 5, 5, " plan") == 0) acc.resize(acc.size() - 5);
            if (acc == "claude.ai subscription") acc = "Plan";
            chip(head, acc, a->show_left ? GREEN : CYAN);
        }
        int shown = 0;
        for (const auto& w : a->windows) {
            if (shown++ >= 2) break;
            lv_obj_t* r = hrow(t, 4);
            lv_obj_set_style_margin_top(r, 2, 0);
            one_line(small(r, w.label, p.text));
            fill(r);
            if (w.pct < 0) {
                small(r, w.estimated ? "calibrate" : "unavailable", p.text_dim);
                continue;
            }
            uint32_t c = level(w.pct);
            bool claude = a->id == "claude";
            // Claude's own colors: the session bar orange, the weekly one gray
            uint32_t bc = claude ? (shown == 1 ? CLAUDE : 0xA1A1AA) : GREEN;
            if (w.pct >= 85) bc = RED;
            small(r, (w.estimated ? "~" : "") + (a->show_left ? fmt("%.0f%% left", 100 - w.pct) : fmt("%.0f%%", w.pct)),
                  w.pct >= 85 ? lv_color_hex(RED) : p.text);
            lv_obj_t* b = hbar(t, bc, 5);
            lv_obj_add_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);
            set_bar(b, a->show_left ? 100 - w.pct : w.pct, bc);
            // "5:39 PM - in 2 h 14 min" (today) / "in 5 d 18 h" (later): when, and how long
            std::string when = w.reset_text;
            if (when.rfind("Resets at ", 0) == 0) when = when.substr(10);
            else when.clear();  // another day: the time left says more in this space
            long left = w.resets_at > 0 ? w.resets_at - now : -1;
            std::string rs = left > 0 ? (when.empty() ? "Resets in " : when + " - in ") + duration(left)
                                      : w.reset_text;
            if (!rs.empty()) one_line(small(t, rs, p.text_dim));
        }
        if (a->windows.empty() && a->tokens.known) {
            // No plan limits yet (the status line relay isn't on): the token breakdown instead
            auto kv = [&](const char* k, const std::string& v, uint32_t c) {
                lv_obj_t* r = hrow(t, 4);
                small(r, k, p.text_dim);
                fill(r);
                small(r, v, lv_color_hex(c));
            };
            kv("Last 5 hours", tokens(a->tokens.last5h), CYAN);
            kv("Input / output", tokens(a->tokens.input) + " / " + tokens(a->tokens.output), CYAN);
            kv("Cache read", tokens(a->tokens.cache_read), GRAY);
            // "...need Claude Code in a terminal" / "...turn on the relay": from the Mac
            bool term = a->message.find("terminal") != std::string::npos;
            one_line(small(t, term ? "Limits: run claude in a terminal" : "Limits: turn on the relay", lv_color_hex(AMBER)));
        } else if (a->windows.empty()) {
            small(t, "Limits unavailable", p.text_dim);
        }
        // Bottom line: tokens today (measured locally) or the extras (Codex credits)
        lv_obj_t* r = hrow(t, 4);
        lv_obj_set_style_margin_top(r, 2, 0);
        if (a->tokens.known) {
            small(r, "Today", p.text_dim);
            fill(r);
            small(r, tokens(a->tokens.today()) + " tok", lv_color_hex(VIOLET));
        } else if (!a->extras.empty()) {
            small(r, a->extras[0].first, p.text_dim);
            fill(r);
            small(r, a->extras[0].second, p.text);
        }
    }
}

void fill_projects(Glance& g) {
    auto& p = theme::p();
    lv_obj_clean(g.proj);
    const auto& list = tonyx::projects();
    int on = 0;
    for (const auto& x : list) on += x.state == "running";
    lv_obj_t* head = hrow(g.proj, 4);
    caption(head, "Projects");
    fill(head);
    if (!list.empty()) small(head, std::to_string(on) + "/" + std::to_string(list.size()), p.text_dim);
    if (list.empty()) {
        small(g.proj, "None registered", p.text_dim);
        return;
    }
    // Running and failed first
    std::vector<const tonyx::Project*> order;
    for (const auto& x : list) if (x.state != "stopped" && x.state != "idle") order.push_back(&x);
    for (const auto& x : list) if (x.state == "stopped" || x.state == "idle") order.push_back(&x);
    for (size_t i = 0; i < order.size() && i < 3; i++) {
        const auto& x = *order[i];
        lv_obj_t* r = hrow(g.proj, 6);
        dot(r, 7, x.state == "running" ? GREEN : x.state == "failed" ? RED : x.state == "starting" ? AMBER : GRAY);
        lv_obj_t* n = one_line(small(r, x.name, p.text));
        lv_obj_set_width(n, 0);
        lv_obj_set_flex_grow(n, 1);
        if (x.port > 0 && x.state == "running") small(r, ":" + std::to_string(x.port), p.text_dim);
        else if (x.state == "failed") small(r, "failed", lv_color_hex(RED));
    }
}

void fill_procs(Glance& g) {
    auto& p = theme::p();
    lv_obj_clean(g.procs);
    lv_obj_t* head = hrow(g.procs, 4);
    caption(head, "Top CPU");
    const auto& list = tonyx::top_cpu();
    if (list.empty()) {
        small(g.procs, "No data yet", p.text_dim);
        return;
    }
    for (size_t i = 0; i < list.size() && i < 3; i++) {
        lv_obj_t* r = hrow(g.procs, 6);
        // "com.apple.SafariPlatformSupport.Helper" -> "SafariPlatformSupport.Helper"
        std::string name = list[i].name;
        if (name.rfind("com.", 0) == 0 && name.find('.', 4) != std::string::npos) name = name.substr(name.find('.', 4) + 1);
        lv_obj_t* n = one_line(small(r, name, p.text));
        lv_obj_set_width(n, 0);
        lv_obj_set_flex_grow(n, 1);
        small(r, fmt("%.0f%%", list[i].cpu), lv_color_hex(level(list[i].cpu)));
    }
}

void build_cores(Glance& g) {
    lv_obj_clean(g.cores_box);
    g.cores.clear();
    size_t n = tonyx::has_system() ? std::min<size_t>(tonyx::system().cores.size(), 16) : 0;
    if (!n) return;
    int inner = (g.w - 16) / 3 - 16;
    int bw = std::max(3, (int)((inner - (int)(n - 1) * 2) / n));
    for (size_t i = 0; i < n; i++) {
        lv_obj_t* b = lv_bar_create(g.cores_box);
        lv_obj_set_size(b, bw, 14);
        lv_bar_set_range(b, 0, 100);
        lv_obj_set_style_bg_color(b, theme::p().surface3, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(b, 2, LV_PART_MAIN);
        lv_obj_set_style_radius(b, 2, LV_PART_INDICATOR);
        lv_obj_set_style_anim_duration(b, 400, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);
        g.cores.push_back(b);
    }
}

void fill_sys(Glance& g) {
    if (!tonyx::has_system()) return;
    const auto& s = tonyx::system();
    double cpu = s.cpu_x10 / 10.0;
    set_ring(g.cpu, cpu, s.cpu_x10 < 0 ? "--" : fmt("%.0f%%", cpu), "", level(cpu));
    if (g.cores.size() != std::min<size_t>(s.cores.size(), 16)) build_cores(g);
    for (size_t i = 0; i < g.cores.size(); i++) {
        if (lv_bar_get_value(g.cores[i]) != s.cores[i]) lv_bar_set_value(g.cores[i], s.cores[i], LV_ANIM_ON);
        set_bg(g.cores[i], level(s.cores[i]), LV_PART_INDICATOR);
    }
    double ram = s.mem_total_mb ? 100.0 * s.mem_used_mb / s.mem_total_mb : 0;
    uint32_t mc = s.pressure >= 2 ? RED : s.pressure == 1 ? AMBER : VIOLET;
    set_ring(g.mem, ram, fmt("%.0f%%", ram), "", mc);
    set_label(g.mem_sub, fmt("%.1f", s.mem_used_mb / 1024.0) + " / " + fmt("%.0f GB", s.mem_total_mb / 1024.0));
    std::string b = s.battery < 0 ? "AC" : std::to_string(s.battery) + "%" + (s.charging ? " +" : "");
    set_label(g.bat, b);
    lv_color_t bc = s.battery >= 0 && s.battery <= 15 && !s.on_ac ? lv_color_hex(RED) : theme::p().text;
    if (!lv_color_eq(lv_obj_get_style_text_color(g.bat, 0), bc)) lv_obj_set_style_text_color(g.bat, bc, 0);
    set_label(g.net_d, rate(s.net_down_bps));
    set_label(g.net_u, rate(s.net_up_bps));
    set_label(g.disk, s.disk_total_gb_x10 ? fmt("%.0f", s.disk_free_gb_x10 / 10.0) + " GB free" : "--");
    set_label(g.up, duration(s.uptime_s));

    set_history(g.hist);
}

void fill_header(Glance& g) {
    using tonyx::Link;
    auto& p = theme::p();
    Link l = tonyx::link();
    uint32_t c = l == Link::Ready ? (tonyx::stale() ? AMBER : GREEN) : l == Link::Off ? GRAY : l == Link::Unpaired ? AMBER : CYAN;
    set_bg(g.dot, c);
    std::string mac = tonyx::mac_name();
    std::string state = l == Link::Ready ? (mac.empty() ? "Mac" : mac)
                        : l == Link::Off ? (g.full ? "Off - tap here to turn on" : "TonyX is off")
                        : l == Link::Unpaired ? "Mac not paired"
                        : l == Link::Handshake ? "Connecting..." : "Waiting for your Mac";
    set_label(g.mac, state);
    const auto& ctx = tonyx::context();
    // The front-app chip: rebuilt only when it changes (was every second: a relayout of the header)
    std::string front = l == Link::Ready && !ctx.app.empty() ? ctx.app + (ctx.profile.empty() ? "0" : "1") : "";
    if (front != g.front_key) {
        g.front_key = front;
        lv_obj_clean(g.front);
        if (!front.empty()) chip(g.front, ctx.app, ctx.profile.empty() ? GRAY : VIOLET);
    }
    // Stale: the age replaces the clock's spot until updates come back
    bool st = l == Link::Ready && tonyx::stale() && tonyx::has_system();
    if (st) set_label(g.stale, "updated " + ago(tonyx::last_update_age_s()));
    lv_opa_t so = st ? LV_OPA_COVER : LV_OPA_TRANSP;
    if (lv_obj_get_style_opa(g.stale, 0) != so) lv_obj_set_style_opa(g.stale, so, 0);
    // The Mac's clock: right even before the panel has synced its own
    time_t t = tonyx::has_system() ? (time_t)tonyx::mac_now() : time(nullptr);
    tm lt;
    localtime_r(&t, &lt);
    char buf[16];
    if (settings::h24()) strftime(buf, sizeof buf, "%H:%M", &lt);
    else strftime(buf, sizeof buf, "%I:%M", &lt);
    set_label(g.clock, buf[0] == '0' && !settings::h24() ? buf + 1 : buf);
    (void)p;
}

} // namespace

std::shared_ptr<Glance> create(lv_obj_t* parent, bool full, int width, std::function<void(int)> open_tab,
                               std::function<void()> on_header) {
    auto& p = theme::p();
    auto g = std::make_shared<Glance>();
    g->full = full;
    g->w = width;
    g->open_tab = std::move(open_tab);
    const int gap = 6;
    int third = (width - 2 * gap) / 3;
    int half = (width - gap) / 2;

    // Header
    lv_obj_t* head = row(parent, 8);
    lv_obj_set_height(head, 26);
    if (on_header) {
        lv_obj_add_flag(head, LV_OBJ_FLAG_CLICKABLE);
        ui::on_click(head, on_header);
    }
    g->dot = dot(head, 9, GRAY);
    lv_obj_t* brand = text(head, "TONYX", lv_color_hex(CYAN), FONT_LABEL);
    lv_obj_set_style_text_letter_space(brand, 2, 0);
    g->mac = text(head, "", p.text_dim, FONT_SMALL);
    lv_label_set_long_mode(g->mac, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(g->mac, width / 2, 0);
    fill(head);
    g->front = ui::box(head);
    lv_obj_set_size(g->front, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    g->stale = text(head, "", lv_color_hex(AMBER), FONT_SMALL);
    g->clock = text(head, "--:--", p.text, FONT_LABEL);

    // Row 1: CPU, memory, stats
    lv_obj_t* r1 = row(parent, gap);
    lv_obj_t* tc = tile(r1, third, 128, TAB_SYSTEM, g.get());
    lv_obj_set_flex_align(tc, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    g->cpu = ring(tc, 96, "CPU", CYAN);
    lv_obj_add_flag(g->cpu.arc, LV_OBJ_FLAG_EVENT_BUBBLE);
    g->cores_box = row(tc, 2);
    lv_obj_set_flex_align(g->cores_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_height(g->cores_box, 14);
    lv_obj_add_flag(g->cores_box, LV_OBJ_FLAG_EVENT_BUBBLE);

    lv_obj_t* tm_ = tile(r1, third, 128, TAB_SYSTEM, g.get());
    lv_obj_set_flex_align(tm_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    g->mem = ring(tm_, 96, "Memory", VIOLET);
    lv_obj_add_flag(g->mem.arc, LV_OBJ_FLAG_EVENT_BUBBLE);
    g->mem_sub = small(tm_, " ", p.text_dim);

    lv_obj_t* ts = tile(r1, width - 2 * third - 2 * gap, 128, TAB_SYSTEM, g.get());
    lv_obj_set_style_pad_row(ts, 6, 0);
    lv_obj_set_flex_align(ts, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    g->bat = stat(ts, "Battery");
    g->net_d = stat(ts, "Down");
    g->net_u = stat(ts, "Up");
    g->disk = stat(ts, "Disk");
    g->up = stat(ts, "Uptime");

    // Row 2: history
    lv_obj_t* th = tile(parent, width, 64, TAB_SYSTEM, g.get());
    lv_obj_set_style_pad_all(th, 6, 0);
    lv_obj_set_style_pad_row(th, 3, 0);
    g->hist = history(th, 34, "Last 2 min");

    // Row 3: AI
    lv_obj_t* r3 = row(parent, gap);
    for (int i = 0; i < 2; i++) g->ai[i] = tile(r3, i == 0 ? half : width - half - gap, 146, TAB_AI, g.get());

    // Row 4: projects, processes
    lv_obj_t* r4 = row(parent, gap);
    g->proj = tile(r4, half, 76, TAB_PROJECTS, g.get());
    g->procs = tile(r4, width - half - gap, 76, TAB_SYSTEM, g.get());
    lv_obj_set_style_pad_ver(g->proj, 5, 0);
    lv_obj_set_style_pad_ver(g->procs, 5, 0);
    lv_obj_set_style_pad_row(g->proj, 0, 0);
    lv_obj_set_style_pad_row(g->procs, 0, 0);

    update(*g, true);
    return g;
}

void update(Glance& g, bool force) {
    using namespace tonyx;
    auto changed = [&](Part p) {
        uint32_t v = version(p);
        if (!force && g.seen[p] == v) return false;
        g.seen[p] = v;
        return true;
    };
    g.ticks++;
    fill_header(g);
    if (changed(P_SYS)) fill_sys(g);
    if (changed(P_AI) || force || g.ticks % 30 == 0) fill_ai(g);
    if (changed(P_PROJECTS)) fill_projects(g);
    if (changed(P_PROCS)) fill_procs(g);
    changed(P_LINK);
    changed(P_CTX);
}

} // namespace tonyx_glance
