/* LVGL OS layer for the board (LV_OS_CUSTOM, see lv_conf.h): FreeRTOS like
 * LVGL's own port, but the render threads keep their stacks in PSRAM so two of
 * them (one per core) don't cost 16 KB of the scarce internal RAM.
 * Implemented in src/hal/esp32/lv_os_esp32.c. */
#ifndef LV_OS_ESP32_H
#define LV_OS_ESP32_H

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

typedef struct {
    void (*callback)(void *);
    void * arg;
    TaskHandle_t task;
} lv_thread_t;

typedef struct {
    SemaphoreHandle_t mutex;  /* recursive: lv_lock() can nest */
} lv_mutex_t;

typedef struct {
    SemaphoreHandle_t sem;    /* binary: a signal before the wait isn't lost */
} lv_thread_sync_t;

#endif
