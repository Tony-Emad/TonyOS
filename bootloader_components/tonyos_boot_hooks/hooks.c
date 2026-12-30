// Runs first thing in the second-stage bootloader, before the app is loaded.
// After a reset the backlight pin (GPIO 38, see src/hal/esp32/board.h) floats
// and the backlight comes on while the ST7701 gets no picture: the screen
// shows colored stripes until the app starts. Driving the pin low here keeps
// the screen dark from ~0.1 s after reset until the first real frame.
#include "esp_rom_gpio.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"

#define BACKLIGHT_GPIO 38

// Makes the linker keep this file (the hooks are weak symbols)
void bootloader_hooks_include(void) {}

void bootloader_before_init(void) {
    // GPIO 32-48 live in the "1" registers: bit (38 - 32). Plain register
    // writes: the bootloader build here has no GPIO driver headers.
    esp_rom_gpio_pad_select_gpio(BACKLIGHT_GPIO);
    REG_WRITE(GPIO_OUT1_W1TC_REG, 1u << (BACKLIGHT_GPIO - 32));    // level low
    REG_WRITE(GPIO_ENABLE1_W1TS_REG, 1u << (BACKLIGHT_GPIO - 32)); // output on
}
