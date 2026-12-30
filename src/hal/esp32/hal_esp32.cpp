// HAL for the ESP32-S3 board: display, touch, backlight, settings (NVS),
// internal storage (LittleFS) and the microSD card. Pins: hal/esp32/board.h.
#include "hal/hal.h"
#include "config.h"
#include "hal/esp32/board.h"
#include "hal/gzip_header.h"
#include "hal/esp32/ui_queue.h"
#include "hal/esp32/net_esp32.h"
#include "lvgl.h"
#include "src/display/lv_display_private.h"  // the frame's dirty areas (frame buffer sync)
#include "src/misc/lv_area_private.h"

#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/i2s_std.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "driver/ledc.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_async_memcpy.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io_additions.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_lcd_st7701.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "driver/rtc_io.h"
#include "sdkconfig.h"
#include "esp_random.h"
#include "miniz.h"  // ROM inflate
#include "hal/esp32/sha256_sw.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdmmc_cmd.h"

#include <cstdlib>
#include <vector>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <dirent.h>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <unordered_map>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
extern const st7701_lcd_init_cmd_t tonyos_st7701_init[];  // hal/esp32/st7701_init.c
extern const unsigned tonyos_st7701_init_count;
}

namespace {

const char* TAG = "hal";

// LVGL renders 480 x DRAW_LINES strips into two internal-RAM buffers. 40 lines
// was ~2 FPS faster than 24 but dropped free internal RAM to a few hundred
// bytes (2026-10-30). 24 lines (2 x 23 KB) later left only ~16 KB free with
// Bluetooth on: "Memory is low" kept showing and idle apps were stopped.
// 16 lines (2 x 15 KB) gives that 15 KB back (2026-11-07).
#ifndef TONYOS_DRAW_LINES
#define TONYOS_DRAW_LINES 16
#endif
constexpr int DRAW_LINES = TONYOS_DRAW_LINES;
// Panel scan-out: lines per bounce buffer (two in internal RAM). A divisor of 480.
#ifndef TONYOS_BOUNCE_LINES
#define TONYOS_BOUNCE_LINES 16
#endif
constexpr int BOUNCE_LINES = TONYOS_BOUNCE_LINES;
static_assert(480 % BOUNCE_LINES == 0, "bounce buffers must split the frame evenly");
constexpr const char* NVS_NS = "tonyos";
constexpr const char* DATA_MOUNT = "/data";
constexpr const char* DATA_LABEL = "storage";
constexpr const char* SD_MOUNT = "/sdcard";

esp_lcd_panel_handle_t panel = nullptr;
bool hw_flip = false;  // the panel itself shows the picture turned 180 deg (set at boot)
#ifdef TONYOS_PANEL_TEST
esp_lcd_panel_io_handle_t panel_io = nullptr;  // kept to try panel settings live
#endif
esp_lcd_touch_handle_t touch = nullptr;
lv_indev_t* touch_indev = nullptr;  // its read timer is slowed while the screen is off
// The panel's frame buffers (PSRAM, read out through the bounce buffers).
// Three of them: LVGL's strips go into one the panel isn't showing, which is
// shown from the next scan once the frame is complete. With one buffer the
// panel showed half-drawn frames while scrolling and sliding (tearing).
constexpr int MAX_FBS = 3;
uint8_t* fbs[MAX_FBS] = {};
int fb_count = 0;
volatile int fb_shown = 0;      // the one the panel scans now (set at the end of each scan)
volatile int fb_requested = 0;  // the newest complete frame, shown from the next scan
int fb_latest = 0;              // the newest complete frame (UI side)
int fb_target = -1;             // the one this frame is drawn into, -1 between frames
// Areas each buffer is missing: changed in frames drawn into the other buffers
// 48: a driving view frame changes ~20-30 small areas (needles, arcs, tiles);
// with 16 the list overflowed every frame into one box over most of the screen
constexpr int MAX_STALE = 48;
struct Stale {
    lv_area_t areas[MAX_STALE];
    int count = 0;
};
// In PSRAM: only the UI task reads them, a few times per frame (3 KB less
// internal RAM, which the bigger bounce buffers need)
EXT_RAM_BSS_ATTR Stale stale[MAX_FBS];
EXT_RAM_BSS_ATTR lv_area_t frame_areas[MAX_STALE];  // what this frame changed (panel orientation)
int frame_count = 0;
nvs_handle_t nvs = 0;

// ---------- Display ----------

// The backlight stays off until the panel shows a real frame: before that the
// ST7701 shows colored stripes (no picture yet, or the old one is gone after a
// restart). hal::set_brightness() calls before then are kept for later.
bool frame_shown = false;
int pending_brightness = -1;
void apply_brightness(uint8_t pct);
void first_frame_done();
void backlight_off_for_reset();

// End of a scan: the driver has switched to the requested buffer
volatile uint32_t scans = 0;  // finished scans (wake: the backlight waits for full-speed ones)
IRAM_ATTR bool on_scan_done(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t*, void*) {
    fb_shown = fb_requested;
    scans = scans + 1;
    return false;
}

void init_panel() {
    // 1. ST7701S registers over 3-wire SPI. With `enable_io_multiplex` the
    //    driver frees those pins after init, so the SD card can use them.
    spi_line_config_t line = {};
    line.cs_io_type = IO_TYPE_GPIO;
    line.cs_gpio_num = board::LCD_SPI_CS;
    line.scl_io_type = IO_TYPE_GPIO;
    line.scl_gpio_num = board::LCD_SPI_SCK;
    line.sda_io_type = IO_TYPE_GPIO;
    line.sda_gpio_num = board::LCD_SPI_SDA;
    line.io_expander = nullptr;
    esp_lcd_panel_io_3wire_spi_config_t io_cfg = ST7701_PANEL_IO_3WIRE_SPI_CONFIG(line, 0);
    esp_lcd_panel_io_handle_t io = nullptr;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_3wire_spi(&io_cfg, &io));
#ifdef TONYOS_PANEL_TEST
    panel_io = io;
#endif

    // 2. RGB bus: one frame buffer in PSRAM, streamed through small internal
    //    "bounce" buffers so PSRAM bandwidth hiccups don't tear the picture
    esp_lcd_rgb_panel_config_t rgb = {};
    rgb.clk_src = LCD_CLK_SRC_DEFAULT;
    rgb.timings.pclk_hz = board::LCD_PCLK_HZ;
    rgb.timings.h_res = SCREEN_W;
    rgb.timings.v_res = SCREEN_H;
    rgb.timings.hsync_pulse_width = board::LCD_HSYNC_PULSE;
    rgb.timings.hsync_back_porch = board::LCD_HSYNC_BACK;
    rgb.timings.hsync_front_porch = board::LCD_HSYNC_FRONT;
    rgb.timings.vsync_pulse_width = board::LCD_VSYNC_PULSE;
    rgb.timings.vsync_back_porch = board::LCD_VSYNC_BACK;
    rgb.timings.vsync_front_porch = board::LCD_VSYNC_FRONT;
    rgb.data_width = 16;
    rgb.bits_per_pixel = 16;
    rgb.num_fbs = MAX_FBS;
    // 16 lines per bounce buffer (was 10): the refill interrupt gets ~0.73 ms
    // instead of ~0.46 ms before the panel runs dry. With 10 lines a late
    // refill during Wi-Fi / TLS / BLE work on core 0 still
    // made the picture jump for a frame. Costs 11.5 KB more internal RAM.
    rgb.bounce_buffer_size_px = SCREEN_W * BOUNCE_LINES;
    rgb.psram_trans_align = 64;
    rgb.hsync_gpio_num = board::LCD_HSYNC;
    rgb.vsync_gpio_num = board::LCD_VSYNC;
    rgb.de_gpio_num = board::LCD_DE;
    rgb.pclk_gpio_num = board::LCD_PCLK;
    rgb.disp_gpio_num = GPIO_NUM_NC;
    for (int i = 0; i < 16; i++) rgb.data_gpio_nums[i] = board::LCD_DATA[i];
    rgb.flags.fb_in_psram = 1;
    // Drop each scanned block from the data cache after the bounce copy. Every
    // frame streams 450 KB through the 64 KB cache, evicting the code and fonts
    // LVGL runs from PSRAM; refetching them competed with the next refill for
    // PSRAM, and a late refill made the picture jump. Safe: the shown buffer is
    // never written by the CPU (strips go to another one, flushed to PSRAM).
    rgb.flags.bb_invalidate_cache = 1;

    // This panel's own start-up commands (the driver's default list is for another panel).
    // Upside down (180 deg saved): the panel scans mirrored both ways itself
    // (SDIR source direction + MADCTL ML). LVGL then draws unrotated and the
    // strips go to the frame buffer by DMA; turning every strip in software
    // cost ~17 ms of a 52 ms frame and turned the DMA copy and fast slides off.
    static std::vector<st7701_lcd_init_cmd_t> cmds;
    cmds.assign(tonyos_st7701_init, tonyos_st7701_init + tonyos_st7701_init_count);
    hw_flip = std::atoi(hal::kv_get("rotation", "0").c_str()) == 180;
    if (hw_flip) {
        static uint8_t sdir[] = {0x04}, madctl[] = {0x10};  // SS bit, ML bit
        cmds.insert(cmds.begin() + 1, st7701_lcd_init_cmd_t{0xC7, sdir, 1, 0});  // in command2 BK0
        cmds.insert(cmds.end() - 2, st7701_lcd_init_cmd_t{0x36, madctl, 1, 0});  // before sleep out
    }
    st7701_vendor_config_t vendor = {};
    vendor.init_cmds = cmds.data();
    vendor.init_cmds_size = cmds.size();
    vendor.rgb_config = &rgb;
    vendor.flags.mirror_by_cmd = 0;        // can't be combined with io_multiplex (driver rule)
#ifdef TONYOS_PANEL_TEST
    vendor.flags.enable_io_multiplex = 0;  // keep the command line (no SD card in this build)
#else
    vendor.flags.enable_io_multiplex = 1;
#endif

    esp_lcd_panel_dev_config_t dev = {};
    dev.reset_gpio_num = GPIO_NUM_NC;
    dev.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    dev.bits_per_pixel = 16;
    dev.vendor_config = &vendor;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7701(io, &dev, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));  // also turns the display on (the command line is freed after)
    void *a = nullptr, *b = nullptr, *c = nullptr;
    if (esp_lcd_rgb_panel_get_frame_buffer(panel, 3, &a, &b, &c) == ESP_OK) {
        fbs[0] = (uint8_t*)a;
        fbs[1] = (uint8_t*)b;
        fbs[2] = (uint8_t*)c;
        fb_count = 3;
        // Black until the first frame: never show what was left in PSRAM
        for (int i = 0; i < fb_count; i++) {
            memset(fbs[i], 0, SCREEN_W * SCREEN_H * 2);
            esp_cache_msync(fbs[i], SCREEN_W * SCREEN_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        }
    }
    esp_lcd_rgb_panel_event_callbacks_t cbs = {};
    cbs.on_bounce_frame_finish = on_scan_done;
    esp_lcd_rgb_panel_register_event_callbacks(panel, &cbs, nullptr);
}

