// Simulator Bluetooth LE scan: made-up devices.
#include "hal/hal.h"
#include "lvgl.h"

void hal::ble_scan(std::function<void(std::vector<BleFound>)> done) {
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        auto* fn = (std::function<void(std::vector<BleFound>)>*)lv_timer_get_user_data(t);
        (*fn)({{"Headphones", "AA:BB:CC:00:00:01", -58, {}}, {"Keyboard", "AA:BB:CC:00:00:02", -74, {"0x1812"}}});
        delete fn;
    }, 1500, new std::function<void(std::vector<BleFound>)>(std::move(done)));
    lv_timer_set_repeat_count(t, 1);
}
