# Hardware

TonyOS runs on the **ESP32-4848S040**, a 4" ESP32-S3 touch panel in an 86 mm wall-box format. It is sold under the Guition and Sunton names, among others. TonyOS is developed on the `ESP32-4848S040C_I` version.

## Specifications

| Part | Details |
|---|---|
| Chip | ESP32-S3, dual core, Wi-Fi and Bluetooth LE (no Bluetooth Classic) |
| Flash | 16 MB |
| PSRAM | 8 MB, octal |
| Screen | 4" IPS, 480x480, ST7701S over RGB565 |
| Touch | GT911, capacitive, I2C |
| USB | USB-C through a CH340 serial chip |
| Storage | microSD slot (SPI) |
| Audio / relays | NS4168 amplifier or relays: 0-ohm links on the board choose one |

## Where to find it

Search for **ESP32-4848S040** or **ESP32-4848S040C_I** on AliExpress, Temu, Amazon or eBay. Check for **ESP32-S3, 480x480, 16 MB flash, 8 MB PSRAM and capacitive touch** before you buy.

- **Store name of the development board:** AOKIN ESP32-S3 Development Board Wifi BT 10.16 cm IPS Touch Screen for Arduino LVGL IOT ESP32 86 Box Central Control
- [The listing on Temu](https://www.temu.com/goods.html?goods_id=605957287445922) the development board was bought from
- [Example listing on AliExpress](https://www.aliexpress.us/item/3256813381040386.html)
- [ESPHome device page](https://devices.esphome.io/devices/guition-esp32-s3-4848s040): photos and pins
- [Board overview by atomic14](https://www.atomic14.com/esp32/boards/guition-4848s040/)

These links are not affiliated with TonyOS. Sellers change listings and revisions, so compare the specifications.

## Pins

The source of truth is [`src/hal/esp32/board.h`](../src/hal/esp32/board.h).

| Function | GPIO |
|---|---|
| RGB sync: DE / VSYNC / HSYNC / PCLK | 18 / 17 / 16 / 21 |
| Blue, 5 bits | 4, 5, 6, 7, 15 |
| Green, 6 bits | 8, 20, 3, 46, 9, 10 |
| Red, 5 bits | 11, 12, 13, 14, 0 |
| Screen setup SPI: CS / SCK / SDA | 39 / 48 / 47 |
| Backlight | 38 |
| Touch I2C: SDA / SCL | 19 / 45 |
| microSD: CS / MOSI / SCK / MISO | 42 / 47 / 48 / 41 |
| Relays or speaker (BCLK / LRCK / DOUT) | 1 / 2 / 40 |
| Battery reading / charging signal (optional) | 1 / 2 |

GPIO 1 and 2 are shared. Use them for the battery **or** for the relays / speaker, never both.

## Optional battery

A 1S Li-ion or LiPo cell with a TP4056 charger. To show the battery level, wire a divider:

```
BAT+ -- 100k --+-- 100k -- GND
               |
             GPIO 1
```

Connect the charger's `CHRG` output to GPIO 2 to show the charging icon. Never connect the cell to a GPIO without the divider: a full cell is 4.2 V and the pin takes 3.3 V at most.

## Speaker

The speaker works only when the 0-ohm links select the amplifier. If they do, build with `pio run -e speaker`. If you aren't sure, use the normal build.
