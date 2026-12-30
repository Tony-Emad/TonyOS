#pragma once
// Performance test (Developer options): swipes the home pages by itself for a
// few seconds, counts the frames drawn and watches free RAM, then reports
// against the targets (>= 30 FPS while swiping, internal RAM above
// 40 KB free with Wi-Fi + Bluetooth + UI running).

#include <cstdint>
#include <functional>

namespace perf {

constexpr int TARGET_FPS = 30;
constexpr uint32_t TARGET_INTERNAL_FREE = 40 * 1024;

struct Result {
    int fps;                     // average while swiping
    int rotation;                // degrees, the test runs in the current rotation
    uint32_t internal_min;       // lowest internal free RAM seen during the test
    uint32_t internal_min_boot;  // lowest since boot (0 = unknown, simulator)
    uint32_t psram_min;
    bool wifi, bt;               // radios on during the test
};

void run(std::function<void(const Result&)> done);  // shows the home screen meanwhile
bool running();

} // namespace perf
