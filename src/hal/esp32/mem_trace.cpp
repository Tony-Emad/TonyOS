#include "hal/esp32/mem_trace.h"
#include "hal/hal.h"

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"

namespace {

struct Count {
    const char* what;
    uint32_t n;
};
constexpr int MAX_KINDS = 16;
Count counts[MAX_KINDS];
int kinds = 0;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;  // short sections, any task (no heap use inside)

} // namespace

void esp32::mem_note(const char* what) {
    portENTER_CRITICAL_SAFE(&mux);
    int i = 0;
    while (i < kinds && counts[i].what != what) i++;
    if (i < kinds) counts[i].n++;
    else if (kinds < MAX_KINDS) counts[kinds++] = {what, 1};
    portEXIT_CRITICAL_SAFE(&mux);
}

std::string hal::mem_activity() {
    Count copy[MAX_KINDS];
    int n;
    portENTER_CRITICAL_SAFE(&mux);
    n = kinds;
    for (int i = 0; i < n; i++) copy[i] = counts[i];
    kinds = 0;
    portEXIT_CRITICAL_SAFE(&mux);
    std::string out;
    for (int i = 0; i < n; i++) {
        if (!out.empty()) out += ", ";
        out += copy[i].what;
        if (copy[i].n > 1) out += " x" + std::to_string(copy[i].n);
    }
    return out;
}

void hal::mem_dump() {
    // To the serial console: every internal heap region, free / largest block / lowest
    heap_caps_print_heap_info(MALLOC_CAP_INTERNAL);
}
