// LVGL OS layer for the board (LV_OS_CUSTOM): lets LV_DRAW_SW_DRAW_UNIT_CNT
// render threads draw in parallel, one on each core. Like LVGL's FreeRTOS
// port, except the thread stacks are in PSRAM (render threads never write
// flash, so a PSRAM stack is safe) and the threads may run on either core.
#include "lvgl.h"
#include "esp_heap_caps.h"
#include "freertos/idf_additions.h"

// Same priority as the UI task: the UI task only waits while they draw
#define DRAW_PRIORITY 5

static void run_thread(void * p)
{
    lv_thread_t * t = (lv_thread_t *)p;
    t->callback(t->arg);
    vTaskSuspend(NULL);  // LVGL's draw threads never return; deleted with lv_thread_delete
}

lv_result_t lv_thread_init(lv_thread_t * thread, lv_thread_prio_t prio, void (*callback)(void *), size_t stack_size,
                           void * user_data)
{
    LV_UNUSED(prio);
    thread->callback = callback;
    thread->arg = user_data;
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(run_thread, "lv_draw", stack_size, thread, DRAW_PRIORITY,
                                                    &thread->task, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return ok == pdPASS ? LV_RESULT_OK : LV_RESULT_INVALID;
}

lv_result_t lv_thread_delete(lv_thread_t * thread)
{
    vTaskDeleteWithCaps(thread->task);
    return LV_RESULT_OK;
}

lv_result_t lv_mutex_init(lv_mutex_t * mutex)
{
    mutex->mutex = xSemaphoreCreateRecursiveMutex();
    return mutex->mutex ? LV_RESULT_OK : LV_RESULT_INVALID;
}

lv_result_t lv_mutex_lock(lv_mutex_t * mutex)
{
    return xSemaphoreTakeRecursive(mutex->mutex, portMAX_DELAY) == pdTRUE ? LV_RESULT_OK : LV_RESULT_INVALID;
}

lv_result_t lv_mutex_lock_isr(lv_mutex_t * mutex)
{
    LV_UNUSED(mutex);
    return LV_RESULT_INVALID;  // a recursive mutex can't be taken from an interrupt (TonyOS never does)
}

lv_result_t lv_mutex_unlock(lv_mutex_t * mutex)
{
    return xSemaphoreGiveRecursive(mutex->mutex) == pdTRUE ? LV_RESULT_OK : LV_RESULT_INVALID;
}

lv_result_t lv_mutex_delete(lv_mutex_t * mutex)
{
    vSemaphoreDelete(mutex->mutex);
    mutex->mutex = NULL;
    return LV_RESULT_OK;
}

lv_result_t lv_thread_sync_init(lv_thread_sync_t * sync)
{
    sync->sem = xSemaphoreCreateBinary();
    return sync->sem ? LV_RESULT_OK : LV_RESULT_INVALID;
}

lv_result_t lv_thread_sync_wait(lv_thread_sync_t * sync)
{
    return xSemaphoreTake(sync->sem, portMAX_DELAY) == pdTRUE ? LV_RESULT_OK : LV_RESULT_INVALID;
}

lv_result_t lv_thread_sync_signal(lv_thread_sync_t * sync)
{
    xSemaphoreGive(sync->sem);
    return LV_RESULT_OK;
}

lv_result_t lv_thread_sync_signal_isr(lv_thread_sync_t * sync)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(sync->sem, &woken);
    portYIELD_FROM_ISR(woken);
    return LV_RESULT_OK;
}

lv_result_t lv_thread_sync_delete(lv_thread_sync_t * sync)
{
    vSemaphoreDelete(sync->sem);
    sync->sem = NULL;
    return LV_RESULT_OK;
}
