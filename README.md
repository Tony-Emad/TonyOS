<p align="center"><img src="assets/logo.png" width="160" alt="TonyOS logo"></p>
<h1 align="center">TonyOS</h1>
<p align="center">A touch operating system for the <b>ESP32-S3 4" smart panel</b> (480×480), built with <a href="https://lvgl.io">LVGL</a>.<br>
It comes with <b>TonyX</b>, a Mac app that turns the panel into a monitor and remote for your Mac.</p>

<p align="center">
  <img src="docs/images/lock.png" width="24%" alt="Lock screen">
  <img src="docs/images/home.png" width="24%" alt="Home screen">
  <img src="docs/images/quick-settings.png" width="24%" alt="Quick settings">
  <img src="docs/images/tonyx-glance.png" width="24%" alt="TonyX Glance">
</p>

You don't need the hardware to try it: the same code runs in a **simulator** on macOS. All screenshots here come from the simulator, and the Mac data in them is made up.

- [Features](#features)
- [Hardware](#hardware)
- [Run the simulator](#run-the-simulator-macos)
- [Run on the board](#run-on-the-board)
- [TonyX for Mac](#tonyx-for-mac)
- [Web panel, API and Bluetooth remote](#web-panel-api-and-bluetooth-remote)
- [Project structure](#project-structure)
- [Write an app](#write-an-app)

## Features

- **Shell:** lock screen, home pages with a dock, app library, notification shade, quick settings, back gesture.
- **Look:** light, dark and auto themes, 8 wallpapers or your own picture, accent colors, two icon styles.
- **Security:** PIN or pattern lock, a password for the web panel.
- **Connections:** Wi-Fi, web panel, HTTP API, Bluetooth LE remote, TonyX for Mac.
- **Updates:** over Wi-Fi, from the web panel, from the SD card or by USB. If a new version doesn't start, the board goes back to the old one.
- **Power:** auto sleep, battery saver, optional Li-ion battery reading.
- **Apps:** TonyX, Clock with alarms, Photos, To-Do, Quotes, Files, Settings, Snake, 2048, Tic-Tac-Toe, Breakout, Unblock.

| App library | Style | Clock | Light theme |
|---|---|---|---|
| ![App library](docs/images/app-library.png) | ![Wallpaper and style](docs/images/style.png) | ![Clock](docs/images/clock.png) | ![Light home screen](docs/images/home-light.png) |

| Pattern lock | Quotes | Unblock | Breakout |
|---|---|---|---|
| ![Pattern lock](docs/images/pattern-lock.png) | ![Quotes](docs/images/quotes.png) | ![Unblock](docs/images/game-unblock.png) | ![Breakout](docs/images/game-breakout.png) |

## Hardware

| | |
|---|---|
| Board | ESP32-4848S040 (4" 86-box panel), tested on the `C_I` version |
| Chip | ESP32-S3, 16 MB flash, 8 MB PSRAM |
| Screen | 4" IPS, 480×480, ST7701S (RGB) |
| Touch | GT911 capacitive |
| Wireless | Wi-Fi and Bluetooth LE |
| Storage | microSD slot |
| Battery (optional) | 1S Li-ion / LiPo with a TP4056 charger, added by hand |

All pins are in [`src/hal/esp32/board.h`](src/hal/esp32/board.h), including the battery wiring. Check them against your board before you flash.

## Run the simulator (macOS)

```sh
brew install sdl2 cmake
git clone --recursive https://github.com/Tony-Emad/TonyOS.git
cd TonyOS
make sim
```

If you cloned without `--recursive`, run `git submodule update --init --depth 1` first.

The mouse is your finger: click to tap, drag to swipe. Drag down from the top edge to open the notification shade.

| Command | What it does |
|---|---|
| `make sim` | Build and run |
| `make build` | Build only |
| `make run` | Run the last build |
| `make shots` | Save screenshots of the main screens to `shots/` |
| `make clean` | Delete the build folder |

- Settings are saved in `~/.tonyos_sim_settings`. Delete the file to start fresh.
- Create the folder `~/TonyOS-SD` to simulate an SD card.

## Run on the board

You need [PlatformIO](https://platformio.org/install/cli) (`pip install platformio`) and a USB **data** cable. The first build downloads ESP-IDF and the drivers, so it takes longer.

```sh
make flash              # build, flash, then show the serial log
tools/flash.sh --erase  # same, but wipe everything on the board first
make monitor            # serial log only
pio run                 # build only
```

`make flash` finds the USB port by itself. After the first start, open **Settings → Network & internet** to join your Wi-Fi.

**Update without a cable:** every build also writes `.pio/build/board/firmware.bin.gz`. Then either:
- upload it in the web panel (System → Firmware update), or
- copy it to the SD card as `TonyOS/update/tonyos.bin.gz` and open Settings → System → System update.

**Publish updates from your own repo:** set `UPDATE_REPO` in [`src/config.h`](src/config.h), raise `OS_VERSION`, run `make ota-release NOTES="What changed"`, then commit and push the `ota/` folder.

## TonyX for Mac

TonyX is a menu bar app. It connects to the panel over encrypted Bluetooth LE and shows your Mac on it.

| Glance | System | AI usage |
|---|---|---|
| ![TonyX Glance](docs/images/tonyx-glance.png) | ![TonyX system tab](docs/images/tonyx-system.png) | ![TonyX AI tab](docs/images/tonyx-ai.png) |

- CPU, memory, battery, disk, network and top processes
- Claude Code and Codex usage limits
- Start, stop and read the logs of your projects; run tests, builds and workflows
- Media keys, lock and screenshot

**Install** (macOS 14 or later, Swift 5.9 or later):

```sh
cd companion/TonyX
scripts/build_app.sh
cp -R build/TonyX.app /Applications/
open /Applications/TonyX.app
```

For a disk image, run `scripts/make_dmg.sh`. The scripts sign with your Apple Development certificate if you have one, and that puts your name in the app. To share a build, use `CODESIGN_IDENTITY="-" scripts/make_dmg.sh`. macOS will warn the people who open it, because it isn't notarized.

**Pair it with the panel:**
1. On the panel, open TonyX → settings and turn **TonyX** on.
2. Open TonyX on the Mac. The panel shows a 6-digit code: type it into the macOS Bluetooth prompt.
3. Tap **Allow** on the panel. From then on it reconnects by itself.

**No panel?** Run `make sim`, turn TonyX on inside the simulator, then choose "Connect to the TonyOS simulator instead" in the Mac app's settings.

The Mac only runs what you list in its own config file. The panel sends names, never commands or paths.
More: [setup and projects](docs/tonyx/README.md) · [architecture and security](docs/tonyx/ARCHITECTURE.md) · [protocol](docs/tonyx/PROTOCOL.md)

## Web panel, API and Bluetooth remote

**Web panel:** set a password in Settings → Network & internet → Web panel, then open `http://tonyos.local` on the same Wi-Fi. You can control the panel, send notifications, manage files and photos, and update the firmware.

**API:** the same page shows a token for scripts.

```sh
curl -X POST http://tonyos.local/api/notify \
  -H "Authorization: Bearer $TONYOS_TOKEN" \
  -d '{"title":"Hello","body":"From my script","icon":"mail"}'
```

The full list of endpoints is at the top of [`src/shell/web.h`](src/shell/web.h).

**Bluetooth remote:** open [`docs/remote.html`](docs/remote.html) in Chrome on a computer or Android, or in Bluefy on iPhone. It works without Wi-Fi.

## Project structure

```
TonyOS/
├── src/
│   ├── config.h       # OS name, version, update repo
│   ├── hal/           # 1. hardware: hal.h + esp32/ and sim/
│   ├── core/          # 2. services: settings, network, updates, alarms, TonyX link
│   ├── ui/            # 3. theme and shared widgets
│   ├── shell/         # 4. lock, home, shade, navigation, web panel, remote commands
│   ├── apps/          # 5. the apps and their list (registry.cpp)
│   └── fonts/         # generated fonts and icons
├── companion/TonyX/   # TonyX for Mac (Swift)
├── docs/              # TonyX docs, Bluetooth remote page, images
├── tools/             # flashing, font and icon generators, update publishing
├── lib/lvgl/          # LVGL 9.2.2 (git submodule)
├── platformio.ini     # board build
└── CMakeLists.txt     # simulator build
```

Each layer only includes the layers below it. Only `hal/` touches the hardware, so the same code runs on the board and in the simulator.

## Write an app

An app is a C++ function that fills a page. The page already has a title and a back button.

1. Create `src/apps/hello_app.cpp`:

   ```cpp
   #include "apps/apps.h"
   #include "core/notify.h"
   #include "ui/theme.h"
   #include "ui/ui.h"

   void hello_app(lv_obj_t* content) {
       ui::button(content, "Say hi", theme::p().accent, [] {
           notify::post("Hello", ICON_LIGHTBULB, 0xE0803A, "Hi!", "From my first app");
       });
   }
   ```

2. Declare it in [`src/apps/apps.h`](src/apps/apps.h): `void hello_app(lv_obj_t* content);`
3. Add it to the list in [`src/apps/registry.cpp`](src/apps/registry.cpp): `{"Hello", ICON_LIGHTBULB, 0xE0803A, hello_app, true},` (`true` puts it on the home screen)
4. Run `make sim`.

The ready-made widgets are in [`src/ui/ui.h`](src/ui/ui.h). Two rules:
- Only the open page exists. Don't keep pointers to its widgets, and stop your timers on `LV_EVENT_DELETE`.
- Keep big data on the SD card (`hal::sd_read` / `hal::sd_write`) and load it in pieces.
