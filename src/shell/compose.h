#pragma once
// Motion drawn without LVGL (hal::compose): page slides and the shade move
// two full-screen pictures, which DMA writes straight into the frame buffer
// (~19 ms a frame, LVGL needed ~31). While a session runs, LVGL draws nothing
// (its frames would alternate with these: the page shook); the widgets on
// lv_layer_top (status bar, home bar) are blended on top as pictures.

#include "hal/hal.h"
#include "lvgl.h"

#include <vector>

namespace compose {

struct Session {
    bool on = false;
    std::vector<lv_draw_buf_t*> pics;      // the layer_top widgets as pictures
    std::vector<hal::Overlay> overlays;
};

// The full-screen view `scr` put on lv_layer_top over itself (TonyX:
// an opaque widget covering the display, its user data = its screen), if it
// shows now. It hides the screen, the status bar and the home bar.
lv_obj_t* cover_of(lv_obj_t* scr);

// A full-screen RGB565 picture hal::compose can read
bool usable(const lv_draw_buf_t* pic);
// Starts drawing without LVGL. overlays: blend the layer_top widgets (not
// when the pictures already show them). False (nothing changed) when the
// board can't, or a layer_top widget is too big to blend every frame.
bool begin(Session& s, bool overlays = true);
// One frame; on failure the session ends (LVGL draws again). Sprites go over
// the spans, the overlays over everything; only rows y_from..y_to-1 are drawn.
void frame(Session& s, const hal::Span* spans, int n, const hal::SpriteAt* sprites = nullptr, int n_sprites = 0,
           int y_from = 0, int y_to = -1);
// LVGL draws again (everything: its idea of the panel is stale)
void end(Session& s);

// Scrolling `scroller` (full width, scrolls vertically) copies what is on the
// panel up or down (hal::scroll_shift) and LVGL draws only the rows that came
// into view, plus whatever doesn't move with it (scrollbar, home bar, widgets
// over it). A page with every row redrawn scrolled at 11-17 FPS on the board.
// One scroller at a time (the page on screen, or a full-screen overlay over
// it: when that goes, the page's scroller takes over again).
void fast_scroll(lv_obj_t* scroller);
void fast_scroll_report();  // measuring builds: how often it worked (log)

} // namespace compose
