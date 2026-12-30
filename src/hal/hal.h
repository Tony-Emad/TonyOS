#pragma once
// Hardware Abstraction Layer.
// The OS only talks to hardware through these functions.
// hal/sim implements them for the macOS simulator, hal/esp32 for the real board.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace hal {

void init();                       // display, touch, tick, storage
void delay_ms(uint32_t ms);
uint32_t micros();  // microsecond clock for measuring (wraps after ~71 minutes)

void set_brightness(uint8_t pct);  // 0..100 (0 = backlight off)
// 0 / 90 / 180 / 270 degrees. The screen is square, so layouts don't change;
// LVGL rotates touch points to match. ESP32: lv_draw_sw_rotate in the flush.
void set_rotation(int degrees);
// Copies what the panel shows now (SCREEN_W x SCREEN_H RGB565) into `dst`.
// False when it can't (rotated screen on the board): render it instead.
bool screen_copy(void* dst);

// Motion drawn straight into the panel's frame buffers, without LVGL (which
// must not draw meanwhile): rectangles copied from full-screen RGB565 pictures
// (stride SCREEN_W * 2), with small ARGB8888 pictures (the status bar, the
// home bar) blended on top. Shown from the next scan.
// False when the board can't (simulator, rotated screen, no DMA): nothing was drawn.
struct Span {
    const uint8_t* pic;
    int src_x, src_y;
    int dst_x, dst_y, w, h;
};
struct Overlay {
    const uint8_t* argb;  // stride w * 4
    int x, y, w, h;
};
// A picture with see-through parts, packed for fast blending (home page
// swipes: icons, labels and the clock card over the wallpaper): each row is a
// list of runs - skipped, copied, blended pixel by pixel, or one color at one
// strength (a glass panel). Made from ARGB8888 (stride w * 4, not premultiplied).
struct Sprite;
Sprite* sprite_make(const uint8_t* argb, int w, int h);  // nullptr: no memory, or the board can't compose
void sprite_free(Sprite* s);
struct SpriteAt {
    const Sprite* sprite;
    int x, y;  // may hang over the screen edges
};
bool compose_supported();
// y_from..y_to-1: the rows drawn; the others stay as the last frame showed them
bool compose(const Span* spans, int n, const Overlay* overlays, int n_overlays, const SpriteAt* sprites = nullptr,
             int n_sprites = 0, int y_from = 0, int y_to = -1);
// Scrolling: the next frame shows rows y1..y2 (full width) of the last one
// moved down by dy (negative: up), copied buffer to buffer, so LVGL only has
// to draw the rows that came into view. False when the board can't.
bool scroll_shift(int y1, int y2, int dy);

// Persistent key/value storage (NVS on ESP32, a text file on the simulator)
std::string kv_get(const char* key, const std::string& def);
void kv_set(const char* key, const std::string& value);
void kv_clear();
std::string kv_export();                 // all keys as "key=value" lines
void kv_import(const std::string& text); // replaces all keys

const char* platform_name();

// Optional speaker output. The board implementation uses the NS4168 I2S
// amplifier when the speaker-wired board variant is selected; the simulator
// and relay-wired board report unavailable and remain silent.
bool audio_available();
void audio_set_enabled(bool enabled);
void audio_tone(uint32_t frequency_hz, uint32_t duration_ms);

// Why the last run ended when it wasn't a normal power-on or restart (crash,
// watchdog, brownout...), with the crashed task and address when known; "" otherwise
std::string boot_problem();
uint32_t random32();  // hardware random number (tokens, Bluetooth passkeys)

// ---- Memory (bytes, 0 = unknown) ----
// ESP32: heap_caps_get_*_size(MALLOC_CAP_INTERNAL / MALLOC_CAP_SPIRAM)
struct MemInfo {
    uint32_t internal_total, internal_free;
    uint32_t psram_total, psram_free;
    uint32_t largest_block;   // biggest single allocation possible (internal RAM)
    uint32_t psram_largest;   // biggest single PSRAM block, 0 = unknown (simulator)
    uint32_t internal_min_free;  // lowest internal free RAM since boot
    uint64_t process_used;    // simulator only: RAM used by the simulator process
};
MemInfo mem_info();
// Lowest free stack (bytes) of the long-running tasks since boot, to size their
// stacks. ESP32: uxTaskGetStackHighWaterMark; empty in the simulator.
struct TaskStack {
    const char* name;
    uint32_t min_free;
};
std::vector<TaskStack> task_stacks();
// What used the radios / heap since the last call ("wifi scan x2, https x5,
// ble scan"), then starts counting again. Matches a drop in internal RAM to
// the work done meanwhile. Empty in the simulator.
std::string mem_activity();
// Prints every internal RAM region (free, largest block, lowest) to the serial
// console. Does nothing in the simulator.
void mem_dump();

