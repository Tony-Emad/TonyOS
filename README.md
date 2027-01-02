<p align="center"><img src="docs/images/banner.png" alt="TonyOS: a touch OS for the ESP32-S3 4 inch smart panel"></p>

<p align="center">
  <a href="https://github.com/Tony-Emad/TonyOS/actions/workflows/build.yml"><img src="https://github.com/Tony-Emad/TonyOS/actions/workflows/build.yml/badge.svg" alt="Build status"></a>
  <a href="https://github.com/Tony-Emad/TonyOS/stargazers"><img src="https://img.shields.io/github/stars/Tony-Emad/TonyOS?style=flat&color=ffb800" alt="GitHub stars"></a>
  <a href="https://github.com/Tony-Emad/TonyOS/releases/latest"><img src="https://img.shields.io/github/v/release/Tony-Emad/TonyOS?color=22c55e" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue" alt="MIT license"></a>
  <img src="https://img.shields.io/badge/ESP32--S3-ESP--IDF%205.3-e7352c" alt="ESP32-S3, ESP-IDF 5.3">
  <img src="https://img.shields.io/badge/LVGL-9.2.2-2196f3" alt="LVGL 9.2.2">
  <img src="https://img.shields.io/badge/C%2B%2B-17-00599c" alt="C++17">
  <img src="https://img.shields.io/badge/TonyX-macOS%2014%2B-8b5cf6" alt="TonyX for macOS 14 or later">
</p>

**TonyOS** is a touch operating system for the **ESP32-S3 4" 480×480 86-box smart panel** (`ESP32-4848S040` / `ESP32-4848S040C_I` / `ESP32-S3-4848S040` — sold as **Guition**, **Sunton**, or **AOKIN ESP32-S3 Development Board Wifi BT 10.16 cm IPS Touch Screen for Arduino LVGL IOT ESP32 86 Box Central Control**), built with [LVGL](https://lvgl.io) and ESP-IDF. It has a lock screen, home pages, an app library, notifications, quick settings, a web panel and over-the-air updates.

It comes with **TonyX**, a macOS app that turns the panel into a live monitor and remote for your Mac: CPU, memory, Claude Code and Codex usage, and your dev projects.

