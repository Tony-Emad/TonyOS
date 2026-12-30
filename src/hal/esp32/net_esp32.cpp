// HAL network side for the ESP32: Wi-Fi station mode, mDNS name, internet
// time (SNTP) and HTTPS requests. The web server is in web_esp32.cpp, the
// Bluetooth remote in ble_esp32.cpp.
#include "hal/hal.h"
#include "config.h"
#include "hal/esp32/net_esp32.h"
#include "hal/esp32/ui_queue.h"
#include "hal/esp32/mem_trace.h"

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

using esp32::post_to_ui;

const char* TAG = "wifi";

// ---------- Wi-Fi state ----------
// Written by the Wi-Fi event handler (system event task), read by the UI
std::mutex lock;
bool started = false;
bool radio_off = false;  // hal::wifi_radio(false): driver kept, radio stopped (UI task only)
bool connected = false;
bool user_disconnect = false;  // our own disconnect: not a failed attempt
std::string ssid, ip;
std::function<void(bool)> pending;  // connect() result, called once
// Everyone waiting for the scan under way: a second wifi_scan() joins it
// instead of replacing the first caller (who then never got an answer)
using ScanDone = std::function<void(std::vector<hal::WifiNetwork>)>;
std::vector<ScanDone> scan_waiting;
int64_t scan_started_us = 0;
constexpr int64_t SCAN_STALE_US = 15 * 1000000;  // no SCAN_DONE by then: start over

void answer_scan(std::vector<ScanDone> fns, std::vector<hal::WifiNetwork> list) {
    if (fns.empty()) return;
    post_to_ui([fns = std::move(fns), list = std::move(list)] {
        for (auto& fn : fns) fn(list);
    });
}
esp_timer_handle_t connect_timer = nullptr;

// Power wishes from hal::set_power (UI task), applied once the driver runs
bool ps_long = false;  // sleep through more beacons (screen off, on battery)
bool tx_low = false;   // Battery saver: lower transmit power
std::atomic<bool> fast_download{false};  // esp32::wifi_fast: no modem sleep while an update downloads
void apply_wifi_power() {
    if (!started || radio_off) return;
    // An update download: awake the whole time (modem sleep slowed it to ~80 s).
    // Refused while the Bluetooth controller runs (it needs modem sleep): then as usual.
    if (fast_download && esp_wifi_set_ps(WIFI_PS_NONE) == ESP_OK) {
        esp_wifi_set_max_tx_power(80);
        return;
    }
    // MIN_MODEM wakes for every DTIM beacon (~100-300 ms); MAX_MODEM only every
    // listen interval (3 beacons): less radio time, a bit slower to answer.
    // (Never WIFI_PS_NONE: Bluetooth shares the antenna and needs modem sleep.)
    esp_wifi_set_ps(ps_long ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM);
    // Units of 0.25 dBm: 60 = 15 dBm, 80 = 20 dBm (the default). Smaller TX
    // peaks let a small cell's voltage sag less.
    esp_wifi_set_max_tx_power(tx_low ? 60 : 80);
}

void finish_connect(bool ok) {
    std::function<void(bool)> fn;
    {
        std::lock_guard<std::mutex> g(lock);
        fn.swap(pending);
    }
    if (connect_timer) esp_timer_stop(connect_timer);
    if (fn) post_to_ui([fn, ok] { fn(ok); });
}

void start_time_sync() {
    static bool once = false;
    if (once) return;
    once = true;
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_setservername(1, "time.google.com");
    sntp_set_time_sync_notification_cb([](struct timeval*) { ESP_LOGI(TAG, "time synced"); });
    esp_sntp_init();
}

