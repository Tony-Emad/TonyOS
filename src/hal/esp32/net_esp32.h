#pragma once
// Shared by the ESP32 network files (Wi-Fi, web server, Bluetooth, updates).

#include "hal/hal.h"
#include "esp_http_client.h"

#include <cstdint>
#include <string>

namespace esp32 {

void ensure_netif();  // lwIP + default event loop, once (UI task)
// Wi-Fi power (hal::set_power): kept and applied whenever the driver starts
void wifi_set_power(bool long_sleep, bool low_tx);
// Update download: Wi-Fi without modem sleep while on (any task)
void wifi_fast(bool on);

// Opens an HTTP(S) request and follows redirects (dropping Authorization on
// the way: redirect targets are signed links). Returns the client positioned
// at the body (read it with esp_http_client_read, then esp_http_client_cleanup),
// or nullptr with status 0 when there's no connection. `length` is the
// Content-Length, or <= 0 when unknown. Blocks: call it from a worker task.
esp_http_client_handle_t http_open(const std::string& url, const hal::Headers& headers, int& status,
                                   int64_t& length, const std::string& method = "GET", const std::string& body = "");

} // namespace esp32
