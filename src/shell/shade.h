#pragma once
// Notification shade: quick settings tiles, brightness and the notification list.
// Pulled down from the status bar; lives on lv_layer_top above every screen.
// Also shows the heads-up banner for new notifications.

#include "core/notify.h"

namespace shade {

void rebuild();  // (re)create with current theme colors, keeps the open state
void open();    // compact: one row of tiles, big notification list
void expand();  // all tiles + brightness (also: swipe down on the shade)
void close(bool animate = true);
void release_snapshot();  // free the kept pictures of the shade (low memory)
bool has_snapshot();      // something release_snapshot() would free
bool on_screen();  // open, opening, closing or being dragged
bool is_open();

// Finger-following pull from the status bar (dy = distance dragged down)
void drag_begin();
void drag_move(int dy);
void drag_end(int dy);

void banner(const notify::Item& item);

} // namespace shade