void on_event(void*, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = 0;
        esp_wifi_scan_get_ap_num(&n);
        std::vector<wifi_ap_record_t> recs(n);
        if (n) esp_wifi_scan_get_ap_records(&n, recs.data());
        std::vector<hal::WifiNetwork> list;
        for (uint16_t i = 0; i < n; i++) {
            std::string name((const char*)recs[i].ssid);
            if (name.empty()) continue;  // hidden network
            bool dup = false;            // several access points, one name: keep the strongest
            for (auto& w : list) {
                if (w.ssid == name) {
                    if (recs[i].rssi > w.rssi) w.rssi = recs[i].rssi;
                    dup = true;
                }
            }
            if (!dup) list.push_back({name, recs[i].rssi, recs[i].authmode != WIFI_AUTH_OPEN});
        }
        std::vector<ScanDone> fns;
        {
            std::lock_guard<std::mutex> g(lock);
            fns.swap(scan_waiting);
        }
        answer_scan(std::move(fns), std::move(list));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        auto* d = (wifi_event_sta_disconnected_t*)data;
        bool mine;
        {
            std::lock_guard<std::mutex> g(lock);
            connected = false;
            ip.clear();
            mine = user_disconnect;
            user_disconnect = false;
        }
        ESP_LOGW(TAG, "disconnected (reason %d)", d->reason);  // shown: the app logs only warnings
        if (!mine) finish_connect(false);  // wrong password, network gone, ...
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto* e = (ip_event_got_ip_t*)data;
        char buf[16];
        snprintf(buf, sizeof(buf), IPSTR, IP2STR(&e->ip_info.ip));
        {
            std::lock_guard<std::mutex> g(lock);
            connected = true;
            ip = buf;
        }
        ESP_LOGI(TAG, "connected, IP %s", buf);
        start_time_sync();
        finish_connect(true);
    }
}

// Returns false when the Wi-Fi driver could not start. That happens when
// internal RAM is short (BLE + display buffers use most of it): the driver
// needs internal DMA memory and esp_wifi_init() returns ESP_ERR_NO_MEM.
// It used to be ESP_ERROR_CHECK, which aborted and restarted the whole OS
// ("crash in task ui ... ensure_wifi"). Now the caller just gets a failure
// and the next Wi-Fi use tries again.
bool ensure_wifi() {
    if (started) {
        if (radio_off) hal::wifi_radio(true);
        return !radio_off;
    }
    esp32::ensure_netif();
    static esp_netif_t* sta = nullptr;  // once: a retry must not add a second netif
    if (!sta) {
        sta = esp_netif_create_default_wifi_sta();
        if (!sta) {
            ESP_LOGE(TAG, "netif create failed");
            return false;
        }
        esp_netif_set_hostname(sta, HOSTNAME);  // shows up in the router's device list
    }
    static bool mdns_done = false;
    if (!mdns_done && mdns_init() == ESP_OK) {  // http://tonyos.local
        mdns_done = true;
        mdns_hostname_set(HOSTNAME);
        mdns_instance_name_set(OS_NAME);
        mdns_service_add(OS_NAME, "_http", "_tcp", 80, nullptr, 0);
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s (internal free %u, largest %u)", esp_err_to_name(err),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
        return false;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);  // saved networks live in TonyOS settings (core/network)
    static bool handlers = false;
    if (!handlers) {
        handlers = true;
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr);
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr);
    }
    esp_wifi_set_mode(WIFI_MODE_STA);
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
        esp_wifi_deinit();  // free the driver so the next try starts clean
        return false;
    }
    if (!connect_timer) {
        esp_timer_create_args_t t = {};
        t.callback = [](void*) { finish_connect(false); };  // no answer at all: give up
        t.name = "wifi_connect";
        esp_timer_create(&t, &connect_timer);
    }
    started = true;
    apply_wifi_power();
    return true;
}


struct Request {
    std::string method, url, body;
    std::function<void(int, std::string)> done;
    hal::Headers headers;
};

esp_http_client_method_t method_of(const std::string& m) {
    if (m == "POST") return HTTP_METHOD_POST;
    if (m == "PUT") return HTTP_METHOD_PUT;
    if (m == "DELETE") return HTTP_METHOD_DELETE;
    if (m == "PATCH") return HTTP_METHOD_PATCH;
    return HTTP_METHOD_GET;
}

void http_run(Request* req) {
    esp32::mem_note("http");
    int status = 0;
    int64_t length = 0;
    std::string body;
    esp_http_client_handle_t client = esp32::http_open(req->url, req->headers, status, length, req->method, req->body);
    if (client) {
        // Cut at HTTP_MAX_BODY: a huge page or an endless stream would fill the
        // PSRAM, and a failed allocation aborts (no C++ exceptions)
        if (length > 0) body.reserve((size_t)std::min<int64_t>(length, hal::HTTP_MAX_BODY));
        char buf[1024];
        int n;
        while (body.size() < hal::HTTP_MAX_BODY && (n = esp_http_client_read(client, buf, sizeof(buf))) > 0)
            body.append(buf, std::min((size_t)n, hal::HTTP_MAX_BODY - body.size()));
        esp_http_client_cleanup(client);
    }

    post_to_ui([done = std::move(req->done), status, body = std::move(body)] { done(status, body); });
    delete req;
}