void add_area(lv_area_t* list, int& count, const lv_area_t& a) {
    // LVGL flushes an area in strips (DRAW_LINES rows): the next strip of the
    // same area extends the last one. Otherwise one gauge alone (14 strips)
    // filled the list, and a full list became one box over most of the screen,
    // copied into the next buffer before every frame.
    if (count > 0) {
        lv_area_t& last = list[count - 1];
        if (last.x1 == a.x1 && last.x2 == a.x2 && last.y2 + 1 == a.y1) {
            last.y2 = a.y2;
            return;
        }
    }
    if (count < MAX_STALE) {
        list[count++] = a;
        return;
    }
    // Full: one box, as whole rows. copy_area() copies whole rows by DMA,
    // ~4x faster than the CPU copying a part-width box row by row
    for (int i = 1; i < count; i++) lv_area_join(&list[0], &list[0], &list[i]);
    lv_area_join(&list[0], &list[0], &a);
    list[0].x1 = 0;
    list[0].x2 = SCREEN_W - 1;
    count = 1;
}

// Strips are copied into the frame buffers by DMA while LVGL draws the next
// strip into the other render buffer: the CPU copy into PSRAM took ~10 ms of a
// 26 ms home screen frame. The CPU still copies the few areas DMA can't take
// (not full width, rotated screens) and then writes them back from its cache,
// so they can't later overwrite what the DMA wrote.
async_memcpy_handle_t dma = nullptr;
SemaphoreHandle_t dma_last_done = nullptr;
lv_display_t* dma_disp = nullptr;
volatile bool dma_last = false;

bool dma_done(async_memcpy_handle_t, async_memcpy_event_t*, void*) {
    if (!dma_last) {
        lv_display_flush_ready(dma_disp);  // LVGL may reuse that render buffer
        return false;
    }
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(dma_last_done, &woken);
    return woken == pdTRUE;
}

