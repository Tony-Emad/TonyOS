# AGENTS.md — TonyOS & TonyX Guide for AI Agents

This file provides repository architecture, hardware specifications, build commands, and coding rules for AI coding agents (Codex, Claude Code, Cursor, Copilot, Antigravity, etc.).

## Project Overview

- **TonyOS** is a touch operating system for the **ESP32-S3 4" 480×480 86-box smart panel** (`ESP32-4848S040` / `ESP32-4848S040C_I`, also sold as **Guition**, **Sunton**, and **AOKIN ESP32-S3 Development Board Wifi BT 10.16 cm IPS Touch Screen for Arduino LVGL IOT ESP32 86 Box Central Control**), built with **ESP-IDF 5.3** (via PlatformIO) and **LVGL 9.2.2** in C++17.
- **TonyX** (`companion/TonyX/`) is a native macOS 14+ Swift menu-bar companion app that connects to TonyOS over encrypted Bluetooth LE to display live Mac stats, Claude Code & Codex usage/limits, local dev servers/projects, and remote controls.
- **Simulator** (`src/hal/sim/`) compiles and runs the exact same TonyOS UI/core/apps natively on macOS using SDL2 + CMake, and TonyX can connect to it without physical hardware.

## Target Hardware

- **Board models / aliases:** `ESP32-4848S040`, `ESP32-4848S040C_I`, `ESP32-S3-4848S040`, Guition 4" 480×480, Sunton 4" 480×480, AOKIN ESP32-S3 4" (10.16 cm) 86-Box Central Control.
- **MCU:** ESP32-S3 (N16R8: 16 MB QIO Flash, 8 MB OPI PSRAM, Wi-Fi + BLE).
- **Display:** 4.0" IPS 480×480 RGB565, ST7701S controller (12 MHz PCLK).
- **Touch:** GT911 capacitive touch over I2C (SDA=19, SCL=45).
- **Pin map source of truth:** `src/hal/esp32/board.h` and `docs/HARDWARE.md`. Never hard-code GPIO pins outside `src/hal/esp32/board.h`.

## Architecture & Strict Layering Rules

Each layer may only include headers from layers below it:

1. `src/hal/` — Hardware Abstraction Layer (`hal.h`, `esp32/`, `sim/`). Only this layer touches ESP-IDF, SDL2, GPIOs, or display/touch drivers.
2. `src/core/` — Services (`settings`, `network`, `update`, `notify`, `alarm`, `tonyx`, `tonyx_proto`, `logs`, etc.). No LVGL drawing here.
3. `src/ui/` — Shared theme, palette, and reusable widgets (`theme.h`, `ui.h`, `emoji.h`).
4. `src/shell/` — Navigation, lock screen, home launcher, notification shade, app manager, web panel (`web.h`), and BLE remote (`remote.h`).
5. `src/apps/` — Individual apps registered in `src/apps/registry.cpp` and declared in `src/apps/apps.h`.

Additional rules:
- Services that need a screen get a view from `src/shell/screens.cpp`; the shell opens apps by name, never by calling app internals directly.
- Persistent configuration must go through `settings::get` / `settings::set`, not `hal::kv_*` directly.
- Only the currently open app page exists in memory; do not retain dangling LVGL widget pointers and always clean up timers on `LV_EVENT_DELETE`.

## Build, Run, and Test Commands

### macOS Simulator (fast iteration)
```sh
make build        # Compile simulator (CMake + SDL2)
make sim          # Build and run simulator
make shots        # Generate screenshots of main screens into shots/
make clean        # Remove build/
```

### ESP32-S3 Board Firmware
```sh
pio run -e board          # Build board firmware (also creates firmware.bin.gz)
pio run -e speaker        # Build for speaker-wired board (NS4168 0-ohm links only)
make flash                # Build, flash over USB (/dev/cu.usbserial-*), open monitor
tools/flash.sh --erase    # Full erase + flash
make monitor              # Serial log only (115200 baud)
```

### TonyX macOS Companion (Swift 5.9+, macOS 14+)
```sh
cd companion/TonyX
swift test                # Run protocol unit tests
swift build               # Debug build
scripts/build_app.sh      # Build TonyX.app bundle
```

### Publishing OTA Updates
1. Bump `OS_VERSION` in `src/config.h`.
2. Run `make ota-release NOTES="What changed"` (updates `ota/ota.json` and `ota/tonyos.bin.gz`).
3. Commit and push `ota/`.

## Key Documentation

- `README.md` — Full overview, features, flashing, simulator, TonyX, and API guide.
- `docs/HARDWARE.md` — Complete board specs, store links, pinout, optional 1S battery divider wiring, and speaker variant notes.
- `docs/tonyx/README.md` — TonyX setup, BLE pairing, Claude Code / Codex usage tracking, and project config.
- `docs/tonyx/ARCHITECTURE.md` — Security model, Keychain/NVS keys, and command signing.
- `docs/tonyx/PROTOCOL.md` — BLE GATT wire protocol specification.
- `src/shell/web.h` — HTTP API endpoints and authentication rules.