// ---- Device battery ----
// A 1S Li-ion / LiPo cell measured through a voltage divider, with the
// charger's "charging" output on a second pin (pins in hal/esp32/board.h).
// One raw reading; core/devbattery smooths it and decides if a cell is there.
// Simulator: TONYOS_BATTERY="85" (percent) or "85c" (charging); unset = no battery.
struct BatteryReading {
    int mv;        // cell voltage, 0 = can't read
    int charging;  // 1 = charging, 0 = not, -1 = unknown (pin not wired)
};
BatteryReading battery_read();

// ---- Power ----
// What the OS is doing, so the board can save power. Set on every change.
// screen_off: the backlight is off and nothing has to be drawn. ESP32: CPU
//   240 -> 80 MHz, panel scan slowed (~42 -> ~3 frames/s, far fewer PSRAM
//   reads and interrupts), touch read every 100 ms instead of 16. When it
//   ends: full speed again, and the backlight waits for the next fresh frame.
// battery: running from the cell (not charging). ESP32: with the screen off,
//   Wi-Fi sleeps through more beacons (stays connected, answers a bit slower).
// saver: Battery saver (core/powersave). ESP32: Wi-Fi transmit power 20 -> 15 dBm.
// The simulator does nothing.
struct PowerState {
    bool screen_off = false, battery = false, saver = false;
};
void set_power(const PowerState& s);

// ---- Storage (bytes) ----
// Internal: the LittleFS data partition in flash. SD: microSD card (FAT32).
struct StorageInfo {
    bool present;
    uint64_t total, used;
};
StorageInfo flash_info();
StorageInfo sd_info();
bool sd_present();       // cheap, polled to detect card insert/remove
// Erases the card and makes a new empty FAT file system on it (everything on
// it is lost). Runs in the background; `done` on the UI thread. Card file
// calls fail meanwhile. ESP32: esp_vfs_fat_sdcard_format (quick format).
// Simulator: empties the ~/TonyOS-SD folder.
void sd_format(std::function<void(bool ok, std::string error)> done);

// Files on the SD card, paths relative to its root ("backups/settings.txt")
bool sd_exists(const char* path);
bool sd_read(const char* path, std::string& out);
bool sd_write(const char* path, const std::string& data);  // creates folders
bool sd_remove(const char* path);  // a file or an empty folder
struct FileEntry {
    std::string name;
    bool dir;
    uint64_t size;  // bytes, 0 for folders
};
std::vector<FileEntry> sd_list(const char* dir);  // "" = root; folders first, then by name

// Files in internal flash (LittleFS data partition), e.g. "wallpaper.raw"
bool data_read(const char* path, std::string& out);
bool data_write(const char* path, const std::string& data);  // creates folders
bool data_remove(const char* path);
std::vector<FileEntry> data_list(const char* dir);

// ---- Network ----
// HTTPS GET in the background. `done` runs later on the UI thread with the
// HTTP status (0 = no connection) and the response body.
// ESP32: esp_http_client in a FreeRTOS task.
// `headers` are extra request headers ({"Authorization", "Bearer ..."}). Redirects are followed.
// The body is cut at HTTP_MAX_BODY (a huge page or an endless stream can't fill
// the memory); firmware downloads use ota_install_stream() instead.
constexpr size_t HTTP_MAX_BODY = 2 * 1024 * 1024;
using Headers = std::vector<std::pair<std::string, std::string>>;
void http_get(const std::string& url, std::function<void(int status, std::string body)> done,
              const Headers& headers = {});
// Same with another method ("POST", "PUT", ...) and a request body (APIs like Home Assistant)
void http_request(const std::string& method, const std::string& url, const std::string& body,
                  std::function<void(int status, std::string body)> done, const Headers& headers = {});