// After the CPU wrote rows y1..y2 of a frame buffer (whole rows: cache-line aligned)
void write_back(uint8_t* fb, int32_t y1, int32_t y2) {
    esp_cache_msync(fb + (size_t)y1 * SCREEN_W * 2, (size_t)(y2 - y1 + 1) * SCREEN_W * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

// Buffer-to-buffer copies of whole rows by DMA. One at a time; whoever
// next uses the frame buffers waits for it (catch_up_wait).
SemaphoreHandle_t catch_up_done = nullptr;
uint8_t* catch_up_dst = nullptr;  // a copy in flight: its rows
size_t catch_up_len = 0;
int64_t last_frame_at = 0;        // esp_timer time of the last frame shown

bool catch_up_copied(async_memcpy_handle_t, async_memcpy_event_t*, void*) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(catch_up_done, &woken);
    return woken == pdTRUE;
}

void catch_up_wait() {
    if (!catch_up_dst) return;
    xSemaphoreTake(catch_up_done, portMAX_DELAY);
    esp_cache_msync(catch_up_dst, catch_up_len, ESP_CACHE_MSYNC_FLAG_DIR_M2C);  // drop stale cached lines
    catch_up_dst = nullptr;
}

// Starts copying rows y1..y2 of src (from row src_y1 there, default the same)
// into dst; false if DMA can't
bool catch_up_start(uint8_t* dst, const uint8_t* src, int32_t y1, int32_t y2, int32_t src_y1 = -1) {
    catch_up_wait();
    if (!dma) return false;
    if (!catch_up_done) catch_up_done = xSemaphoreCreateBinary();
    if (!catch_up_done) return false;
    size_t at = (size_t)y1 * SCREEN_W * 2, len = (size_t)(y2 - y1 + 1) * SCREEN_W * 2;
    size_t from = (size_t)(src_y1 < 0 ? y1 : src_y1) * SCREEN_W * 2;
    if (esp_async_memcpy(dma, dst + at, (void*)(src + from), len, catch_up_copied, nullptr) != ESP_OK) return false;
    catch_up_dst = dst + at;
    catch_up_len = len;
    return true;
}

void copy_area(uint8_t* dst, const uint8_t* src, const lv_area_t& a) {
    // Whole rows (after a full-screen frame or a slide, usually all of them):
    // DMA from buffer to buffer, ~4x faster than the CPU
    if (a.x1 == 0 && a.x2 == SCREEN_W - 1 && catch_up_start(dst, src, a.y1, a.y2)) {
        catch_up_wait();
        return;
    }
    size_t row = (size_t)lv_area_get_width(&a) * 2;
    for (int32_t y = a.y1; y <= a.y2; y++) {
        size_t at = ((size_t)y * SCREEN_W + a.x1) * 2;
        memcpy(dst + at, src + at, row);
    }
    write_back(dst, a.y1, a.y2);
}

// First strip of a frame: pick a buffer the panel neither shows nor is about
// to show, and bring it up to date (copy what changed since it was last drawn,
// except what this frame redraws anyway)
struct Shift {
    bool on = false;
    int32_t y1 = 0, y2 = 0, dy = 0;
};
Shift shift_next;  // hal::scroll_shift: applied to the next frame

void begin_frame(lv_display_t* disp) {
    catch_up_wait();
    Shift sh = shift_next;
    shift_next.on = false;
    frame_count = 0;
    if (fb_count < 2) {
        fb_target = 0;
        return;
    }
    int shown = fb_shown, requested = fb_requested;
    fb_target = 0;
    while (fb_target == shown || fb_target == requested) fb_target++;
    Stale& st = stale[fb_target];
    for (int i = 0; i < st.count; i++) {
        // Inside the scrolled rows: the shifted copy below brings them up to date
        if (sh.on && st.areas[i].y1 >= sh.y1 && st.areas[i].y2 <= sh.y2) continue;
        bool redrawn = false;
        for (uint32_t k = 0; k < disp->inv_p && !redrawn; k++) {
            if (disp->inv_area_joined[k]) continue;
            lv_area_t inv = disp->inv_areas[k];
            lv_display_rotate_area(disp, &inv);
            redrawn = lv_area_is_in(&st.areas[i], &inv, 0);
        }
        if (!redrawn) copy_area(fbs[fb_target], fbs[fb_latest], st.areas[i]);
    }
    st.count = 0;
    if (sh.on) {  // the scrolled rows: the last frame's, moved (LVGL draws the rows that came into view)
        int32_t d1 = std::max(sh.y1, sh.y1 + sh.dy), d2 = std::min(sh.y2, sh.y2 + sh.dy);
        if (d1 <= d2 && catch_up_start(fbs[fb_target], fbs[fb_latest], d1, d2, d1 - sh.dy)) catch_up_wait();
        add_area(frame_areas, frame_count, {0, sh.y1, SCREEN_W - 1, sh.y2});  // the other buffers miss it
    }
}

// Last strip: show the frame from the next scan; the other buffers now miss its changes
void end_frame() {
    if (fb_count >= 2) {
        // Switch first, then note it: the end-of-scan interrupt may run in between
        esp_lcd_panel_draw_bitmap(panel, 0, 0, SCREEN_W, SCREEN_H, fbs[fb_target]);
        fb_requested = fb_target;
        for (int b = 0; b < fb_count; b++)
            if (b != fb_target)
                for (int i = 0; i < frame_count; i++) add_area(stale[b].areas, stale[b].count, frame_areas[i]);
    }
    fb_latest = fb_target;
    fb_target = -1;
    last_frame_at = esp_timer_get_time();
    first_frame_done();
}

// Copy a rendered strip into this frame's buffer. Rotated screens are rotated
// straight into it: rotating into a PSRAM buffer and copying that again cost
// ~40 % of the FPS at 90 deg.
#ifdef TONYOS_PERF_AT_BOOT
}  // namespace
uint32_t tonyos_flush_us = 0;  // measuring builds: time spent copying strips (shell/perf)
namespace {
#endif
void flush(lv_display_t* disp, const lv_area_t* area, uint8_t* px) {
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t0 = (uint32_t)esp_timer_get_time();
#endif
    if (!fb_count) {  // no frame buffers (out of PSRAM): the driver copies into its own
        esp_lcd_panel_draw_bitmap(panel, area->x1, area->y1, area->x2 + 1, area->y2 + 1, px);
        if (lv_display_flush_is_last(disp)) first_frame_done();
        lv_display_flush_ready(disp);
        return;
    }
    if (fb_target < 0) begin_frame(disp);
    uint8_t* fb = fbs[fb_target];
    int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
    lv_display_rotation_t rot = lv_display_get_rotation(disp);
    lv_area_t a = *area;
    bool last = lv_display_flush_is_last(disp);
    if (dma && rot == LV_DISPLAY_ROTATION_0 && a.x1 == 0 && a.x2 == SCREEN_W - 1) {
        dma_last = last;
        if (esp_async_memcpy(dma, fb + (size_t)a.y1 * SCREEN_W * 2, px, (size_t)h * SCREEN_W * 2, dma_done, nullptr) == ESP_OK) {
            // Noted only once DMA took it. Noted first and taken back with
            // frame_count-- on a refusal (internal RAM short: BLE in the car),
            // add_area had often merged it into the previous area or joined
            // the full list into one: the decrement then dropped other changed
            // areas, the other buffers never got them, and every third frame
            // showed old pixels (needles vanishing, or faint then solid)
            add_area(frame_areas, frame_count, a);
            if (last) {  // the frame is switched in once all of it is there
                xSemaphoreTake(dma_last_done, portMAX_DELAY);
                end_frame();
                lv_display_flush_ready(disp);
            }
#ifdef TONYOS_PERF_AT_BOOT
            tonyos_flush_us += (uint32_t)esp_timer_get_time() - t0;
#endif
            return;  // not last: dma_done tells LVGL
        }
        // DMA refused it: the CPU copies it below
    }
    if (rot != LV_DISPLAY_ROTATION_0) {
        uint32_t w_stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
        lv_display_rotate_area(disp, &a);
        lv_draw_sw_rotate(px, fb + (a.y1 * SCREEN_W + a.x1) * 2, w, h, w_stride, SCREEN_W * 2, rot,
                          LV_COLOR_FORMAT_RGB565);
    } else {
        size_t row = (size_t)w * 2;
        for (int32_t y = 0; y < h; y++)
            memcpy(fb + ((size_t)(a.y1 + y) * SCREEN_W + a.x1) * 2, px + y * row, row);
    }
    write_back(fb, a.y1, a.y2);
    add_area(frame_areas, frame_count, a);
    if (last) end_frame();
#ifdef TONYOS_PERF_AT_BOOT
    tonyos_flush_us += (uint32_t)esp_timer_get_time() - t0;
#endif
    lv_display_flush_ready(disp);
}

void* dma_buf1 = nullptr;
void* dma_buf2 = nullptr;

// After the SD card's SPI bus took its DMA channel: installed earlier, the
// copy engine took the DMA trigger the SD card needs (card never mounted)
// The first small redraw after a full-screen frame (a slide, a page) had to
// bring its buffer up to date first: ~32 ms before anything moved. While the
// screen is still, the buffers the panel doesn't show are caught up in the
// background instead (DMA; not during animations, it would slow them).
void idle_catch_up(lv_timer_t*) {
    if (catch_up_dst || fb_target >= 0 || fb_count < 3 || !dma) return;
    if (esp_timer_get_time() - last_frame_at < 60000) return;
    int shown = fb_shown, requested = fb_requested;
    for (int b = 0; b < fb_count; b++) {
        Stale& st = stale[b];
        if (b == shown || b == requested || b == fb_latest || st.count == 0) continue;
        int32_t y1 = SCREEN_H, y2 = -1;
        for (int i = 0; i < st.count; i++) {
            y1 = std::min(y1, st.areas[i].y1);
            y2 = std::max(y2, st.areas[i].y2);
        }
        if (catch_up_start(fbs[b], fbs[fb_latest], y1, y2)) st.count = 0;
        return;  // one per tick
    }
}

void init_dma() {
    lv_display_t* disp = dma_disp;
    async_memcpy_config_t mc = ASYNC_MEMCPY_DEFAULT_CONFIG();
    mc.backlog = 4;
    mc.dma_burst_size = 64;  // PSRAM side: 64-byte blocks (strips are whole 960-byte rows)
    dma_last_done = xSemaphoreCreateBinary();
    if (!dma_buf2 || fb_count == 0 || esp_async_memcpy_install(&mc, &dma) != ESP_OK) {
        ESP_LOGW(TAG, "strips copied by the CPU (no DMA or no second render buffer)");
        dma = nullptr;
        if (dma_buf2) heap_caps_free(dma_buf2);
        return;
    }
    lv_display_set_buffers(disp, dma_buf1, dma_buf2, SCREEN_W * DRAW_LINES * 2,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_timer_create(idle_catch_up, 20, nullptr);
    // With internal RAM short, every strip's copy fails (no RAM for its DMA
    // descriptors) and the CPU copies it instead. The error line it printed
    // for each strip blocked ~7 ms on the UART: the scrolling stuttered.
    esp_log_level_set("async_mcp.gdma", ESP_LOG_NONE);
}

void init_display() {
    init_panel();
    lv_display_t* disp = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    // Two render buffers in fast internal RAM: LVGL draws into one while DMA
    // copies the other into the frame buffer
    size_t size = SCREEN_W * DRAW_LINES * 2;
    void* buf = heap_caps_aligned_alloc(64, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    void* buf2 = heap_caps_aligned_alloc(64, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    assert(buf);
    dma_disp = disp;
    dma_buf1 = buf;
    dma_buf2 = buf2;
    lv_display_set_buffers(disp, buf, nullptr, size, LV_DISPLAY_RENDER_MODE_PARTIAL);  // CPU copies until init_dma
    lv_display_set_flush_cb(disp, flush);
}

// ---------- Touch ----------

#ifdef TONYOS_PERF_AT_BOOT
}  // namespace
uint32_t tonyos_touch_us = 0, tonyos_touch_max = 0, tonyos_touch_n = 0;
namespace {
#endif
void touch_read(lv_indev_t*, lv_indev_data_t* data) {
#ifdef TONYOS_PERF_AT_BOOT
    uint32_t t0 = (uint32_t)esp_timer_get_time();
    struct Done { uint32_t t0; ~Done() {
        uint32_t d = (uint32_t)esp_timer_get_time() - t0;
        tonyos_touch_us += d; tonyos_touch_n++; if (d > tonyos_touch_max) tonyos_touch_max = d;
    } } done{t0};
#endif
    esp_lcd_touch_point_data_t point = {};
    uint8_t count = 0;
    esp_lcd_touch_read_data(touch);
    if (esp_lcd_touch_get_data(touch, &point, &count, 1) == ESP_OK && count) {
        data->point.x = hw_flip ? SCREEN_W - 1 - point.x : point.x;  // the glass doesn't turn with the picture
        data->point.y = hw_flip ? SCREEN_H - 1 - point.y : point.y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

void init_touch() {
    i2c_config_t i2c = {};
    i2c.mode = I2C_MODE_MASTER;
    i2c.sda_io_num = board::TOUCH_SDA;
    i2c.scl_io_num = board::TOUCH_SCL;
    i2c.sda_pullup_en = GPIO_PULLUP_ENABLE;
    i2c.scl_pullup_en = GPIO_PULLUP_ENABLE;
    i2c.master.clk_speed = 400000;
    ESP_ERROR_CHECK(i2c_param_config(I2C_NUM_0, &i2c));
    ESP_ERROR_CHECK(i2c_driver_install(I2C_NUM_0, I2C_MODE_MASTER, 0, 0, 0));

    esp_lcd_panel_io_handle_t io = nullptr;
    // Same values as ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG() (its field order doesn't compile as C++)
    esp_lcd_panel_io_i2c_config_t io_cfg = {};
    io_cfg.dev_addr = ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS;
    io_cfg.control_phase_bytes = 1;
    io_cfg.dc_bit_offset = 0;
    io_cfg.lcd_cmd_bits = 16;
    io_cfg.flags.disable_control_phase = 1;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c_v1(I2C_NUM_0, &io_cfg, &io));  // legacy I2C driver

    esp_lcd_touch_config_t cfg = {};
    cfg.x_max = SCREEN_W;
    cfg.y_max = SCREEN_H;
    cfg.rst_gpio_num = GPIO_NUM_NC;
    cfg.int_gpio_num = GPIO_NUM_NC;
    if (esp_lcd_touch_new_i2c_gt911(io, &cfg, &touch) != ESP_OK) {
        ESP_LOGE(TAG, "GT911 touch not found");
        return;
    }
    lv_indev_t* indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_read);
    touch_indev = indev;
}

// ---------- Power ----------
// Dynamic frequency scaling: the UI holds a "CPU at full speed" lock while
// the screen is on, so drawing is never slower. With the screen off the lock
// is released and the CPU runs at 80 MHz (about half the current of 240).
// Not lower: the panel's pixel clock and PSRAM need the PLL. No light sleep:
// the RGB panel scans all the time (its driver blocks light sleep anyway).
#if CONFIG_PM_ENABLE
esp_pm_lock_handle_t cpu_lock = nullptr;
#endif
// Panel scan while the screen is off: ~3 frames/s instead of ~42. Each frame
// is read out of PSRAM through the bounce buffers (an interrupt every
// BOUNCE_LINES lines), the biggest load left once the backlight is off. Nobody sees it.
constexpr uint32_t SLEEP_PCLK_HZ = 1000 * 1000;
constexpr uint32_t SLEEP_TOUCH_MS = 100;  // still wakes on the first tap
hal::PowerState power_now;

void init_power() {
#if CONFIG_PM_ENABLE
    esp_pm_config_t pm = {};
    pm.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    pm.min_freq_mhz = 80;
    pm.light_sleep_enable = false;
    if (esp_pm_configure(&pm) != ESP_OK ||
        esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "ui", &cpu_lock) != ESP_OK) {
        ESP_LOGW(TAG, "no frequency scaling: CPU stays at %d MHz", CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
        cpu_lock = nullptr;
        return;
    }
    esp_pm_lock_acquire(cpu_lock);  // the screen is on at boot
#endif
}

// ---------- Backlight ----------

constexpr ledc_mode_t BL_MODE = LEDC_LOW_SPEED_MODE;
constexpr ledc_channel_t BL_CHANNEL = LEDC_CHANNEL_0;
constexpr uint32_t BL_FULL = 1 << 10;  // 10-bit duty; 1024 = always on, no off pulse

void init_backlight() {
    ledc_timer_config_t t = {};
    t.speed_mode = BL_MODE;
    t.duty_resolution = LEDC_TIMER_10_BIT;
    t.timer_num = LEDC_TIMER_0;
    // The board's backlight driver can't follow fast PWM: at 20 kHz anything
    // below 100 % went black. 100 Hz worked but flickered visibly below
    // 100 % brightness (worst on bright, smooth areas like the wallpaper);
    // 1 kHz is too fast to see and slow enough for the driver.
    t.freq_hz = 1000;
    t.clk_cfg = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = {};
    c.gpio_num = board::BACKLIGHT;
    c.speed_mode = BL_MODE;
    c.channel = BL_CHANNEL;
    c.timer_sel = LEDC_TIMER_0;
    c.duty = 0;  // stays dark until the first frame is on the panel
    ESP_ERROR_CHECK(ledc_channel_config(&c));
    gpio_hold_dis(board::BACKLIGHT);  // held low through the last restart: LEDC drives it now
    esp_register_shutdown_handler(backlight_off_for_reset);
}

void apply_brightness(uint8_t pct) {
    if (pct > 100) pct = 100;
    // The backlight driver cuts out below ~16 % duty (the screen went black
    // when dimmed), so 1..100 % maps onto 16..100 % with a curve that looks
    // even to the eye. 0 % is really off (sleep).
    float duty = pct == 0 ? 0.0f : 0.16f + 0.84f * powf(pct / 100.0f, 1.8f);
    ledc_set_duty(BL_MODE, BL_CHANNEL, pct >= 100 ? BL_FULL : (uint32_t)(BL_FULL * duty));
    ledc_update_duty(BL_MODE, BL_CHANNEL);
}

void first_frame_done() {
    if (frame_shown) return;
    frame_shown = true;
    // The panel switches to the new buffer at its next scan (~18 ms)
    lv_timer_t* t = lv_timer_create([](lv_timer_t*) {
        if (pending_brightness >= 0) apply_brightness((uint8_t)pending_brightness);
    }, 40, nullptr);
    lv_timer_set_repeat_count(t, 1);
}

// Before any restart: backlight off, and the pin held low through the reset
// until init_backlight() takes it again (the bootloader also drives it low, see
// bootloader_components/). Runs for every esp_restart(), e.g. after an update.
void backlight_off_for_reset() {
    ledc_stop(BL_MODE, BL_CHANNEL, 0);
    gpio_set_direction(board::BACKLIGHT, GPIO_MODE_OUTPUT);
    gpio_set_level(board::BACKLIGHT, 0);
    gpio_hold_en(board::BACKLIGHT);
}

// ---------- Settings (NVS) ----------

void init_nvs() {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(nvs_open(NVS_NS, NVS_READWRITE, &nvs));
}

// ---------- Storage ----------

void init_littlefs() {
    esp_vfs_littlefs_conf_t conf = {};
    conf.base_path = DATA_MOUNT;
    conf.partition_label = DATA_LABEL;
    conf.format_if_mount_failed = true;
    if (esp_vfs_littlefs_register(&conf) != ESP_OK) ESP_LOGE(TAG, "LittleFS mount failed");
}

// The card has no detect pin: a background task on core 0 tries to mount it
// and notices when it's pulled out. File access from the UI shares a lock.
SemaphoreHandle_t sd_lock = nullptr;
sdmmc_card_t* card = nullptr;
volatile bool sd_mounted = false;

void sd_try_mount() {
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = board::SD_CS;
    slot.host_id = SPI2_HOST;
    esp_vfs_fat_sdmmc_mount_config_t mount = {};
    mount.format_if_mount_failed = false;  // never wipe someone's card
    mount.max_files = 4;
    mount.allocation_unit_size = 16 * 1024;
    sd_mounted = esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mount, &card) == ESP_OK;
}

void sd_task(void*) {
    while (true) {
        xSemaphoreTake(sd_lock, portMAX_DELAY);
        if (!sd_mounted) {
            sd_try_mount();
        } else if (sdmmc_get_status(card) != ESP_OK) {  // pulled out
            esp_vfs_fat_sdcard_unmount(SD_MOUNT, card);
            card = nullptr;
            sd_mounted = false;
        }
        xSemaphoreGive(sd_lock);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void init_sd() {
    spi_bus_config_t bus = {};
    bus.mosi_io_num = board::SD_MOSI;
    bus.miso_io_num = board::SD_MISO;
    bus.sclk_io_num = board::SD_SCK;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 4096;
    if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
        ESP_LOGE(TAG, "SD SPI bus init failed");
        return;
    }
    sd_lock = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCoreWithCaps(sd_task, "sd", 4096, nullptr, 2, nullptr, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

std::string sd_path(const char* path) { return std::string(SD_MOUNT) + "/" + path; }

// RAII lock for UI-side card access
struct SdLock {
    bool ok;
    SdLock() : ok(sd_lock && xSemaphoreTake(sd_lock, pdMS_TO_TICKS(500)) == pdTRUE) {}
    ~SdLock() {
        if (ok) xSemaphoreGive(sd_lock);
    }
};

uint32_t tick_ms() { return (uint32_t)(esp_timer_get_time() / 1000); }

#ifdef TONYOS_PANEL_TEST
// Bring-up check (build with -DTONYOS_PANEL_TEST): 16 stripes, top to bottom
// one per data bit (D0 = blue LSB ... D15 = red MSB) with white lines between.
// The stripes stay while 3 panel settings are tried, 12 s each; the number of
// white squares top-left shows which one is active.
void panel_cmd(int cmd, std::initializer_list<uint8_t> data) {
    esp_lcd_panel_io_tx_param(panel_io, cmd, data.begin(), data.size());
}

void fill(int x, int y, int w, int h, uint16_t c) {
    auto* line = (uint16_t*)heap_caps_malloc(w * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    for (int i = 0; i < w; i++) line[i] = c;
    for (int r = 0; r < h; r++) esp_lcd_panel_draw_bitmap(panel, x, y + r, x + w, y + r + 1, line);
    heap_caps_free(line);
}

void panel_test() {
    frame_shown = true;  // the test draws straight to the panel
    hal::set_brightness(100);
    constexpr int STRIPE = SCREEN_H / 16;  // 30 px
    for (int bit = 0; bit < 16; bit++) {
        fill(0, bit * STRIPE, SCREEN_W, 2, 0xFFFF);
        fill(0, bit * STRIPE + 2, SCREEN_W, STRIPE - 2, (uint16_t)(1u << bit));
    }
    struct Mode { uint8_t mdt, colmod, inv; const char* name; };
    const Mode modes[] = {{0x00, 0x50, 0x21, "MDT off, RGB565, inversion on"},
                          {0x00, 0x60, 0x21, "MDT off, RGB666, inversion on"},
                          {0x08, 0x50, 0x20, "MDT on, RGB565, inversion off"}};
    constexpr int MODES = sizeof(modes) / sizeof(modes[0]);
    for (int m = 0; m < MODES; m++) {
        panel_cmd(0xFF, {0x77, 0x01, 0x00, 0x00, 0x10});
        panel_cmd(0xCD, {modes[m].mdt});
        panel_cmd(0xFF, {0x77, 0x01, 0x00, 0x00, 0x00});
        panel_cmd(0x3A, {modes[m].colmod});
        panel_cmd(modes[m].inv, {});
        // marker: m+1 squares, half white / half black so one of them shows either way
        for (int k = 0; k <= m; k++) {
            fill(8 + k * 28, 6, 10, 18, 0xFFFF);
            fill(18 + k * 28, 6, 10, 18, 0x0000);
        }
        ESP_LOGI(TAG, "panel test %d: %s", m + 1, modes[m].name);
        vTaskDelay(pdMS_TO_TICKS(12000));
    }
    // back to the normal settings for the rest of the boot
    panel_cmd(0xFF, {0x77, 0x01, 0x00, 0x00, 0x10});
    panel_cmd(0xCD, {0x00});
    panel_cmd(0xFF, {0x77, 0x01, 0x00, 0x00, 0x00});
    panel_cmd(0x3A, {0x60});
    panel_cmd(0x20, {});
}
#endif

} // namespace

// ---------- System ----------

void hal::init() {
    init_backlight();  // first: the backlight pin must be driven low as early as possible
    init_power();
    lv_tick_set_cb(tick_ms);
    esp32::ui_queue_start();
    init_nvs();
    init_display();  // before the SD card: they share two SPI pins during panel init
#ifdef TONYOS_PANEL_TEST
    panel_test();
#endif
    init_touch();
    init_littlefs();
#ifndef TONYOS_PANEL_TEST  // the test keeps the panel's command pins, shared with the card
    init_sd();
#endif
    init_dma();
}

void hal::delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

uint32_t hal::micros() { return (uint32_t)esp_timer_get_time(); }

// Waking from the slow scan: the backlight stays off until the panel shows
// the fresh frame at full speed (it looked broken for a moment otherwise)
static bool wake_gate = false;

void hal::set_brightness(uint8_t pct) {
    pending_brightness = pct > 100 ? 100 : pct;
    if (frame_shown && !wake_gate) apply_brightness(pct);
}

void hal::set_power(const PowerState& s) {
    bool was_off = power_now.screen_off;
    power_now = s;
    esp32::wifi_set_power(s.screen_off && s.battery, s.saver);
    if (s.screen_off == was_off) return;
    lv_timer_t* touch_timer = touch_indev ? lv_indev_get_read_timer(touch_indev) : nullptr;
    if (s.screen_off) {
        // Slow the scan first (from the next frame), then the CPU
        if (panel) esp_lcd_rgb_panel_set_pclk(panel, SLEEP_PCLK_HZ);
        if (touch_timer) lv_timer_set_period(touch_timer, SLEEP_TOUCH_MS);
#if CONFIG_PM_ENABLE
        if (cpu_lock) esp_pm_lock_release(cpu_lock);
#endif
        return;
    }
    // Waking: CPU first (the full-speed scan's interrupts need it), then the scan
#if CONFIG_PM_ENABLE
    if (cpu_lock) esp_pm_lock_acquire(cpu_lock);
#endif
    if (panel) esp_lcd_rgb_panel_set_pclk(panel, board::LCD_PCLK_HZ);
    if (touch_timer) lv_timer_set_period(touch_timer, LV_DEF_REFR_PERIOD);
    // The new clock starts at the end of the slow scan in progress (up to
    // ~300 ms at 1 MHz). The backlight waits until the OS's fresh frame (it
    // redraws on wake) is complete and the panel finished 2 more scans after
    // that, all at full speed: no half-updated slow-scan picture flashes up.
    // In case no frame comes, it turns on after 700 ms anyway.
    if (!fb_count) return;
    static lv_timer_t* gate = nullptr;
    static int64_t woke_at = 0;
    static uint32_t frame_scan = 0;  // `scans` when the fresh frame was complete, 0 = not yet
    static int64_t frame_seen = 0;
    wake_gate = true;
    woke_at = esp_timer_get_time();
    frame_seen = last_frame_at;
    frame_scan = 0;
    if (gate) lv_timer_delete(gate);
    gate = lv_timer_create([](lv_timer_t* t) {
        if (power_now.screen_off) {  // asleep again before it lit up
            wake_gate = false;
            gate = nullptr;
            lv_timer_delete(t);
            return;
        }
        int64_t now = esp_timer_get_time();
        if (!frame_scan && last_frame_at != frame_seen && now - last_frame_at < 1000000) frame_scan = scans;
        // The frame must be on screen (fb_shown) and 2 full scans past it;
        // the frame itself is only drawn after the clock change was requested
        bool ready = frame_scan && fb_shown == fb_latest && scans - frame_scan >= 2;
        if (!ready && now - woke_at < 700000) return;
        wake_gate = false;
        gate = nullptr;
        lv_timer_delete(t);
        frame_shown = true;
        if (pending_brightness >= 0) apply_brightness((uint8_t)pending_brightness);
    }, 10, nullptr);
}

bool hal::screen_copy(void* dst) {
    // The frame buffer is in the panel's own orientation
    if (!fb_count || lv_display_get_rotation(lv_display_get_default()) != LV_DISPLAY_ROTATION_0) return false;
    memcpy(dst, fbs[fb_latest], SCREEN_W * SCREEN_H * 2);
    return true;
}

// ---------- Slides without LVGL ----------
// LVGL drew a slide frame in ~31 ms: two full-screen pictures read from PSRAM
// through its image pipeline, plus the status bar over every strip. Here the
// CPU only gathers each strip from the pictures into a render buffer (internal
// RAM) while DMA writes the previous strip into the frame buffer, the same
// double-buffering as flush(). LVGL must not draw meanwhile (the caller turns
// its invalidation off), so its render buffers and the DMA channel are free.

namespace {
SemaphoreHandle_t strip_done[2] = {};

bool strip_copied(async_memcpy_handle_t, async_memcpy_event_t*, void* sem) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)sem, &woken);
    return woken == pdTRUE;
}

inline uint16_t blend565(uint16_t d, const uint8_t* bgra) {
    uint32_t a = bgra[3];
    uint32_t s = ((bgra[2] & 0xF8) << 8) | ((bgra[1] & 0xFC) << 3) | (bgra[0] >> 3);
    if (a > 250) return (uint16_t)s;
    uint32_t na = 255 - a;
    uint32_t r = (((s >> 11) & 31) * a + ((d >> 11) & 31) * na + 128) >> 8;
    uint32_t g = (((s >> 5) & 63) * a + ((d >> 5) & 63) * na + 128) >> 8;
    uint32_t b = ((s & 31) * a + (d & 31) * na + 128) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// Sprite runs: a 16-bit word (kind in the top 2 bits, length below), then
//  SKIP: nothing; COPY: `len` RGB565 pixels; ALPHA: `len` x (RGB565, strength
//  0..32); FLAT: one (RGB565, strength) for the whole run.
enum { RUN_SKIP = 0, RUN_COPY = 1, RUN_ALPHA = 2, RUN_FLAT = 3 };
constexpr int RUN_MAX = 0x3FFF;

// a: 0..32. Both pixels spread to 0x07E0F81F so the three channels mix in one multiply.
inline uint16_t mix565(uint16_t bg, uint16_t fg, uint32_t a) {
    uint32_t b = (bg | (uint32_t)bg << 16) & 0x07E0F81F;
    uint32_t f = (fg | (uint32_t)fg << 16) & 0x07E0F81F;
    uint32_t r = ((f * a + b * (32 - a)) >> 5) & 0x07E0F81F;
    return (uint16_t)(r | r >> 16);
}
}  // namespace

struct hal::Sprite {
    int w = 0, h = 0;
    uint32_t* rows = nullptr;  // where each row starts in `runs`
    uint16_t* runs = nullptr;
};

namespace {
// Row `sy` of the sprite onto `dst` (one screen row), its left edge at screen x `x0`
void blend_sprite_row(uint16_t* dst, const hal::Sprite& s, int sy, int x0) {
    const uint16_t* p = s.runs + s.rows[sy];
    int x = x0, end = x0 + s.w;
    while (x < end) {
        uint16_t head = *p++;
        int kind = head >> 14, len = head & RUN_MAX;
        // The part of the run on the screen
        int a = std::max(x, 0), b = std::min(x + len, (int)SCREEN_W);
        switch (kind) {
        case RUN_COPY:
            if (a < b) memcpy(dst + a, p + (a - x), (size_t)(b - a) * 2);
            p += len;
            break;
        case RUN_ALPHA:
            for (int i = a; i < b; i++) dst[i] = mix565(dst[i], p[(i - x) * 2], p[(i - x) * 2 + 1]);
            p += len * 2;
            break;
        case RUN_FLAT: {
            uint16_t fg = p[0];
            uint32_t st = p[1];
            for (int i = a; i < b; i++) dst[i] = mix565(dst[i], fg, st);
            p += 2;
            break;
        }
        default: break;
        }
        x += len;
    }
}

// Rows y0 .. y0+h-1 of the frame into `strip`
void fill_strip(uint8_t* strip, int y0, int h, const hal::Span* spans, int n, const hal::Overlay* ov, int nov,
                const hal::SpriteAt* spr = nullptr, int nspr = 0) {
    for (int i = 0; i < n; i++) {
        const hal::Span& sp = spans[i];
        int ya = std::max(sp.dst_y, y0), yb = std::min(sp.dst_y + sp.h, y0 + h);
        for (int y = ya; y < yb; y++)
            memcpy(strip + ((size_t)(y - y0) * SCREEN_W + sp.dst_x) * 2,
                   sp.pic + ((size_t)(y - sp.dst_y + sp.src_y) * SCREEN_W + sp.src_x) * 2, (size_t)sp.w * 2);
    }
    for (int i = 0; i < nspr; i++) {
        const hal::Sprite& s = *spr[i].sprite;
        if (spr[i].x >= SCREEN_W || spr[i].x + s.w <= 0) continue;
        int ya = std::max(spr[i].y, y0), yb = std::min(spr[i].y + s.h, y0 + h);
        for (int y = ya; y < yb; y++)
            blend_sprite_row((uint16_t*)(strip + (size_t)(y - y0) * SCREEN_W * 2), s, y - spr[i].y, spr[i].x);
    }
    for (int i = 0; i < nov; i++) {
        const hal::Overlay& o = ov[i];
        int ya = std::max(o.y, y0), yb = std::min(o.y + o.h, y0 + h);
        int xa = std::max(o.x, 0), xb = std::min(o.x + o.w, (int)SCREEN_W);
        for (int y = ya; y < yb; y++) {
            auto* dst = (uint16_t*)(strip + (size_t)(y - y0) * SCREEN_W * 2);
            const uint8_t* src = o.argb + ((size_t)(y - o.y) * o.w + (xa - o.x)) * 4;
            for (int x = xa; x < xb; x++, src += 4)
                if (src[3]) dst[x] = blend565(dst[x], src);
        }
    }
}
} // namespace

bool hal::compose_supported() {
    return dma && fb_count >= 3 && dma_buf1 && dma_buf2 &&
           lv_display_get_rotation(lv_display_get_default()) == LV_DISPLAY_ROTATION_0;
}

bool hal::scroll_shift(int y1, int y2, int dy) {
    if (!compose_supported() || y1 < 0 || y2 >= SCREEN_H || y1 > y2) return false;
    shift_next = {true, y1, y2, dy};
    return true;
}

hal::Sprite* hal::sprite_make(const uint8_t* argb, int w, int h) {
    if (!compose_supported() || !argb || w <= 0 || h <= 0 || w > RUN_MAX) return nullptr;
    auto same = [](const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 4) == 0; };
    auto strength = [](const uint8_t* px) { return (uint16_t)((px[3] * 32 + 127) / 255); };
    auto to565 = [](const uint8_t* px) { return (uint16_t)(((px[2] & 0xF8) << 8) | ((px[1] & 0xFC) << 3) | (px[0] >> 3)); };
    // Kind of the pixel: skipped, copied or blended
    auto kind_of = [&](const uint8_t* px) { uint16_t st = strength(px); return st == 0 ? RUN_SKIP : st == 32 ? RUN_COPY : RUN_ALPHA; };
    constexpr int FLAT_MIN = 6;  // shorter runs of one color: not worth the switch
    // Two passes: count the words, then write them
    Sprite* s = nullptr;
    size_t words = 0;
    for (int pass = 0; pass < 2; pass++) {
        size_t at = 0;
        for (int y = 0; y < h; y++) {
            const uint8_t* row = argb + (size_t)y * w * 4;
            if (pass) s->rows[y] = (uint32_t)at;
            int x = 0;
            while (x < w) {
                int kind = kind_of(row + x * 4), len = 1;
                if (kind == RUN_ALPHA) {
                    // One color at one strength for a while (a glass panel)?
                    int flat = 1;
                    while (x + flat < w && same(row + x * 4, row + (x + flat) * 4)) flat++;
                    if (flat >= FLAT_MIN) {
                        if (pass) {
                            s->runs[at] = (uint16_t)(RUN_FLAT << 14 | flat);
                            s->runs[at + 1] = to565(row + x * 4);
                            s->runs[at + 2] = strength(row + x * 4);
                        }
                        at += 3;
                        x += flat;
                        continue;
                    }
                    // Pixel by pixel until the kind changes or a flat run starts
                    while (x + len < w && kind_of(row + (x + len) * 4) == RUN_ALPHA) {
                        int f = 1;
                        while (f < FLAT_MIN && x + len + f < w && same(row + (x + len) * 4, row + (x + len + f) * 4)) f++;
                        if (f >= FLAT_MIN) break;
                        len++;
                    }
                    if (pass) {
                        s->runs[at] = (uint16_t)(RUN_ALPHA << 14 | len);
                        for (int i = 0; i < len; i++) {
                            s->runs[at + 1 + i * 2] = to565(row + (x + i) * 4);
                            s->runs[at + 2 + i * 2] = strength(row + (x + i) * 4);
                        }
                    }
                    at += 1 + (size_t)len * 2;
                } else {
                    while (x + len < w && kind_of(row + (x + len) * 4) == kind) len++;
                    if (pass) {
                        s->runs[at] = (uint16_t)(kind << 14 | len);
                        if (kind == RUN_COPY)
                            for (int i = 0; i < len; i++) s->runs[at + 1 + i] = to565(row + (x + i) * 4);
                    }
                    at += 1 + (kind == RUN_COPY ? (size_t)len : 0);
                }
                x += len;
            }
        }
        if (pass) break;
        words = at;
        s = new (std::nothrow) Sprite;
        if (!s) return nullptr;
        s->w = w;
        s->h = h;
        s->rows = (uint32_t*)heap_caps_malloc((size_t)h * 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s->runs = (uint16_t*)heap_caps_malloc(words * 2 + 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s->rows || !s->runs) {
            sprite_free(s);
            return nullptr;
        }
    }
    return s;
}

void hal::sprite_free(Sprite* s) {
    if (!s) return;
    heap_caps_free(s->rows);
    heap_caps_free(s->runs);
    delete s;
}

bool hal::compose(const Span* spans_in, int n_in, const Overlay* ov, int nov, const SpriteAt* spr, int nspr, int y_from,
                  int y_to) {
    if (!compose_supported() || fb_target >= 0) return false;  // not in the middle of an LVGL frame
    if (y_to < 0 || y_to > SCREEN_H) y_to = SCREEN_H;
    y_from = std::max(0, y_from);
    if (y_from >= y_to) return false;
    bool part = y_from > 0 || y_to < SCREEN_H;
    shift_next.on = false;  // this frame replaces all of it
    catch_up_wait();  // its DMA copy may be writing the buffer picked below
    if (!strip_done[0]) {
        strip_done[0] = xSemaphoreCreateBinary();
        strip_done[1] = xSemaphoreCreateBinary();
        if (!strip_done[0] || !strip_done[1]) return false;
    }
    // Spans clipped to the screen and the picture
    Span spans[8];
    int n = 0;
    for (int i = 0; i < n_in && n < 8; i++) {
        Span s = spans_in[i];
        if (s.dst_x < 0) { s.src_x -= s.dst_x; s.w += s.dst_x; s.dst_x = 0; }
        if (s.src_x < 0) { s.dst_x -= s.src_x; s.w += s.src_x; s.src_x = 0; }
        if (s.dst_y < 0) { s.src_y -= s.dst_y; s.h += s.dst_y; s.dst_y = 0; }
        if (s.src_y < 0) { s.dst_y -= s.src_y; s.h += s.src_y; s.src_y = 0; }
        s.w = std::min({s.w, (int)SCREEN_W - s.dst_x, (int)SCREEN_W - s.src_x});
        s.h = std::min({s.h, (int)SCREEN_H - s.dst_y, (int)SCREEN_H - s.src_y});
        if (s.pic && s.w > 0 && s.h > 0) spans[n++] = s;
    }
    // A buffer the panel neither shows nor is about to show
    int t = 0;
    int shown = fb_shown, requested = fb_requested;
    while (t == shown || t == requested) t++;
    uint8_t* fb = fbs[t];
    if (part && t != fb_latest) {
        // The rows not drawn here: what this buffer misses of them, from the newest frame
        Stale& st = stale[t];
        for (int i = 0; i < st.count; i++) {
            lv_area_t a = st.areas[i];
            if (a.y1 < y_from) {
                lv_area_t up = a;
                up.y2 = std::min((int)a.y2, y_from - 1);
                copy_area(fb, fbs[fb_latest], up);
            }
            if (a.y2 >= y_to) {
                lv_area_t down = a;
                down.y1 = std::max((int)a.y1, y_to);
                copy_area(fb, fbs[fb_latest], down);
            }
        }
        st.count = 0;
    }
    uint8_t* bufs[2] = {(uint8_t*)dma_buf1, (uint8_t*)dma_buf2};
    bool busy[2] = {false, false};
    int k = 0;
    for (int y0 = y_from; y0 < y_to; y0 += DRAW_LINES, k ^= 1) {
        int h = std::min(DRAW_LINES, y_to - y0);
        if (busy[k]) xSemaphoreTake(strip_done[k], portMAX_DELAY);
        busy[k] = false;
        fill_strip(bufs[k], y0, h, spans, n, ov, nov, spr, nspr);
        uint8_t* dst = fb + (size_t)y0 * SCREEN_W * 2;
        size_t len = (size_t)h * SCREEN_W * 2;
        if (esp_async_memcpy(dma, dst, bufs[k], len, strip_copied, strip_done[k]) == ESP_OK) {
            busy[k] = true;
        } else {  // DMA refused it: the CPU copies it
            memcpy(dst, bufs[k], len);
            write_back(fb, y0, y0 + h - 1);
        }
    }
    for (int i = 0; i < 2; i++)
        if (busy[i]) xSemaphoreTake(strip_done[i], portMAX_DELAY);
    // The CPU may hold lines of this buffer from before: they are stale now
    esp_cache_msync(fb + (size_t)y_from * SCREEN_W * 2, (size_t)(y_to - y_from) * SCREEN_W * 2, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    // Show it from the next scan; the other buffers miss what was drawn
    esp_lcd_panel_draw_bitmap(panel, 0, 0, SCREEN_W, SCREEN_H, fb);
    fb_requested = t;
    lv_area_t drawn = {0, y_from, SCREEN_W - 1, y_to - 1};
    for (int b = 0; b < fb_count; b++) {
        if (b == t) continue;
        if (part) {
            add_area(stale[b].areas, stale[b].count, drawn);
        } else {
            stale[b].areas[0] = drawn;
            stale[b].count = 1;
        }
    }
    fb_latest = t;
    last_frame_at = esp_timer_get_time();
    first_frame_done();
    return true;
}

void hal::set_rotation(int degrees) {
    if (hw_flip) degrees = (degrees + 180) % 360;  // the panel already turns it 180 (until the next restart)
    lv_display_rotation_t r = degrees == 90    ? LV_DISPLAY_ROTATION_90
                              : degrees == 180 ? LV_DISPLAY_ROTATION_180
                              : degrees == 270 ? LV_DISPLAY_ROTATION_270
                                               : LV_DISPLAY_ROTATION_0;
    lv_display_set_rotation(lv_display_get_default(), r);
}

const char* hal::platform_name() { return "ESP32-S3"; }

hal::BatteryReading hal::battery_read() {
    static adc_oneshot_unit_handle_t unit = nullptr;
    static adc_cali_handle_t cali = nullptr;
    static adc_channel_t channel;
    static bool tried = false;
    if (!tried) {
        tried = true;
        adc_unit_t unit_id;
        if (adc_oneshot_io_to_channel(board::BAT_ADC, &unit_id, &channel) != ESP_OK || unit_id != ADC_UNIT_1) {
            ESP_LOGW("battery", "GPIO %d is not an ADC1 pin", (int)board::BAT_ADC);
        } else {
            adc_oneshot_unit_init_cfg_t ucfg = {};
            ucfg.unit_id = ADC_UNIT_1;
            if (adc_oneshot_new_unit(&ucfg, &unit) == ESP_OK) {
                adc_oneshot_chan_cfg_t ccfg = {};
                ccfg.atten = ADC_ATTEN_DB_12;  // up to ~3.1 V at the pin
                ccfg.bitwidth = ADC_BITWIDTH_DEFAULT;
                adc_oneshot_config_channel(unit, channel, &ccfg);
                adc_cali_curve_fitting_config_t kcfg = {};
                kcfg.unit_id = ADC_UNIT_1;
                kcfg.chan = channel;
                kcfg.atten = ADC_ATTEN_DB_12;
                kcfg.bitwidth = ADC_BITWIDTH_DEFAULT;
                if (adc_cali_create_scheme_curve_fitting(&kcfg, &cali) != ESP_OK) cali = nullptr;
            } else {
                unit = nullptr;
            }
        }
        if constexpr (board::BAT_CHARGING != GPIO_NUM_NC) {
            gpio_config_t io = {};
            io.pin_bit_mask = 1ULL << board::BAT_CHARGING;
            io.mode = GPIO_MODE_INPUT;
            io.pull_up_en = GPIO_PULLUP_ENABLE;  // CHRG is open drain
            gpio_config(&io);
        }
    }
    BatteryReading r = {0, board::BAT_CHARGING == GPIO_NUM_NC ? -1 : (gpio_get_level(board::BAT_CHARGING) == 0)};
    if (!unit) return r;
    // Average a few samples: the ADC is noisy, and Wi-Fi bursts dip the rail
    int sum = 0, n = 0;
    for (int i = 0; i < 8; i++) {
        int raw = 0, mv = 0;
        if (adc_oneshot_read(unit, channel, &raw) != ESP_OK) continue;
        if (cali && adc_cali_raw_to_voltage(cali, raw, &mv) == ESP_OK) sum += mv;
        else sum += raw * 3100 / 4095;
        n++;
    }
    if (n) r.mv = (int)lroundf(sum / (float)n * board::BAT_DIVIDER);
    return r;
}

namespace {
i2s_chan_handle_t audio_tx = nullptr;
std::atomic<bool> audio_on{false};
QueueHandle_t audio_q = nullptr;  // one pending tone; a new one replaces it

struct Tone {
    uint32_t hz;
    uint32_t ms;
};

// Square wave, written in 10 ms blocks. Runs on the audio task, so the UI
// thread never waits for the DMA. Stops early if the speaker is switched off.
void play_tone(uint32_t frequency_hz, uint32_t duration_ms) {
    constexpr uint32_t RATE = 16000;
    constexpr size_t FRAMES = 160;  // 10 ms
    constexpr int16_t AMPLITUDE = 6000;
    int16_t samples[FRAMES * 2];
    uint32_t phase = 0;
    uint32_t step = (uint32_t)(((uint64_t)frequency_hz << 32) / RATE);
    uint32_t frames = (uint64_t)RATE * duration_ms / 1000;
    while (frames && audio_on) {
        uint32_t n = std::min<uint32_t>(frames, FRAMES);
        for (uint32_t i = 0; i < n; i++) {
            int16_t sample = (phase & 0x80000000u) ? -AMPLITUDE : AMPLITUDE;
            samples[i * 2] = sample;
            samples[i * 2 + 1] = sample;
            phase += step;
        }
        size_t written = 0;
        if (i2s_channel_write(audio_tx, samples, n * sizeof(int16_t) * 2, &written, 100) != ESP_OK) return;
        frames -= n;
    }
}

void audio_task(void*) {
    Tone t;
    for (;;) {
        if (xQueueReceive(audio_q, &t, portMAX_DELAY) == pdTRUE && audio_on) play_tone(t.hz, t.ms);
    }
}

bool init_audio() {
    if (!board::SPEAKER_AVAILABLE || audio_tx) return audio_tx != nullptr;

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 4;
    chan_cfg.dma_frame_num = 160;  // 10 ms at 16 kHz
    chan_cfg.auto_clear = true;    // send silence when no new data (no stale-buffer buzz)
    if (i2s_new_channel(&chan_cfg, &audio_tx, nullptr) != ESP_OK) {
        audio_tx = nullptr;
        return false;
    }

    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = board::SPEAKER_BCLK,
            .ws = board::SPEAKER_LRCK,
            .dout = board::SPEAKER_DOUT,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    if (i2s_channel_init_std_mode(audio_tx, &cfg) != ESP_OK) {
        i2s_del_channel(audio_tx);
        audio_tx = nullptr;
        return false;
    }
    audio_q = xQueueCreate(1, sizeof(Tone));
    if (!audio_q || xTaskCreatePinnedToCore(audio_task, "audio", 3072, nullptr, 2, nullptr, 0) != pdPASS) {
        if (audio_q) vQueueDelete(audio_q);
        audio_q = nullptr;
        i2s_del_channel(audio_tx);
        audio_tx = nullptr;
        return false;
    }
    return true;
}
} // namespace

bool hal::audio_available() { return board::SPEAKER_AVAILABLE; }

void hal::audio_set_enabled(bool enabled) {
    if (!enabled) {
        // Clear the flag first: the audio task stops after its current 10 ms block
        if (audio_tx && audio_on.exchange(false)) i2s_channel_disable(audio_tx);
        return;
    }
    if (!init_audio() || audio_on) return;
    if (i2s_channel_enable(audio_tx) == ESP_OK) audio_on = true;
}

// Queues the tone and returns at once (auto_clear sends silence after it)
void hal::audio_tone(uint32_t frequency_hz, uint32_t duration_ms) {
    if (!audio_on || !audio_q || !frequency_hz || !duration_ms) return;
    Tone t{frequency_hz, duration_ms};
    xQueueOverwrite(audio_q, &t);
}

std::string hal::boot_problem() {
    const char* why = nullptr;
    switch (esp_reset_reason()) {
        case ESP_RST_PANIC: why = "crash"; break;
        case ESP_RST_INT_WDT: why = "interrupt watchdog"; break;
        case ESP_RST_TASK_WDT: why = "frozen (task watchdog)"; break;
        case ESP_RST_WDT: why = "watchdog"; break;
        case ESP_RST_BROWNOUT: why = "power dip (brownout)"; break;
        default: return "";  // power-on, restart, deep sleep
    }
    std::string out = why;
    // The crash itself was saved to the coredump partition; its summary names
    // the task and address (decode: xtensa-esp32s3-elf-addr2line -e firmware.elf ADDR)
    esp_core_dump_summary_t sum;
    if (esp_reset_reason() == ESP_RST_PANIC || esp_reset_reason() == ESP_RST_TASK_WDT ||
        esp_reset_reason() == ESP_RST_INT_WDT) {
        if (esp_core_dump_get_summary(&sum) == ESP_OK) {
            char buf[160];
            int n = snprintf(buf, sizeof(buf), " in task %.16s at 0x%08lx, bt", sum.exc_task, (unsigned long)sum.exc_pc);
            for (uint32_t i = 0; i < sum.exc_bt_info.depth && i < 6 && n < (int)sizeof(buf) - 12; i++)
                n += snprintf(buf + n, sizeof(buf) - n, " 0x%08lx", (unsigned long)sum.exc_bt_info.bt[i]);
            out += buf;
        }
    }
    return out;
}

#if defined(TONYOS_PERF_AT_BOOT) && defined(CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS)
// Measuring builds: CPU time per task between two calls (shell/perf). First
// call takes the baseline; the second logs each busy task's share and core.
#include <map>
#include <string>
void tonyos_task_cpu(bool report) {
    static std::map<std::string, uint32_t> base;
    static uint32_t base_total = 0;
    UBaseType_t n = uxTaskGetNumberOfTasks();
    std::vector<TaskStatus_t> st(n + 4);
    uint32_t total = 0;
    n = uxTaskGetSystemState(st.data(), st.size(), &total);
    if (!report) {
        base.clear();
        for (UBaseType_t i = 0; i < n; i++) base[st[i].pcTaskName] = st[i].ulRunTimeCounter;
        base_total = total;
        return;
    }
    uint32_t span = total - base_total;  // per core
    if (!span) return;
    for (UBaseType_t i = 0; i < n; i++) {
        uint32_t d = st[i].ulRunTimeCounter - base[st[i].pcTaskName];
        unsigned pct = (unsigned)((uint64_t)d * 100 / span);
        if (pct >= 1)
            printf("perf: task %-14s core %d prio %u: %u %%\n", st[i].pcTaskName,
                   st[i].xCoreID > 1 ? -1 : (int)st[i].xCoreID, (unsigned)st[i].uxCurrentPriority, pct);
    }
}
#endif

uint32_t hal::random32() { return esp_random(); }  // true random once the radio runs

hal::MemInfo hal::mem_info() {
    MemInfo m = {};
    m.internal_total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
    m.internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    m.psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    m.psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    m.largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    m.psram_largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    m.internal_min_free = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    return m;
}

std::vector<hal::TaskStack> hal::task_stacks() {
    // TonyOS's own tasks and the system ones whose stacks are set in sdkconfig
    static const char* const names[] = {"ui", "sd", "httpd", "http", "bg", "bt_send", "ota", "tiT", "nimble_host",
                                        "wifi", "btController", "esp_timer", "sys_evt", "Tmr Svc", "ipc0", "ipc1"};
    std::vector<TaskStack> out;
    for (const char* n : names)
        if (TaskHandle_t t = xTaskGetHandle(n)) out.push_back({n, (uint32_t)uxTaskGetStackHighWaterMark(t)});
    return out;
}

// ---------- Settings: one NVS blob per key (strings can be long) ----------

// RAM copy of small settings. Live screens read units, redline and the like
// many times per frame; each NVS read is two flash reads, and a flash read
// stalls both cores' cache. Absent keys are cached too (most reads hit a
// default). Long values (logs, lists) always go to flash.
namespace {
constexpr size_t KV_CACHE_MAX = 128;  // bytes per cached value
struct KvEntry {
    bool present;
    std::string value;
};
std::unordered_map<std::string, KvEntry> kv_cache;
std::mutex kv_mutex;
}  // namespace

std::string hal::kv_get(const char* key, const std::string& def) {
    std::lock_guard<std::mutex> lock(kv_mutex);
    auto it = kv_cache.find(key);
    if (it != kv_cache.end()) return it->second.present ? it->second.value : def;
    size_t len = 0;
    if (nvs_get_blob(nvs, key, nullptr, &len) != ESP_OK) {
        kv_cache[key] = {false, ""};
        return def;
    }
    std::string v(len, '\0');
    if (len && nvs_get_blob(nvs, key, v.data(), &len) != ESP_OK) return def;
    if (v.size() <= KV_CACHE_MAX) kv_cache[key] = {true, v};
    return v;
}

void hal::kv_set(const char* key, const std::string& value) {
    std::lock_guard<std::mutex> lock(kv_mutex);
    kv_cache.erase(key);  // re-read on the next get (also when the write fails)
    if (nvs_set_blob(nvs, key, value.data(), value.size()) == ESP_OK) nvs_commit(nvs);
    else ESP_LOGE(TAG, "can't save setting %s", key);
}

void hal::kv_clear() {
    std::lock_guard<std::mutex> lock(kv_mutex);
    kv_cache.clear();
    nvs_erase_all(nvs);
    nvs_commit(nvs);
}

std::string hal::kv_export() {
    std::string out;
    nvs_iterator_t it = nullptr;
    esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, NVS_NS, NVS_TYPE_BLOB, &it);
    while (err == ESP_OK) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        out += std::string(info.key) + '=' + kv_get(info.key, "") + '\n';
        err = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    return out;
}

void hal::kv_import(const std::string& text) {
    std::lock_guard<std::mutex> lock(kv_mutex);
    kv_cache.clear();
    nvs_erase_all(nvs);
    size_t at = 0;
    while (at < text.size()) {
        size_t nl = text.find('\n', at);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(at, nl - at);
        size_t eq = line.find('=');
        if (eq != std::string::npos && eq > 0) {
            std::string key = line.substr(0, eq), value = line.substr(eq + 1);
            nvs_set_blob(nvs, key.c_str(), value.data(), value.size());
        }
        at = nl + 1;
    }
    nvs_commit(nvs);
}

// ---------- Storage ----------

namespace {
// LittleFS counts used space by walking the whole file system (slow with many
// files, and Settings asks every time it opens): kept until a write or delete
hal::StorageInfo flash_cache = {false, 0, 0};
bool flash_cache_ok = false;
} // namespace

hal::StorageInfo hal::flash_info() {
    if (flash_cache_ok) return flash_cache;
    size_t total = 0, used = 0;
    if (esp_littlefs_info(DATA_LABEL, &total, &used) != ESP_OK) return {false, 0, 0};
    flash_cache = {true, total, used};
    flash_cache_ok = true;
    return flash_cache;
}

hal::StorageInfo hal::sd_info() {
    SdLock lock;
    if (!lock.ok || !sd_mounted) return {false, 0, 0};
    uint64_t total = 0, free = 0;
    if (esp_vfs_fat_info(SD_MOUNT, &total, &free) != ESP_OK) return {false, 0, 0};
    return {true, total, total - free};
}

namespace {

void make_parents(const std::string& full, size_t from) {
    for (size_t slash = from; (slash = full.find('/', slash)) != std::string::npos; slash++)
        mkdir(full.substr(0, slash).c_str(), 0775);  // EEXIST is fine
}

bool read_file(const std::string& full, std::string& out) {
    FILE* f = fopen(full.c_str(), "rb");
    if (!f) return false;
    struct stat st;
    out.clear();
    if (stat(full.c_str(), &st) == 0) out.reserve(st.st_size);  // big files: one PSRAM block
    char buf[1024];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return true;
}

bool write_file(const std::string& full, const std::string& data) {
    FILE* f = fopen(full.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    return fclose(f) == 0 && ok;
}

std::vector<hal::FileEntry> list_folder(const std::string& dir) {
    std::vector<hal::FileEntry> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string full = dir + "/" + e->d_name;
        struct stat st;
        bool is_dir = e->d_type == DT_DIR;
        uint64_t size = 0;
        if (!is_dir && stat(full.c_str(), &st) == 0) size = st.st_size;
        out.push_back({e->d_name, is_dir, size});
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const hal::FileEntry& a, const hal::FileEntry& b) {
        return a.dir != b.dir ? a.dir : a.name < b.name;
    });
    return out;
}

std::string data_path(const char* path) { return std::string(DATA_MOUNT) + "/" + path; }

} // namespace

bool hal::sd_present() { return sd_mounted; }

void hal::sd_format(std::function<void(bool ok, std::string error)> done) {
    auto* job = new std::function<void(bool, std::string)>(std::move(done));
    auto task = [](void* arg) {
        auto* done = (std::function<void(bool, std::string)>*)arg;
        // Hold the card for the whole format: the mount task and UI file calls wait or fail
        xSemaphoreTake(sd_lock, portMAX_DELAY);
        esp_err_t err = sd_mounted ? esp_vfs_fat_sdcard_format(SD_MOUNT, card) : ESP_ERR_INVALID_STATE;
        if (err != ESP_OK && sd_mounted && sdmmc_get_status(card) != ESP_OK) {
            esp_vfs_fat_sdcard_unmount(SD_MOUNT, card);  // pulled out meanwhile
            card = nullptr;
            sd_mounted = false;
        }
        xSemaphoreGive(sd_lock);
        ESP_LOGI(TAG, "SD format: %s", esp_err_to_name(err));
        std::string why = err == ESP_OK                  ? ""
                          : err == ESP_ERR_INVALID_STATE ? "No SD card."
                                                         : std::string("Format failed (") + esp_err_to_name(err) + ").";
        esp32::post_to_ui([done, ok = err == ESP_OK, why] {
            (*done)(ok, why);
            delete done;
        });
        vTaskDeleteWithCaps(nullptr);
    };
    if (!sd_lock || xTaskCreatePinnedToCoreWithCaps(task, "sdfmt", 6144, job, 2, nullptr, 0,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        (*job)(false, "No SD card.");
        delete job;
    }
}

bool hal::sd_exists(const char* path) {
    SdLock lock;
    struct stat st;
    return lock.ok && sd_mounted && stat(sd_path(path).c_str(), &st) == 0;
}

bool hal::sd_read(const char* path, std::string& out) {
    SdLock lock;
    if (!lock.ok || !sd_mounted) return false;
    return read_file(sd_path(path), out);
}

bool hal::sd_write(const char* path, const std::string& data) {
    SdLock lock;
    if (!lock.ok || !sd_mounted) return false;
    std::string full = sd_path(path);
    make_parents(full, strlen(SD_MOUNT) + 1);
    return write_file(full, data);
}

bool hal::sd_remove(const char* path) {
    SdLock lock;
    if (!lock.ok || !sd_mounted) return false;
    std::string full = sd_path(path);
    return remove(full.c_str()) == 0 || rmdir(full.c_str()) == 0;
}

std::vector<hal::FileEntry> hal::sd_list(const char* dir) {
    SdLock lock;
    if (!lock.ok || !sd_mounted) return {};
    std::string full = *dir ? sd_path(dir) : std::string(SD_MOUNT);
    return list_folder(full);
}

bool hal::data_read(const char* path, std::string& out) { return read_file(data_path(path), out); }

bool hal::data_write(const char* path, const std::string& data) {
    std::string full = data_path(path);
    make_parents(full, strlen(DATA_MOUNT) + 1);
    flash_cache_ok = false;
    return write_file(full, data);
}

bool hal::data_remove(const char* path) {
    std::string full = data_path(path);
    flash_cache_ok = false;
    return remove(full.c_str()) == 0 || rmdir(full.c_str()) == 0;
}

std::vector<hal::FileEntry> hal::data_list(const char* dir) {
    return list_folder(*dir ? data_path(dir) : std::string(DATA_MOUNT));
}

// ---------- Firmware update ----------

namespace {

struct OtaJob {
    std::string image;
    std::function<void(int)> progress;
    std::function<void(bool, std::string)> done;
};

void ota_task(void* arg) {
    auto* job = (OtaJob*)arg;
    const std::string& img = job->image;
    std::string err;
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    esp_ota_handle_t h = 0;
    if (!slot) {
        err = "No free update slot.";
    } else if (img.size() > slot->size) {
        err = "The firmware is too big for this device.";
    } else if (esp_ota_begin(slot, img.size(), &h) != ESP_OK) {
        err = "Couldn't prepare the update slot.";
    } else {
        constexpr size_t CHUNK = 16 * 1024;
        int shown = -1;
        for (size_t at = 0; at < img.size(); at += CHUNK) {
            size_t n = img.size() - at < CHUNK ? img.size() - at : CHUNK;
            if (esp_ota_write(h, img.data() + at, n) != ESP_OK) {
                err = "Writing to flash failed.";
                esp_ota_abort(h);
                break;
            }
            int pct = (int)((at + n) * 95 / img.size());  // last 5 %: verify
            if (pct != shown) {
                shown = pct;
                esp32::post_to_ui([p = job->progress, pct] { p(pct); });
            }
        }
        // esp_ota_end checks the image (format, SHA-256) before it can be used
        if (err.empty() && esp_ota_end(h) != ESP_OK) err = "The firmware file is damaged.";
        if (err.empty() && esp_ota_set_boot_partition(slot) != ESP_OK) err = "Couldn't switch to the new firmware.";
    }
    esp32::post_to_ui([job, err] {
        if (err.empty()) job->progress(100);
        job->done(err.empty(), err);
        delete job;
    });
    vTaskDelete(nullptr);
}

} // namespace

void hal::ota_install(std::string image, std::function<void(int)> progress,
                      std::function<void(bool, std::string)> done) {
    auto* job = new OtaJob{std::move(image), std::move(progress), std::move(done)};  // no copy: it can be 3 MB
    // Core 0, so the UI keeps drawing the progress screen. Internal stack: checking
    // the image maps flash, which pauses the cache and asserts the stack isn't in PSRAM
    if (xTaskCreatePinnedToCore(ota_task, "ota", 8192, job, 3, nullptr, 0) != pdPASS) {
        job->done(false, "Not enough memory to start the update.");
        delete job;
    }
}

// ---------- Streamed install: download / SD card -> (inflate) -> app slot ----------

namespace {

struct StreamJob {
    std::string source, sha256;
    hal::Headers headers;
    std::function<void(int)> progress;
    std::function<void(bool, std::string, std::string)> done;
};

constexpr size_t IN_CHUNK = 8 * 1024;

// Reads the file from the network or the SD card, hashing every byte read
struct Source {
    esp_http_client_handle_t http = nullptr;
    FILE* file = nullptr;
    int64_t total = 0, read = 0;
    Sha256 sha;  // software: the hardware engine can fail when internal RAM is low

    ~Source() {
        if (http) esp_http_client_cleanup(http);
        if (file) {
            SdLock lock;
            fclose(file);
        }
    }
    bool open(const StreamJob& job, std::string& err) {
        if (job.source.compare(0, 3, "sd:") == 0) {
            SdLock lock;
            if (!lock.ok || !sd_mounted) return err = "The SD card isn't ready.", false;
            file = fopen(sd_path(job.source.c_str() + 3).c_str(), "rb");
            if (!file) return err = "Couldn't read the file from the SD card.", false;
            struct stat st;
            if (stat(sd_path(job.source.c_str() + 3).c_str(), &st) == 0) total = st.st_size;
            return true;
        }
        int status = 0;
        http = esp32::http_open(job.source, job.headers, status, total);
        if (!http) return err = "The download stopped. Check the Wi-Fi connection and try again.", false;
        if (status != 200) return err = "The server answered with error " + std::to_string(status) + ".", false;
        return true;
    }
    // Bytes read (0 = end of file), -1 = read error
    int next(uint8_t* buf, size_t n) {
        int got;
        if (file) {
            SdLock lock;  // per chunk: the UI can still list the card meanwhile
            got = lock.ok ? (int)fread(buf, 1, n, file) : -1;
            if (got == 0 && ferror(file)) got = -1;
        } else {
            got = esp_http_client_read(http, (char*)buf, n);
        }
        if (got > 0) {
            sha.update(buf, got);
            read += got;
        }
        return got;
    }
    std::string hex() {
        uint8_t d[32];
        sha.finish(d);
        char out[65];
        for (int i = 0; i < 32; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
        return out;
    }
};

// Writes the unpacked image into the slot, checking it's an app image first
struct Sink {
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    esp_ota_handle_t h = 0;
    bool begun = false;
    size_t written = 0;

    ~Sink() {
        if (begun) esp_ota_abort(h);
    }
    bool write(const uint8_t* p, size_t n, std::string& err) {
        if (!n) return true;
        if (!begun) {
            if (!slot) return err = "No free update slot.", false;
            if (p[0] != 0xE9) return err = "This isn't a firmware file.", false;
            if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK)
                return err = "Couldn't prepare the update slot.", false;
            begun = true;
        }
        if (written + n > slot->size) return err = "The firmware is too big for this device.", false;
        if (esp_ota_write(h, p, n) != ESP_OK) return err = "Writing to flash failed.", false;
        written += n;
        return true;
    }
    // esp_ota_end checks the image (chip, format, its own SHA-256)
    bool finish(std::string& version, std::string& err) {
        if (!begun) return err = "The file was empty.", false;
        begun = false;
        if (esp_ota_end(h) != ESP_OK) return err = "The firmware file is damaged.", false;
        esp_app_desc_t desc;
        if (esp_ota_get_partition_description(slot, &desc) != ESP_OK || strcmp(desc.project_name, "tonyos") != 0)
            return err = "This firmware isn't " OS_NAME ".", false;
        version = desc.version;
        if (!version.empty() && version[0] == 'v') version.erase(0, 1);
        return true;
    }
};

bool same_hex(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}

std::string stream_install(StreamJob& job, std::string& version) {
    std::string err;
    Source src;
    Sink sink;
    if (!src.open(job, err)) return err;

    // PSRAM is fine here: these buffers are only read by the CPU, flash writes copy them
    auto* in = (uint8_t*)heap_caps_malloc(IN_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    auto* dict = (uint8_t*)heap_caps_malloc(TINFL_LZ_DICT_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    // ~11 KB, CPU only: PSRAM (MALLOC_CAP_8BIT alone picks internal RAM first)
    auto* d = (tinfl_decompressor*)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    struct Free {
        void* p[3];
        ~Free() {
            for (void* x : p) heap_caps_free(x);
        }
    } free_all{{in, dict, d}};
    if (!in || !dict || !d) return "Not enough memory to start the update.";

    int shown = -1;
    auto report = [&] {
        if (src.total <= 0) return;
        int pct = (int)(src.read * 95 / src.total);  // last 5 %: checking
        if (pct == shown) return;
        shown = pct;
        esp32::post_to_ui([p = job.progress, pct] { p(pct); });
    };

    int n = src.next(in, IN_CHUNK);
    if (n <= 0) return n < 0 ? "The download stopped." : "The file was empty.";
    size_t have = n, at = 0;
    size_t header = 0;
    bool packed = gz::header_size(in, have, header);
    if (!packed && in[0] == 0x1F) return "The compressed file is damaged.";

    if (!packed) {  // plain .bin: straight through
        while (true) {
            if (!sink.write(in, have, err)) return err;
            report();
            n = src.next(in, IN_CHUNK);
            if (n < 0) return "The download stopped.";
            if (n == 0) break;
            have = n;
        }
    } else {
        tinfl_init(d);
        at = header;
        size_t dict_at = 0;
        bool more = true;  // more input after what's in `in`
        while (true) {
            size_t in_len = have - at, out_len = TINFL_LZ_DICT_SIZE - dict_at;
            tinfl_status st = tinfl_decompress(d, in + at, &in_len, dict, dict + dict_at, &out_len,
                                               more ? TINFL_FLAG_HAS_MORE_INPUT : 0);
            at += in_len;
            if (!sink.write(dict + dict_at, out_len, err)) return err;
            dict_at = (dict_at + out_len) & (TINFL_LZ_DICT_SIZE - 1);
            if (st == TINFL_STATUS_DONE) break;
            if (st < 0) return "The compressed file is damaged.";
            if (st == TINFL_STATUS_NEEDS_MORE_INPUT && at >= have) {
                if (!more) return "The compressed file is cut short.";
                n = src.next(in, IN_CHUNK);
                if (n < 0) return "The download stopped.";
                more = n > 0;
                have = n > 0 ? n : 0;
                at = 0;
                report();
            }
        }
        // The rest (the .gz trailer) still counts for the file's SHA-256
        while ((n = src.next(in, IN_CHUNK)) > 0) {}
        if (n < 0) return "The download stopped.";
    }

    if (!job.sha256.empty()) {
        std::string got = src.hex();
        if (!same_hex(got, job.sha256)) {
            ESP_LOGW(TAG, "sha256 %s, expected %s (%lld of %lld bytes)", got.c_str(), job.sha256.c_str(),
                     (long long)src.read, (long long)src.total);
            return "The downloaded file doesn't match the published one (SHA-256). Nothing was changed.";
        }
    }
    if (!sink.finish(version, err)) return err;
    if (esp_ota_set_boot_partition(sink.slot) != ESP_OK) return "Couldn't switch to the new firmware.";
    return "";
}

void stream_task(void* arg) {
    auto* job = (StreamJob*)arg;
    std::string version;
    esp32::wifi_fast(true);
    std::string err = stream_install(*job, version);
    esp32::wifi_fast(false);
    ESP_LOGI(TAG, "streamed install from %s: %s", job->source.c_str(), err.empty() ? version.c_str() : err.c_str());
    esp32::post_to_ui([job, err, version] {
        if (err.empty()) job->progress(100);
        job->done(err.empty(), err, version);
        delete job;
    });
    vTaskDelete(nullptr);
}

} // namespace

void hal::ota_install_stream(const std::string& source, const Headers& headers, const std::string& sha256,
                             std::function<void(int)> progress,
                             std::function<void(bool, std::string, std::string)> done) {
    auto* job = new StreamJob{source, sha256, headers, std::move(progress), std::move(done)};
    // Internal-RAM stack: flash writes pause the cache (a PSRAM stack asserts).
    // 12 KB: TLS runs in this task too. Core 0, with the radios.
    if (xTaskCreatePinnedToCore(stream_task, "ota_dl", 12 * 1024, job, 3, nullptr, 0) != pdPASS) {
        job->done(false, "Not enough memory to start the update.", "");
        delete job;
    }
}

bool hal::ota_unconfirmed() {
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

void hal::ota_confirm() { esp_ota_mark_app_valid_cancel_rollback(); }

namespace {

std::function<void(std::string)> serial_fn;

// UART0 is also the log console: the driver only takes over reading
void serial_task(void*) {
    std::string line;
    uint8_t c;
    while (true) {
        if (uart_read_bytes(UART_NUM_0, &c, 1, portMAX_DELAY) != 1) continue;
        if (c == '\r' || c == '\n') {
            if (!line.empty()) esp32::post_to_ui([l = std::move(line)] { if (serial_fn) serial_fn(l); });
            line.clear();
        } else if (line.size() < 512) {
            line += (char)c;
        }
    }
}

} // namespace

void hal::on_serial_line(std::function<void(std::string)> fn) {
    bool first = !serial_fn;
    serial_fn = std::move(fn);
    if (!first) return;
    if (uart_driver_install(UART_NUM_0, 1024, 0, 0, nullptr, 0) != ESP_OK) return;
    // Never touches flash: the stack can live in PSRAM
    xTaskCreatePinnedToCoreWithCaps(serial_task, "serial", 3072, nullptr, 1, nullptr, 0,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void hal::restart() { esp_restart(); }  // backlight_off_for_reset() runs first (shutdown handler)

void hal::power_off(bool wake_on_charger) {
    // Backlight pin held low through deep sleep, else it floats and the panel can light up
    backlight_off_for_reset();
    gpio_deep_sleep_hold_en();
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if constexpr (board::BAT_CHARGING != GPIO_NUM_NC) {
        // CHRG is open drain, low while charging: keep the RTC pull-up in deep
        // sleep (the normal GPIO pull-up is gone there) and wake when it goes low
        if (wake_on_charger && rtc_gpio_is_valid_gpio(board::BAT_CHARGING)) {
            rtc_gpio_init(board::BAT_CHARGING);
            rtc_gpio_set_direction(board::BAT_CHARGING, RTC_GPIO_MODE_INPUT_ONLY);
            rtc_gpio_pullup_en(board::BAT_CHARGING);
            rtc_gpio_pulldown_dis(board::BAT_CHARGING);
            esp_sleep_enable_ext0_wakeup(board::BAT_CHARGING, 0);
        }
    }
    esp_deep_sleep_start();  // radios go down with it; never returns
}

namespace {
struct BackgroundJob {
    std::function<void()> work, done;
};
QueueHandle_t background_queue = nullptr;

// One worker, jobs one after the other (its stack lives in PSRAM, so the jobs
// must not touch flash)
void background_worker(void*) {
    for (;;) {
        BackgroundJob* job = nullptr;
        if (xQueueReceive(background_queue, &job, portMAX_DELAY) != pdTRUE) continue;
        job->work();
        esp32::post_to_ui([done = std::move(job->done)] { if (done) done(); });
        delete job;
    }
}
} // namespace

void hal::background(std::function<void()> work, std::function<void()> done) {
    if (!background_queue) {
        background_queue = xQueueCreate(4, sizeof(BackgroundJob*));
        // Low priority on core 0: the radios keep their time, the UI stays on core 1
        xTaskCreatePinnedToCoreWithCaps(background_worker, "bg", 8192, nullptr, 2, nullptr, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    auto* job = new BackgroundJob{std::move(work), std::move(done)};
    if (xQueueSend(background_queue, &job, 0) != pdTRUE) {
        auto fn = std::move(job->done);
        delete job;
        if (fn) fn();  // `work` didn't run: the caller sees no result
    }
}

bool hal::gunzip(const std::string& in, std::string& out) {
    size_t at, len;
    uint32_t size;
    if (!gz::parse(in, at, len, size) || size > 8 * 1024 * 1024) return false;
    out.assign(size, '\0');  // PSRAM (big allocation)
    // The decompressor state is ~11 KB: heap, not the UI task's stack
    // ~11 KB, CPU only: PSRAM (MALLOC_CAP_8BIT alone picks internal RAM first)
    auto* d = (tinfl_decompressor*)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!d) return false;
    tinfl_init(d);
    size_t in_len = len, out_len = size;
    tinfl_status st = tinfl_decompress(d, (const mz_uint8*)in.data() + at, &in_len, (mz_uint8*)out.data(),
                                       (mz_uint8*)out.data(), &out_len, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    heap_caps_free(d);
    return st == TINFL_STATUS_DONE && out_len == size;
}