**[⚡ 1-Click Web Flasher](https://tony-emad.github.io/TonyOS/)** · **[📡 Web Bluetooth Remote](https://tony-emad.github.io/TonyOS/remote.html)** · **[📦 Latest Release](https://github.com/Tony-Emad/TonyOS/releases/latest)** · **[🔧 Hardware & Pinout](docs/HARDWARE.md)**

If you found this while searching for an **ESP32-S3 480×480 touchscreen OS**, **Guition/Sunton/AOKIN 86-box firmware**, an **LVGL smart display**, or an **ESP32 home-control panel with a simulator**, this is the project those terms describe. TonyOS is also a useful starting point for developers who want an on-device web panel, OTA updates, Bluetooth control, or a macOS companion for an ESP32 display.

<p align="center"><img src="docs/images/demo.gif" width="400" alt="A tour of TonyOS: lock screen, home, quick settings, apps and TonyX"></p>

**No hardware? No problem.** The same code runs in a [simulator on macOS](#run-the-simulator-macos). All pictures here come from the simulator, and the Mac data in them is made up.

If you like it, a ⭐ helps other people find it.

## Contents

- [Features](#features)
- [Hardware](#hardware)
- [Download and flash](#download-and-flash)
- [Run the simulator](#run-the-simulator-macos)
- [Build for the board](#build-for-the-board)
- [TonyX for Mac](#tonyx-for-mac)
- [Web panel, API and Bluetooth remote](#web-panel-api-and-bluetooth-remote)
- [Project structure](#project-structure)
- [Write an app](#write-an-app)
- [Troubleshooting](#troubleshooting)
- [FAQ](#faq)
- [Feedback, bug reports & discussions](#feedback-bug-reports--discussions)
- [Credits](#credits)
- [License](#license)

## Features

**At a glance:** a full phone-style shell, 12 apps and games, a web panel, a Bluetooth remote, a Mac companion, safe updates and a simulator.

### 📱 System

| Feature | Details |
|---|---|
| **Lock screen** | Big clock, date, quote of the day, notifications |
| **Security** | PIN or drawn pattern, double-tap to lock, automatic lock |
| **Home** | Clock widget, swipeable pages, dock, add and remove apps, long-press menu |
| **App library** | Every app in one place, uninstall and reinstall, choose an app to open at start-up |
| **Quick settings** | Wi-Fi, Bluetooth, Do Not Disturb, dark mode, brightness |
| **Notifications** | Banners, notification list, swipe to dismiss, mute per app, Do Not Disturb on a schedule |
| **Gestures** | Back from the screen edges, home bar, pull-down shade |
| **Power** | Screen timeout, battery saver, idle radios off on battery, power off, turn off when unplugged |

### 🎨 Look and language

| Feature | Details |
|---|---|
| **Themes** | Light, dark, or automatic by time of day |
| **Wallpapers** | 8 built in, or your own picture |
| **Style** | Accent colors, 2 icon styles, font sizes, 4 screen rotations |
| **Text** | Arabic letters with right-to-left text, and emoji |

### 🧩 Apps and games

| App | What it does |
|---|---|
| **TonyX** | Monitor and control your Mac ([details](#tonyx-for-mac)) |
| **Clock** | Clock and alarms with snooze |
| **Photos** | Full-screen photo frame from the SD card |
| **Files** | Browse storage and SD card, view text, JPEG and PNG, set a wallpaper |
| **To-Do** | Simple task list, saved on the device |
| **Quotes** | A quote and a word every day, favourites, or your own lists from the SD card |
| **Settings** | Everything on this page |
| **Games** | Snake, 2048, Tic-Tac-Toe, Breakout (10 levels), Unblock (22 levels) |

### 🌐 Connections

| Feature | Details |
|---|---|
| **Wi-Fi** | Scan, saved networks, automatic reconnect, `tonyos.local` address |
| **Web panel** | Control the panel, send notifications, manage apps, files, photos, wallpaper, Wi-Fi and logs from a browser |
| **HTTP API** | Send notifications and commands from your own scripts |
| **Bluetooth remote** | Control the panel, set up Wi-Fi and send files without a network |
| **TonyX for Mac** | Live Mac stats, AI usage, projects and media keys over encrypted Bluetooth |

### 🔄 Updates and tools

| Feature | Details |
|---|---|
| **Four ways to update** | Wi-Fi, web panel, SD card, USB |
| **Safe updates** | Checks the file first, and goes back to the old version if the new one doesn't start |
| **Backup** | Save and restore settings on the SD card, without passwords or tokens |
| **Developer options** | FPS and CPU overlay, performance test, touch and screen tests, logs |
| **Simulator** | The whole system on your Mac, no hardware needed |

### Screenshots

| Lock screen | Home | Quick settings | App library |
|---|---|---|---|
| ![Lock screen](docs/images/lock.png) | ![Home screen](docs/images/home.png) | ![Quick settings](docs/images/quick-settings.png) | ![App library](docs/images/app-library.png) |
| **Light theme** | **Settings** | **Wallpaper & style** | **Pattern lock** |
| ![Light home screen](docs/images/home-light.png) | ![Settings](docs/images/settings-light.png) | ![Wallpaper and style](docs/images/style.png) | ![Pattern lock](docs/images/pattern-lock.png) |
| **Clock** | **Quotes** | **Web panel** | **2048** |
| ![Clock](docs/images/clock.png) | ![Quotes](docs/images/quotes.png) | ![Web panel page](docs/images/web-panel.png) | ![2048](docs/images/game-2048.png) |

## Hardware

| | |
|---|---|
| Board models | **ESP32-4848S040** / **ESP32-4848S040C_I** / **ESP32-S3-4848S040** (Guition / Sunton 4" 86-box panel). Developed on `ESP32-4848S040C_I` |
| Exact store name | **AOKIN ESP32-S3 Development Board Wifi BT 10.16 cm IPS Touch Screen for Arduino LVGL IOT ESP32 86 Box Central Control** |
| Chip | ESP32-S3, 16 MB QIO flash, 8 MB octal PSRAM (N16R8) |
| Screen | 4.0" (10.16 cm) IPS, 480×480, ST7701S (RGB565) |
| Touch | GT911 capacitive (I2C) |
| Wireless | Wi-Fi 2.4 GHz and Bluetooth LE |
| USB & power | USB-C with a CH340 serial chip (use a data cable and stable 5 V power) |
| Storage | microSD slot (SPI) |
| Audio / relays | NS4168 amplifier or relays selected by 0-ohm links on the PCB |
| Battery (optional) | 1S Li-ion / LiPo with a TP4056 charger + 100k/100k voltage divider on GPIO 1/2 |

**Buy it:** [AOKIN ESP32-S3 board on Temu](https://www.temu.com/goods.html?goods_id=605957287445922) (where the development board came from) or [AliExpress](https://www.aliexpress.us/item/3256813381040386.html). Not affiliated with this project.

**[Full specifications, pins and battery wiring →](docs/HARDWARE.md)**

## Download and flash

The quickest way to get TonyOS on the board. You don't need to build anything. All versions are on the [Releases page](https://github.com/Tony-Emad/TonyOS/releases).

### Option A: 1-Click Web Flasher (easiest — Chrome / Edge)

1. Connect the board to your computer with a USB **data** cable.
2. Open the **[TonyOS Web Flasher](https://tony-emad.github.io/TonyOS/)** in Chrome or Edge and click **Install TonyOS**.
3. The panel restarts into TonyOS. Open **Settings → Network & internet** to join your Wi-Fi.

### Option B: Command line (`esptool`)

| File | For |
|---|---|
| [TonyOS-0.1.15-ESP32-4848S040.bin](https://github.com/Tony-Emad/TonyOS/releases/download/v0.1.15/TonyOS-0.1.15-ESP32-4848S040.bin) | The panel: one file with everything, flashed at address `0x0` |
| [TonyX-1.0.0.dmg](https://github.com/Tony-Emad/TonyOS/releases/download/v0.1.15/TonyX-1.0.0.dmg) | The Mac app, macOS 14 or later |

> [!WARNING]
> Flashing replaces the software on the board and its settings. To be able to go back, save a copy first:
> `python3 -m esptool --chip esp32s3 read_flash 0 0x1000000 backup.bin`

1. Connect the board to your computer with a USB **data** cable.
2. Install the flashing tool: `pip install esptool`
3. In the folder with the file, run:

   ```sh
   python3 -m esptool --chip esp32s3 --baud 921600 write_flash 0x0 TonyOS-0.1.15-ESP32-4848S040.bin
   ```

4. The panel restarts into TonyOS. Open **Settings → Network & internet** to join your Wi-Fi.

The Mac app isn't notarized by Apple, so macOS blocks it the first time. Try to open it once, then go to **System Settings → Privacy & Security** and choose **Open Anyway**. You can also [build it yourself](#tonyx-for-mac).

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

## Build for the board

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

TonyX is a native menu bar app written in Swift. It connects to the panel over encrypted Bluetooth LE. The panel shows the **Glance**: your whole Mac on one screen. Tap a tile to open its tab.

| Glance | System | AI usage |
|---|---|---|
| ![TonyX Glance](docs/images/tonyx-glance.png) | ![TonyX System tab](docs/images/tonyx-system.png) | ![TonyX AI tab](docs/images/tonyx-ai.png) |
| **Projects** | **Dev** | **Settings** |
| ![TonyX Projects tab](docs/images/tonyx-projects.png) | ![TonyX Dev tab](docs/images/tonyx-dev.png) | ![TonyX settings](docs/images/tonyx-settings.png) |

| Area | What you get |
|---|---|
| **Home / Glance** | CPU, memory, battery, network speed, free disk, uptime, a 2-minute graph and the front app |
| **System** | Load per core, memory pressure, top processes by CPU and memory |
| **AI** | Claude Code and Codex limits with reset times, tokens today, and warnings at 70, 85 and 95% |
| **Projects** | Start, stop and restart your local servers, with port, uptime, health and logs |
| **Dev** | Git status, test suites, builds, workflows and quick app launch |
| **Remote** | Media keys, volume, lock and screenshot (macOS asks for permission first) |

**Private by design**
- Everything stays between the Mac and the panel, over Bluetooth. There is no cloud service or account.
- Pairing needs a 6-digit code and your approval on the panel. The key is kept in the macOS Keychain.
- Every command is signed. The Mac only runs what you list in its own config file: the panel sends names, never commands or paths.

**Install:** use the [ready disk image](#download-and-flash), or build it (macOS 14 or later, Swift 5.9 or later):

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

**Bluetooth remote:** open the live **[Web Bluetooth Remote](https://tony-emad.github.io/TonyOS/remote.html)** (source: [`docs/remote.html`](docs/remote.html)) in Chrome on a computer or Android, or in Bluefy on iPhone. It works without Wi-Fi.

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
├── docs/              # hardware, TonyX docs, Web Flasher, Bluetooth remote, images
├── ota/               # Wi-Fi OTA update manifest (ota.json) and compressed image
├── tools/             # flashing, font and icon generators, update publishing
├── lib/lvgl/          # LVGL 9.2.2 (git submodule)
├── AGENTS.md          # architecture & build guide for AI coding agents
├── llms.txt           # machine-readable project index for AI agents & LLMs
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

## Troubleshooting

| Problem | Try this |
|---|---|
| The board doesn't show up on the computer | Use a data cable, not a charge-only one. On Windows, install the CH340 driver |
| Flashing fails or stops | Use `--baud 460800`, another cable, or another USB port |
| The screen stays black or shows stripes | Check that your board is an ESP32-4848S040 and compare its pins with [HARDWARE.md](docs/HARDWARE.md) |
| `tonyos.local` doesn't open | Use the same Wi-Fi as the panel, or type the address shown in the Web panel settings |
| The web panel is locked | Set a password in Settings → Network & internet → Web panel |
| TonyX doesn't find the panel | Turn TonyX on in the panel's TonyX settings, and allow Bluetooth for the Mac app |
| TonyX asks to pair again and again | Forget the panel on the Mac and the Mac on the panel, then pair again |

## FAQ

**Which board do I need?**
The ESP32-4848S040, often sold as an "ESP32-S3 4 inch 480×480 86-box display". Other ESP32-S3 boards need their own pins in `board.h` and probably their own display driver.

**Can I try it without the board?**
Yes, in the simulator on macOS. TonyX can connect to the simulator too.

**Does TonyX work on Windows or Linux?**
No, the companion app is for macOS only. The rest of TonyOS works without it.

**Does it need the internet?**
No. Wi-Fi is used for the web panel, the correct time, updates and emoji pictures.

**Why isn't there a temperature reading in TonyX?**
macOS has no supported public API for it.

## Feedback, Bug Reports & Discussions

Have an ESP32-4848S040 board, a bug to report, a feature idea, or just want to chat about TonyOS & TonyX? I'd love to hear from you.

- **🐛 Found a bug?** [Report a bug](https://github.com/Tony-Emad/TonyOS/issues/new?template=bug.yml) with your board revision, TonyOS version, and steps to reproduce (`Settings → System → Developer options → Logs` often shows the cause).
- **💡 Have an idea or feature request?** [Suggest an idea](https://github.com/Tony-Emad/TonyOS/issues/new?template=idea.yml).
- **💬 Questions, comments, or show off your build?** [Join GitHub Discussions](https://github.com/Tony-Emad/TonyOS/discussions) — great for Q&A, board revisions, custom cases, and general feedback.
- **🔧 Sending code (PR)?** Test it in the simulator with `make sim` first (every PR runs CI for the simulator, ESP32 firmware, and TonyX). Read [CONTRIBUTING.md](CONTRIBUTING.md) and the [code of conduct](CODE_OF_CONDUCT.md).
- **🔒 Security issue?** Report it privately via [SECURITY.md](SECURITY.md).

If TonyOS is useful to you, consider giving it a ⭐ so more ESP32 and macOS builders can find it.

## Credits

- [LVGL](https://lvgl.io) for graphics
- [ESP-IDF](https://github.com/espressif/esp-idf) and [PlatformIO](https://platformio.org) for the firmware
- [Inter](https://rsms.me/inter/), Noto Sans Arabic and [Material Symbols](https://fonts.google.com/icons) for text and icons
- [Twemoji](https://github.com/jdecked/twemoji) for emoji

All licenses are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## License

**Copyright © 2026 [Tony Emad](https://github.com/Tony-Emad).** TonyOS and TonyX were created by Tony Emad, who owns the copyright.

The code is open source under the [MIT License](LICENSE). You can use it, change it and share it, also in commercial projects, **as long as you keep the copyright notice and the license text**.

The names **TonyOS** and **TonyX** and their logos are not part of the MIT License. If you publish your own version, give it another name and logo, and say it is based on TonyOS.
