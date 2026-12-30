#pragma once
// Hands work from background tasks (HTTP, OTA, Wi-Fi) to the UI task.

#include <cstdint>
#include <functional>

namespace esp32 {

void ui_queue_start();  // on the UI task, before the first post
void post_to_ui(std::function<void()> fn);  // any task: also wakes the UI task
// UI task loop: run what's queued now, then sleep until `ms` passed or
// something is posted. Replies (over BLE) used to wait for a 50 ms
// timer plus the loop's nap, which slowed every request-answer round trip.
void ui_queue_pump();
void ui_wait(uint32_t ms);

} // namespace esp32
