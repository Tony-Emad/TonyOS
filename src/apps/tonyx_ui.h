#pragma once
// TonyX look: graphite panels with cyan, violet and amber signals.
// Shared by tonyx_app.cpp (shell, Home, System, settings) and
// tonyx_pages.cpp (AI usage, Projects, Developer).

#include "core/tonyx.h"
#include "lvgl.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace tonyx_ui {

// Signals
constexpr uint32_t CYAN = 0x22D3EE, VIOLET = 0xA78BFA, AMBER = 0xF5B544;
constexpr uint32_t GREEN = 0x34D399, RED = 0xF87171, GRAY = 0x8E8E93;
constexpr uint32_t CLAUDE = 0xD97757;  // Claude's own usage bar color

uint32_t level(double pct);  // cyan under 70 %, amber under 85 %, red above

// Layout
lv_obj_t* panel(lv_obj_t* parent);                 // card with free layout (column)
lv_obj_t* row(lv_obj_t* parent, int gap = 8);      // flex row, full width
lv_obj_t* col(lv_obj_t* parent, int gap = 4);      // flex column, grows in a row
lv_obj_t* caption(lv_obj_t* parent, const char* text);  // small spaced capitals
lv_obj_t* text(lv_obj_t* parent, const std::string& s, lv_color_t color, const lv_font_t* font, bool wrap = false);
// One line, cut with "..." only when wider than max_w. (A content-sized label
// with LV_LABEL_LONG_DOT shrinks to just "...", so the width is set here.)
void cut_at(lv_obj_t* label, int32_t max_w);
lv_obj_t* dot(lv_obj_t* parent, int size, uint32_t color);
lv_obj_t* chip(lv_obj_t* parent, const std::string& s, uint32_t color);  // tinted pill
lv_obj_t* hbar(lv_obj_t* parent, uint32_t color, int height = 8);       // 0..1000, animated
void set_bar(lv_obj_t* bar, double pct, uint32_t color);
// Change only when different: setting the same text or color still redraws it
// (and a style change re-checks the layout), which kept the Glance redrawing
void set_label(lv_obj_t* label, const std::string& s);
void set_bg(lv_obj_t* obj, uint32_t color, lv_part_t part = LV_PART_MAIN);
lv_obj_t* icon_button(lv_obj_t* parent, const char* icon, uint32_t color, std::function<void()> fn, int size = 48);
lv_obj_t* action(lv_obj_t* parent, const char* text, uint32_t color, std::function<void()> fn, bool filled = false);
void enable(lv_obj_t* button, bool on);

// Ring gauge (270 degrees), value animated
struct Ring {
    lv_obj_t *arc = nullptr, *value = nullptr, *sub = nullptr;
};
Ring ring(lv_obj_t* parent, int size, const char* title, uint32_t color);
void set_ring(Ring& r, double pct, const std::string& value, const std::string& sub, uint32_t color);

// CPU / memory history: CPU as dense columns, memory as a line over them,
// faint 25 / 50 / 75 % guides, a legend with the values now
struct History {
    lv_obj_t *cpu = nullptr, *ram = nullptr, *cpu_now = nullptr, *ram_now = nullptr;
    lv_chart_series_t *s_cpu = nullptr, *s_ram = nullptr;
};
History history(lv_obj_t* parent, int chart_h, const char* title);
void set_history(History& h);

// Formatting
std::string fmt(const char* f, double v);
std::string rate(uint32_t bytes_per_s);   // "1.2 MB/s"
std::string memory(long mb);              // "812 MB", "12.4 GB"
std::string duration(long s);             // "3 d 4 h", "2 h 14 min", "5 min", "40 s"
std::string ago(long s);                  // "just now", "5 min ago"
std::string countdown(long until, long now);  // "in 2 h 14 min", "now"
std::string tokens(long n);                   // "1.2K", "3.5M"

// A short message over the page that fades out (command results)
void toast(const std::string& s, bool ok);
// Shows a command's outcome as a toast
void report(const std::string& what, const std::string& status, const std::string& error);

// The link banner each tab shows when the Mac isn't streaming (nullptr when fine)
lv_obj_t* link_banner(lv_obj_t* parent);

} // namespace tonyx_ui

namespace tonyx_glance {
struct Glance;
// Everything on one screen. `width`: usable width; `open_tab(tab)` when a tile is
// tapped; `on_header` when the header is tapped (nullptr: not tappable).
std::shared_ptr<Glance> create(lv_obj_t* parent, bool full, int width, std::function<void(int)> open_tab,
                               std::function<void()> on_header);
void update(Glance& g, bool force);  // every second and on tonyx:: changes
}

namespace tonyx_pages {
void build_ai(lv_obj_t* pg);
void build_projects(lv_obj_t* pg);
void build_dev(lv_obj_t* pg);
// Home's smart profile card for the Mac's front app (nothing when off / unknown)
void build_profile(lv_obj_t* parent);
void build_media(lv_obj_t* parent);
}
