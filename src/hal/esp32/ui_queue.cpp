#include "hal/esp32/ui_queue.h"
#include "lvgl.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <vector>

namespace {

SemaphoreHandle_t lock = nullptr;
std::vector<std::function<void()>> queue;
TaskHandle_t ui_task = nullptr;  // set by the first pump (on the UI task)

void drain(lv_timer_t*) {
    std::vector<std::function<void()>> ready;
    xSemaphoreTake(lock, portMAX_DELAY);
    ready.swap(queue);
    xSemaphoreGive(lock);
    for (auto& fn : ready) fn();
}

} // namespace

void esp32::ui_queue_start() {
    if (lock) return;
    lock = xSemaphoreCreateMutex();
    lv_timer_create(drain, 50, nullptr);  // backup; the UI loop pumps on every pass
}

void esp32::ui_queue_pump() {
    if (!lock) return;
    if (!ui_task) ui_task = xTaskGetCurrentTaskHandle();
    drain(nullptr);
}

void esp32::ui_wait(uint32_t ms) {
    // Always one tick, so the idle task on this core runs even when posts
    // never stop (a notify that comes meanwhile stays pending)
    vTaskDelay(1);
    if (ms > 1) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ms - 1));
    else ulTaskNotifyTake(pdTRUE, 0);  // clear a pending notify
}

void esp32::post_to_ui(std::function<void()> fn) {
    xSemaphoreTake(lock, portMAX_DELAY);
    queue.push_back(std::move(fn));
    TaskHandle_t t = ui_task;
    xSemaphoreGive(lock);
    if (t) xTaskNotifyGive(t);
}
