#pragma once
// Simulator-only helpers (not part of the HAL).

#include <cstdint>
#include <functional>

namespace sim {

const uint16_t* frame();
// What hal::restart() does: main_sim restarts the OS in place (the HAL never calls up into it)
void on_restart(std::function<void()> fn);  // SCREEN_W x SCREEN_H RGB565, as LVGL drew it (before rotation)
// Runs `fn` on the UI thread a moment later (from any thread)
void post(std::function<void()> fn);

} // namespace sim
