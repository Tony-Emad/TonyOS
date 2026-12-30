#pragma once
// Pin map for the ESP32-S3 4" 86-box panel (Guition ESP32-4848S040C_I).
// Confirmed on the real board (display, touch, backlight). Fix pins here
// only; nothing else hard-codes them.

#include "driver/gpio.h"

namespace board {

// ST7701S RGB panel, 16-bit RGB565 bus
constexpr gpio_num_t LCD_DE = GPIO_NUM_18;
constexpr gpio_num_t LCD_VSYNC = GPIO_NUM_17;
constexpr gpio_num_t LCD_HSYNC = GPIO_NUM_16;
constexpr gpio_num_t LCD_PCLK = GPIO_NUM_21;
// D0..D15 = B0..B4, G0..G5, R0..R4
constexpr gpio_num_t LCD_DATA[16] = {
    GPIO_NUM_4,  GPIO_NUM_5,  GPIO_NUM_6,  GPIO_NUM_7,  GPIO_NUM_15,               // B
    GPIO_NUM_8,  GPIO_NUM_20, GPIO_NUM_3,  GPIO_NUM_46, GPIO_NUM_9, GPIO_NUM_10,   // G
    GPIO_NUM_11, GPIO_NUM_12, GPIO_NUM_13, GPIO_NUM_14, GPIO_NUM_0,                // R
};
// 12 MHz: ~42 frames/s. 16 MHz (~56/s) needs a third more PSRAM bandwidth
// for the scan-out: during Wi-Fi / TLS bursts (apps' auto-refresh), Bluetooth
// and full-screen frames (swipes) the bounce buffers weren't refilled in time,
// the panel lost sync and the whole picture jumped. The wallpaper shimmer that
// 16 MHz was raised for is handled by column inversion (st7701_init.c 0xC2).
constexpr uint32_t LCD_PCLK_HZ = 12 * 1000 * 1000;
constexpr int LCD_HSYNC_PULSE = 8, LCD_HSYNC_BACK = 50, LCD_HSYNC_FRONT = 10;
constexpr int LCD_VSYNC_PULSE = 8, LCD_VSYNC_BACK = 20, LCD_VSYNC_FRONT = 10;

// ST7701S command interface (3-wire SPI, only used during init; the SD card
// reuses SCK / SDA afterwards)
constexpr gpio_num_t LCD_SPI_CS = GPIO_NUM_39;
constexpr gpio_num_t LCD_SPI_SCK = GPIO_NUM_48;
constexpr gpio_num_t LCD_SPI_SDA = GPIO_NUM_47;

constexpr gpio_num_t BACKLIGHT = GPIO_NUM_38;

// GT911 touch (I2C)
constexpr gpio_num_t TOUCH_SDA = GPIO_NUM_19;
constexpr gpio_num_t TOUCH_SCL = GPIO_NUM_45;

// microSD (SPI)
constexpr gpio_num_t SD_CS = GPIO_NUM_42;
constexpr gpio_num_t SD_MOSI = GPIO_NUM_47;
constexpr gpio_num_t SD_SCK = GPIO_NUM_48;
constexpr gpio_num_t SD_MISO = GPIO_NUM_41;

// The C_I / 86-box board is the relay-wired variant. The speaker connector is
// present on the PCB, but its three 0-ohm links select either the relay pins
// or the NS4168 I2S amplifier. Never drive these pins as audio unless the
// links have been verified to select the amplifier.
#ifndef TONYOS_SPEAKER_BOARD
#define TONYOS_SPEAKER_BOARD 0
#endif

constexpr bool SPEAKER_AVAILABLE = TONYOS_SPEAKER_BOARD != 0;
constexpr gpio_num_t SPEAKER_BCLK = SPEAKER_AVAILABLE ? GPIO_NUM_1 : GPIO_NUM_NC;
constexpr gpio_num_t SPEAKER_LRCK = SPEAKER_AVAILABLE ? GPIO_NUM_2 : GPIO_NUM_NC;
constexpr gpio_num_t SPEAKER_DOUT = SPEAKER_AVAILABLE ? GPIO_NUM_40 : GPIO_NUM_NC;

// Device battery (optional, added by hand: 1S Li-ion / LiPo + TP4056 charger).
// BAT+ -> 100k -> BAT_ADC -> 100k -> GND, so the pin sees half the cell
// voltage. BAT_ADC must be an ADC1 pin (ADC2 doesn't work while Wi-Fi is on).
// BAT_CHARGING: the charger's CHRG output (open drain, low while charging);
// GPIO_NUM_NC when not wired (then the bolt never shows).
// No cell: the divider pulls the pin to 0 V. Nothing wired at all: the pin
// floats and reads noise. core/devbattery treats both as "no battery".
#if TONYOS_SPEAKER_BOARD
// The speaker variant uses GPIO 1/2 for I2S clocks, so it cannot also use the
// hand-added battery telemetry on those same pins.
constexpr gpio_num_t BAT_ADC = GPIO_NUM_NC;
constexpr gpio_num_t BAT_CHARGING = GPIO_NUM_NC;
#else
constexpr gpio_num_t BAT_ADC = GPIO_NUM_1;  // ADC1 channel 0
constexpr gpio_num_t BAT_CHARGING = GPIO_NUM_2;
#endif
constexpr float BAT_DIVIDER = 2.0f;  // (top + bottom) / bottom

} // namespace board