// One worker runs the requests in turn. A task per request put two 8 KB
// stacks in internal RAM at boot (update check + others) and set off the
// low-memory warning; this stack lives in PSRAM (the task never writes flash).
QueueHandle_t http_queue = nullptr;

void http_worker(void*) {
    Request* req;
    while (true) {
        if (xQueueReceive(http_queue, &req, portMAX_DELAY) == pdTRUE) http_run(req);
    }
}

} // namespace

esp_http_client_handle_t esp32::http_open(const std::string& url, const hal::Headers& headers, int& status,
                                           int64_t& length, const std::string& method, const std::string& body) {
    status = 0;
    length = 0;
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.crt_bundle_attach = esp_crt_bundle_attach;  // HTTPS with the built-in CA list
    cfg.timeout_ms = 15000;
    cfg.user_agent = OS_NAME;
    // GitHub download links redirect to a long signed URL: room for it both ways
    cfg.buffer_size = 4096;
    cfg.buffer_size_tx = 4096;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return nullptr;
    esp_http_client_set_method(client, method_of(method));
    for (const auto& [k, v] : headers) esp_http_client_set_header(client, k.c_str(), v.c_str());
    for (int hop = 0; hop < 5; hop++) {
        esp_err_t err = esp_http_client_open(client, body.size());
        if (err != ESP_OK) {
            // Shown: "Can't reach the server" is otherwise the same for a server
            // that is down and for TLS / sockets out of internal RAM
            std::string host = url.substr(0, url.find('/', url.find("//") + 2));
            ESP_LOGW(TAG, "%s %s failed: %s (internal free %u, largest %u)", method.c_str(), host.c_str(),
                     esp_err_to_name(err), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
            break;
        }
        if (!body.empty() && esp_http_client_write(client, body.data(), body.size()) < 0) break;
        length = esp_http_client_fetch_headers(client);
        status = esp_http_client_get_status_code(client);
        if (status >= 301 && status <= 308 && status != 304 && status != 305 && status != 306) {
            // open/read don't follow redirects on their own
            esp_http_client_flush_response(client, nullptr);
            if (esp_http_client_set_redirection(client) != ESP_OK) break;
            // Redirect targets are signed download links: a token there is refused (and shouldn't leak)
            esp_http_client_delete_header(client, "Authorization");
            status = 0;
            continue;
        }
        if (status) return client;
        break;
    }
    status = 0;
    esp_http_client_cleanup(client);
    return nullptr;
}

// First network use is always on the UI task (HAL calls come from the UI)
void esp32::wifi_fast(bool on) {
    fast_download = on;
    apply_wifi_power();
}

void esp32::wifi_set_power(bool long_sleep, bool low_tx) {
    if (long_sleep == ps_long && low_tx == tx_low) return;
    ps_long = long_sleep;
    tx_low = low_tx;
    apply_wifi_power();
}

void esp32::ensure_netif() {
    static bool done = false;
    if (done) return;
    done = true;
    esp_netif_init();
    esp_event_loop_create_default();
}

void hal::http_get(const std::string& url, std::function<void(int, std::string)> done, const Headers& headers) {
    http_request("GET", url, "", std::move(done), headers);
}

void hal::http_request(const std::string& method, const std::string& url, const std::string& body,
                       std::function<void(int, std::string)> done, const Headers& headers) {
    esp32::ensure_netif();
    auto* req = new Request{method, url, body, std::move(done), headers};
    if (!http_queue) {
        http_queue = xQueueCreate(8, sizeof(Request*));
        // TLS needs a big stack; core 0 with the radios, away from the UI
        xTaskCreatePinnedToCoreWithCaps(http_worker, "http", 8192, nullptr, 4, nullptr, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (xQueueSend(http_queue, &req, 0) != pdTRUE) {
        post_to_ui([done = std::move(req->done)] { done(0, ""); });
        delete req;
    }
}

// ---------- Wi-Fi ----------

void hal::wifi_scan(std::function<void(std::vector<WifiNetwork>)> done) {
    if (!ensure_wifi()) {
        ESP_LOGW(TAG, "scan skipped: Wi-Fi driver not running");
        post_to_ui([done] { done({}); });
        return;
    }
    bool running;
    std::vector<ScanDone> stale;
    {
        std::lock_guard<std::mutex> g(lock);
        int64_t now = esp_timer_get_time();
        running = !scan_waiting.empty() && now - scan_started_us < SCAN_STALE_US;
        if (!running) {
            stale.swap(scan_waiting);  // a scan that never answered
            scan_started_us = now;
        }
        scan_waiting.push_back(std::move(done));
    }
    answer_scan(std::move(stale), {});
    if (running) return;  // joins the scan under way
    esp32::mem_note("wifi scan");
    esp_err_t err = esp_wifi_scan_start(nullptr, false);
    if (err != ESP_OK) {
        // The driver refuses a scan while it is joining a network. Auto-reconnect
        // to a saved network out of range keeps it joining nearly all the time,
        // so every scan came back empty ("No other networks found"). A scan the
        // user (or auto-connect) asked for wins: cancel the join, scan again.
        bool is_connected;
        {
            std::lock_guard<std::mutex> g(lock);
            is_connected = connected;
            if (!is_connected) user_disconnect = true;  // the "disconnected" event is ours
        }
        if (!is_connected) {
            finish_connect(false);
            esp_wifi_disconnect();
            err = esp_wifi_scan_start(nullptr, false);
        }
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan start failed: %s", esp_err_to_name(err));
        std::vector<ScanDone> fns;
        {
            std::lock_guard<std::mutex> g(lock);
            fns.swap(scan_waiting);
        }
        answer_scan(std::move(fns), {});
    }
}

void hal::wifi_connect(const std::string& name, const std::string& password, std::function<void(bool)> done) {
    esp32::mem_note("wifi connect");
    if (!ensure_wifi()) {
        post_to_ui([done] { done(false); });
        return;
    }
    bool was_trying;
    {
        std::lock_guard<std::mutex> g(lock);
        was_trying = (bool)pending;
    }
    finish_connect(false);  // an older attempt still waiting: it lost
    wifi_config_t cfg = {};
    strncpy((char*)cfg.sta.ssid, name.c_str(), sizeof(cfg.sta.ssid));
    strncpy((char*)cfg.sta.password, password.c_str(), sizeof(cfg.sta.password));
    cfg.sta.pmf_cfg.capable = true;
    {
        std::lock_guard<std::mutex> g(lock);
        pending = std::move(done);
        ssid = name;
        // Leaving the current network (or cancelling an attempt) fires a
        // "disconnected" event that isn't this attempt failing
        user_disconnect = connected || was_trying;
    }
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    esp_wifi_connect();
    esp_timer_start_once(connect_timer, 20 * 1000 * 1000);
}

void hal::wifi_disconnect() {
    if (!started) return;
    {
        std::lock_guard<std::mutex> g(lock);
        user_disconnect = true;
    }
    finish_connect(false);
    esp_wifi_disconnect();
}

void hal::wifi_radio(bool on) {
    if (!started) return;  // never started: the first connect starts it
    if (!on) {
        if (radio_off) return;
        {
            std::lock_guard<std::mutex> g(lock);
            user_disconnect = true;  // the "disconnected" event is ours, not a failure
        }
        finish_connect(false);
        esp_wifi_stop();
        {
            std::lock_guard<std::mutex> g(lock);
            connected = false;
            ip.clear();
        }
        radio_off = true;
        ESP_LOGI(TAG, "radio off");
        return;
    }
    if (!radio_off) return;
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
        return;
    }
    radio_off = false;
    apply_wifi_power();
    ESP_LOGI(TAG, "radio on");
}

hal::WifiStatus hal::wifi_status() {
    WifiStatus st = {false, "", 0, "", ""};
    if (!started) return st;
    {
        std::lock_guard<std::mutex> g(lock);
        st.connected = connected;
        st.ssid = connected ? ssid : "";
        st.ip = ip;
    }
    wifi_ap_record_t ap;
    if (st.connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) st.rssi = ap.rssi;
    uint8_t mac[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK) {
        char buf[18];
        snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        st.mac = buf;
    }
    return st;
}