// ---- Web server (web panel + API) ----
// ESP32: esp_http_server on port 80 + mDNS (HOSTNAME.local) + WebSocket /ws.
// Simulator: a small server on http://localhost:8080 (no WebSocket: the panel polls).
// The handler runs on the UI thread; the server waits for its answer.
struct WebRequest {
    std::string method;  // "GET", "POST"
    std::string path;    // "/api/status" (without the query)
    std::string query;   // "path=a.txt&root=sd"
    std::string auth;    // Authorization header
    std::string host;    // Host header ("tonyos.local", "192.168.1.42:80"; "" if missing)
    std::string origin;  // Origin header, sent by browsers ("" from scripts)
    std::string csrf;    // X-TonyOS header: only the panel's own page can send it
    std::string body;
};
struct WebResponse {
    int status = 200;    // 401 also asks the browser for the password (Basic auth)
    std::string type = "application/json";
    std::string body;
};
constexpr size_t WEB_MAX_BODY = 4 * 1024 * 1024;  // firmware uploads
int web_start(std::function<WebResponse(const WebRequest&)> handler);  // returns the port
void web_push(const std::string& text);  // to every open WebSocket (live updates)

// ---- Firmware update ----
// The new image is written to the other app slot; the running firmware isn't
// touched. After a restart the new firmware runs "unconfirmed": if it crashes,
// hangs (watchdog) or loses power before ota_confirm(), the bootloader goes
// back to the previous version on its own. `progress` (0..100) and `done` run
// on the UI thread. ESP32: esp_ota_* with app rollback enabled.
void ota_install(std::string image, std::function<void(int percent)> progress,
                 std::function<void(bool ok, std::string error)> done);
// Same, but streamed: the file is read from `source` ("https://..." with
// `headers`, or "sd:TonyOS/update/tonyos.bin.gz") and written to the slot as it
// arrives, a .gz unpacked on the way. The image is never held in memory (a
// whole image plus its .gz didn't fit in PSRAM). `sha256` (hex, of the file as
// read; "" = not checked) and the image itself (ESP32-S3, project "tonyos") are
// checked before the new slot is selected. `done` gets the image's version.
// ESP32: its own task, so other HTTP requests keep running meanwhile.
void ota_install_stream(const std::string& source, const Headers& headers, const std::string& sha256,
                        std::function<void(int percent)> progress,
                        std::function<void(bool ok, std::string error, std::string version)> done);
bool ota_unconfirmed();  // first runs of a new firmware
// Unpack a .gz file (compressed firmware is about half the size: faster to
// download and read). ESP32: the inflate code in the chip's ROM.
bool gunzip(const std::string& in, std::string& out);
void ota_confirm();      // it works: keep it
// Turns the backlight off first and keeps it off through the reset (the panel
// shows colored stripes while it gets no picture)
void restart();
// Turn the device off: backlight off and the chip in its deepest sleep with no
// wake source. On battery the board's power chip then cuts the power (light
// load); plugging in USB or the battery button starts it again from cold.
// wake_on_charger: also wake (cold boot) when the charger's CHRG pin goes low,
// i.e. the cable is plugged in and the cell starts charging. Needs
// board::BAT_CHARGING wired; without it this is a plain power off.
void power_off(bool wake_on_charger = false);
// Lines typed on the USB serial console (115200 baud), handed to the UI thread
// without the line end. ESP32 only (the simulator never calls it).
void on_serial_line(std::function<void(std::string line)> fn);

// Runs CPU-only `work` (no LVGL, no files, no flash) off the UI thread, then
// `done` on the UI thread. For slow jobs like decoding a photo.
// ESP32: a FreeRTOS task on core 0 with its stack in PSRAM.
void background(std::function<void()> work, std::function<void()> done);

