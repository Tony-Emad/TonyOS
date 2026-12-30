# TonyX — architecture

TonyX turns the TonyOS panel into a pocket monitor and remote for a Mac.
Two parts:

- **TonyX** — a TonyOS app (`src/apps/tonyx_*.cpp`) with a core service (`src/core/tonyx*.cpp`).
- **TonyX for Mac** — a native macOS menu bar app (`companion/TonyX`, Swift + CoreBluetooth).

The protocol is in [PROTOCOL.md](PROTOCOL.md). Setup and use are in [README.md](README.md).

## The TonyOS side

| | |
|---|---|
| Board | ESP32-4848S040C_I: ESP32-S3, 16 MB flash, 8 MB octal PSRAM |
| Display / input | 480×480 ST7701S RGB, GT911 capacitive touch (no buttons) |
| Framework | ESP-IDF 5.3 via PlatformIO, LVGL 9.2.2, C++17 |
| Simulator | SDL2 + CMake (`make sim`), the same app code |
| Layers | `hal` → `core` (services, no drawing) → `ui` → `shell` → `apps` |
| App registry | `apps/registry.cpp` → `apps::set_catalog`, the shell opens apps by name |
| Settings | `settings::get/set` (NVS on the board); secrets kept out of SD backups |
| BLE | NimBLE. Peripheral: the phone remote (JSON commands, passkey + MITM + LE Secure Connections, bonds in NVS). Observer: a scan of nearby devices. |
| Events | `events::post` from any thread → listeners on the UI thread |

## Firmware design

```
hal/esp32/ble_esp32.cpp   + TonyX GATT service (4 characteristics), more than one
                            peripheral link, advertising while the remote OR TonyX is on
hal/sim/tonyx_sim.cpp   the same HAL calls over TCP 127.0.0.1:47461 (no BLE in the simulator)
core/tonyx_proto.*      framing, fragmentation, reassembly, HMAC-SHA256, record parsing (pure C++)
core/tonyx.*            link state machine, auth, data model, history, commands, AI warnings
apps/tonyx_app.cpp      tabs: Home, System, AI, Projects, Developer + Settings page
apps/tonyx_widgets.*    gauges, bars, chips, cards in the TonyX style
```

- **Peripheral links.** The phone remote and the Mac can be connected at the same time. The HAL tracks each peripheral link and gives it a role by which characteristic it uses. `bt_connected()` and the remote still mean "the phone remote". `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` is 4 (remote + Mac, with spares).
- **Advertising.** With TonyX off, nothing changes: same name, same packet. With TonyX on, the name becomes `TonyX` and moves to the scan response (it no longer fits next to the 128-bit service UUID). The remote's service UUID stays in the advertising packet, so the phone remote page still finds the board.
- **Remote switch off, TonyX on.** The board advertises for the Mac. The remote's characteristic then refuses commands, so the remote stays off.
- **Threads.** NimBLE callbacks only copy bytes and post them to the UI thread. All protocol and state work runs on the UI thread, so there are no locks in core. Sending is non-blocking: one notification per fragment. A command that can't go out right now gets retried by its timeout.
- **State.** The latest telemetry and a 120-sample history live in `tonyx::` (PSRAM through the normal heap). The app page only reads it, so closing and reopening the app keeps the graphs.
- **Stale data.** No system frame for 3 intervals + 2 s → `Stale`. On disconnect, the last values stay on screen, greyed and labeled with their age.
- **Adaptive rate.** The board asks for 1 s updates while the TonyX page is open and the screen is on, and 5 s otherwise.

## Companion design

```
Protocol/   Frame (fragment/reassemble), Records (TSV), SystemFrame (binary), Auth (HMAC, replay)
Transport/  BLETransport (CoreBluetooth central), SimTransport (TCP to the simulator, debug)
Link/       DeviceLink: HELLO → WELCOME → AUTH → READY, pairing, command dispatch, dedup
Telemetry/  SystemMonitor (Mach host_processor_info / host_statistics64, IOKit power sources,
            getifaddrs counters, libproc, NSWorkspace), TelemetryScheduler
AI/         AIUsageProvider protocol, ClaudeCodeProvider, CodexProvider, AIUsageCenter
Projects/   Config (local JSON registry), ProcessManager (process groups, ports, health, logs)
Dev/        GitService, TaskRunner (Playwright suites, builds, workflows)
Actions/    MediaControl, QuickActions, CommandRouter (allow-list + category permissions)
Security/   Keychain
UI/         MenuBarExtra menu, Settings window (Device, Projects, AI, Permissions, Diagnostics)
```

### Security model

1. **Link.** BLE LE Secure Connections with MITM. TonyOS shows a 6-digit passkey and macOS asks for it. All TonyX characteristics need an encrypted, authenticated link.
2. **App pairing.** The Mac asks to pair. TonyOS asks the user to allow it, makes a random 256-bit key and sends it over the encrypted link once. The Mac keeps it in the Keychain and TonyOS keeps it in NVS, never in SD backups. Only one Mac is paired at a time.
3. **Session auth.** On every connection the Mac proves it has the key: `HMAC(key, "PDA1" ‖ deviceNonce ‖ macNonce)`. TonyOS ignores all telemetry until this check passes.
4. **Commands.** Each command carries a sequence number and `HMAC(key, "PDC1" ‖ macNonce ‖ seq ‖ body)`. The Mac rejects a bad MAC or a sequence number that isn't higher than the last one, so replays fail inside a session and across sessions (new nonce).
5. **No remote code.** A command is an action name plus the ID of something configured on the Mac. The Mac never takes paths, executables or arguments from the board. Each action category (projects, builds/tests, workflows, media, system) can be turned off in the Companion.
6. **Idempotency.** Command IDs are deduplicated. A retried command gets its earlier answer and doesn't run twice.
