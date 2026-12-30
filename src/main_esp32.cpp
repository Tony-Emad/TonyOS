// ESP32 entry point. LVGL and all of TonyOS run in one task on core 1;
// Wi-Fi and Bluetooth stay on core 0 (see sdkconfig.defaults). The hardware is
// set up here, on core 0, so its interrupts land there too: the RGB panel's
// bounce-buffer interrupt copies every frame out of PSRAM (42 times a second)
// and used to take that time from the UI on core 1.
#include "apps/apps.h"
#include "shell/os.h"
#include "hal/hal.h"
#include "hal/esp32/ui_queue.h"
#include "lvgl.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef TONYOS_PERF_AT_BOOT
uint32_t tonyos_loop_busy_us = 0, tonyos_loop_naps = 0, tonyos_loop_nap_ms = 0;
#endif

namespace {

constexpr uint32_t UI_STACK = 16 * 1024;

void ui_task(void*) {
    register_apps();
    os::start();
    while (true) {
#ifdef TONYOS_PERF_AT_BOOT
        uint32_t t0 = hal::micros();
#endif
        esp32::ui_queue_pump();  // posted work (BLE answers...) without waiting for a timer
        uint32_t next = lv_timer_handler();
#ifdef TONYOS_PERF_AT_BOOT
        uint32_t t1 = hal::micros();
        tonyos_loop_busy_us += t1 - t0;
        tonyos_loop_naps++;
        tonyos_loop_nap_ms += next < 1 ? 1 : next > 30 ? 30 : next;
#endif
        // Always yield a little (1 ms tick), but no more than needed while animating:
        // a fixed 5 ms nap cost frames at 30+ FPS
        // ui_wait also returns early when a background task posts work
        esp32::ui_wait(next < 1 ? 1 : next > 30 ? 30 : next);
    }
}

} // namespace

extern "C" void app_main() {
    lv_init();
    hal::init();  // display, touch, storage: their interrupts on this core (0)
    xTaskCreatePinnedToCore(ui_task, "ui", UI_STACK, nullptr, 5, nullptr, 1);
}
