# TonyOS — notes for Claude

See `AGENTS.md` for the full architecture, hardware, and build reference (including TonyX).

- Simulator: `make build` to compile, `make sim` to run. Hardware code lives behind `src/hal/hal.h`; apps and core never touch hardware directly.
- Layers, each including only those below it: `hal` → `core` (services, no drawing) → `ui` (theme, widgets) → `shell` (navigation, launcher, system pages, app manager, web/remote) → `apps`. Services that need a screen get a view from `shell/screens.cpp`; the shell opens apps by name, never by calling app code. Persistent values go through `settings::get/set`, not `hal::kv_*`.
- Board: ESP32-S3 4" 86-box, 480x480 ST7701S RGB + GT911 touch: **ESP32-4848S040C_I** (Guition / Sunton / AOKIN), pin map confirmed (`src/hal/esp32/board.h`). Flash with `make flash` (board shows up as `/dev/cu.usbserial-*`).
- TonyX macOS companion (`companion/TonyX/`): `swift test` and `scripts/build_app.sh`.
