#include "lvgl.h"
#include "hal/hal.h"
#include "hal/sim/sim.h"
#include "apps/apps.h"
#include "shell/os.h"

void sim_shots_start();  // shots_sim.cpp

int main() {
    lv_init();
    hal::init();
    sim::on_restart(os::start);
    register_apps();
    sim_shots_start();  // before start(): it may change settings for the run
    os::start();

    while (true) {
        uint32_t next = lv_timer_handler();
        hal::delay_ms(next < 5 ? next : 5);
    }
}
