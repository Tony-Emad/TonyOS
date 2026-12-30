#pragma once
// Shared pieces of the games (apps/games.cpp): saved
// best scores / finished levels, the board box and the level bar.

#include "lvgl.h"

#include <functional>
#include <string>

namespace gamekit {

std::string best_key(const char* game);  // "best_<game>" in settings
int best(const char* game);
void save_best(const char* game, int score);  // keeps the higher one

// A square (or `w` x `h`) board in the page: takes its own swipes and drags
// (no page scroll, no swipe back).
lv_obj_t* board_box(lv_obj_t* content, int size);
lv_dir_t swipe();  // the active gesture's direction

// Levels: best_<game> is the number finished, the next one is unlocked
int unlocked(const char* game, int count);
struct LevelBar {
    lv_obj_t* prev;
    lv_obj_t* info;
    lv_obj_t* next;
};
// "<  Level 3/10 - ...  >  restart" above the board. `step` gets -1 / +1.
LevelBar level_bar(lv_obj_t* content, std::function<void(int)> step, std::function<void()> restart);
void bar_update(const LevelBar& bar, const char* game, int level, int count);

} // namespace gamekit