// ---- Wi-Fi ----
// Callbacks run later on the UI thread. ESP32: esp_wifi station mode.
// The simulator fakes a few networks; any password of 8+ characters works.
// An empty password reconnects to a network the radio already knows.
struct WifiNetwork {
    std::string ssid;
    int rssi;     // dBm: -50 strong, -70 fair, -85 weak
    bool secure;  // needs a password
};
struct WifiStatus {
    bool connected;
    std::string ssid;
    int rssi;
    std::string ip, mac;
};
void wifi_scan(std::function<void(std::vector<WifiNetwork>)> done);
void wifi_connect(const std::string& ssid, const std::string& password, std::function<void(bool ok)> done);
void wifi_disconnect();
// Radio power: off stops the Wi-Fi radio (drops the connection, keeps the
// driver); on starts it again. Any wifi_connect / wifi_scan turns it on too.
void wifi_radio(bool on);
WifiStatus wifi_status();

// ---- Bluetooth LE ----
// TonyOS is a peripheral: phones and PCs connect to it (NimBLE on the ESP32).
// One GATT service with a command characteristic: the remote writes a JSON
// command, `command` runs on the UI thread and its reply goes back as a
// notification. Writing needs an encrypted, paired link: pairing shows a
// 6-digit passkey on the screen (`passkey`, UI thread; 0 = pairing finished).
// Advertises only while started; never scans. The simulator does nothing.
struct BtDevice {
    std::string name, address;
    bool connected;
};
constexpr const char* BT_SERVICE_UUID = "7a6f0001-5e1f-4b3a-9a7c-546f6e794f53";
constexpr const char* BT_COMMAND_UUID = "7a6f0002-5e1f-4b3a-9a7c-546f6e794f53";
constexpr const char* BT_DATA_UUID = "7a6f0003-5e1f-4b3a-9a7c-546f6e794f53";
void bt_start(const char* name, std::function<std::string(const std::string&)> command,
              std::function<void(uint32_t passkey)> passkey);
void bt_stop();
std::vector<BtDevice> bt_paired();
void bt_forget(const std::string& address);
// File transfer on the data characteristic: chunks the connected device
// writes arrive in `fn` (UI thread); bt_send() streams bytes back as
// notifications, with progress 0-100 and done(ok) on the UI thread.
void bt_on_data(std::function<void(const std::string& chunk)> fn);
bool bt_connected();
void bt_notify(const std::string& text);  // JSON event on the command characteristic
void bt_send(std::string data, std::function<void(int pct)> progress, std::function<void(bool ok)> done);

// ---- TonyX link (a Mac running TonyX for Mac) ----
// A second GATT service next to the remote's (docs/tonyx/PROTOCOL.md): the
// Mac writes telemetry and responses, TonyOS sends commands as notifications.
// Every characteristic needs an encrypted, MITM-paired link (the same passkey
// screen as the remote). The phone remote and the Mac can be connected at the
// same time; bt_connected() still means the remote. While TonyX is on the
// board advertises (even with the remote off) as `name`.
// `rx` gets one fragment as written; `rx`, `state` and `passkey` run on the UI
// thread. Simulator: TCP on 127.0.0.1:47461, one client, same fragments with a
// 2-byte length and 1-byte channel in front.
constexpr const char* PH_SERVICE_UUID = "7a6f0101-5e1f-4b3a-9a7c-546f6e794f53";
enum class PhChannel { Telemetry = 0, Response = 1 };
void ph_start(const char* name, std::function<void(PhChannel ch, const std::string& fragment)> rx,
              std::function<void(bool connected)> state, std::function<void(uint32_t passkey)> passkey);
void ph_stop();
bool ph_connected();
size_t ph_max_fragment();                      // bytes in one notification (ATT MTU - 3)
bool ph_notify(const std::string& fragment);   // command characteristic; false: no link / no buffers
void ph_set_status(const std::string& bytes);  // status characteristic (read, notify)
void ph_disconnect();                          // drop the Mac's link (it reconnects by itself)
// The connected Mac's Bluetooth identity (its bonded identity address, proven by
// the MITM-paired bond), "" when none. Simulator: "simulator".
std::string ph_peer();

// ---- Bluetooth LE scan ----
// One scan, for Settings > Connected devices > Nearby devices. Works with the
// remote's Bluetooth switch on or off; the callback runs on the UI thread.
// Simulator: made-up devices.
struct BleFound {
    std::string name, address;
    int rssi;
    std::vector<std::string> services;  // advertised service UUIDs: "0xfff0" or full 128-bit text
};
void ble_scan(std::function<void(std::vector<BleFound>)> done);  // ~5 s; named devices or with services, strongest first

} // namespace hal
