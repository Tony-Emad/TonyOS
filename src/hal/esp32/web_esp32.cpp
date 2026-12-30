// Web server for the ESP32: esp_http_server on port 80. Every request is
// handed to the TonyOS handler on the UI task; /ws is a WebSocket that only
// pushes "something changed" messages (live updates for the web panel).
#include "hal/hal.h"
#include "config.h"
#include "hal/esp32/net_esp32.h"
#include "hal/esp32/ui_queue.h"
#include "hal/esp32/gz_push.h"
#include "hal/esp32/mem_trace.h"

#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include <memory>

namespace {

const char* TAG = "web";
constexpr int PORT = 80;
constexpr TickType_t ANSWER_WAIT = pdMS_TO_TICKS(15000);

httpd_handle_t server = nullptr;
std::function<hal::WebResponse(const hal::WebRequest&)> handler;

struct Job {
    hal::WebRequest req;
    hal::WebResponse res;
    // Set when the server stopped waiting (answered 503): the request must not
    // run later anyway (a restart or a setting the client thinks failed)
    std::atomic<bool> cancelled{false};
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    ~Job() { vSemaphoreDelete(done); }
};

const char* status_line(int status) {
    switch (status) {
    case 200: return "200 OK";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 413: return "413 Payload Too Large";
    case 429: return "429 Too Many Requests";
    case 503: return "503 Service Unavailable";
    default:  return "500 Internal Server Error";
    }
}

std::string header(httpd_req_t* r, const char* name) {
    size_t len = httpd_req_get_hdr_value_len(r, name);
    if (!len) return "";
    std::string v(len + 1, '\0');
    httpd_req_get_hdr_value_str(r, name, v.data(), len + 1);
    v.resize(len);
    return v;
}

esp_err_t reply(httpd_req_t* r, int status, const std::string& type, const std::string& body) {
    httpd_resp_set_status(r, status_line(status));
    httpd_resp_set_type(r, type.c_str());
    if (status == 401) httpd_resp_set_hdr(r, "WWW-Authenticate", "Basic realm=\"" OS_NAME "\"");
    return httpd_resp_send(r, body.data(), body.size());
}

void run_on_ui(const std::shared_ptr<Job>& job) {
    esp32::post_to_ui([job] {
        if (!job->cancelled) job->res = handler(job->req);
        xSemaphoreGive(job->done);
    });
}

std::string json_text(const std::string& s) {  // a JSON string (the error texts and versions below)
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (c >= 0x20) out += (char)c;
    }
    return out + "\"";
}

// Ask the TonyOS handler (UI task) and wait for its answer
bool ask(const hal::WebRequest& in, hal::WebResponse& out) {
    auto job = std::make_shared<Job>();
    job->req = in;
    run_on_ui(job);
    if (xSemaphoreTake(job->done, ANSWER_WAIT) != pdTRUE) {
        job->cancelled = true;
        return false;
    }
    out = job->res;
    return true;
}

// ---------- Firmware upload, streamed ----------
// POST /api/update with a firmware .bin or .bin.gz: written to the other app
// slot while it arrives, 16 KB at a time (a .gz unpacked on the fly). Holding the whole 2.8 MB image needed one
// contiguous PSRAM block, which a running system often doesn't have: the
// allocation failed and the board aborted in the httpd task. Flash is written
// by a task with an internal-RAM stack (flash writes pause the cache, and the
// httpd stack is in PSRAM). The handler is asked first (/api/update/begin:
// password, the "Receiving update" screen) and told the result after
// (/api/update/done).

constexpr size_t CHUNK = 16 * 1024;
constexpr int QUEUE_LEN = 4;

struct Chunk {
    size_t len;  // 0 = end of upload; SIZE_MAX = upload aborted
    uint8_t data[CHUNK];
};

// End markers: static, so sending them can't fail for lack of memory (the
// writer task would otherwise wait forever on a queue that gets deleted)
struct Marker {
    size_t len;
};
Marker end_ok = {0}, end_aborted = {SIZE_MAX};

struct OtaStream {
    QueueHandle_t queue;
    SemaphoreHandle_t finished;
    esp_ota_handle_t ota = 0;
    const esp_partition_t* part = nullptr;
    std::string error, version;
};

// Runs until the end marker; the caller deletes the task after (locals freed first)
void ota_write_all(OtaStream* s) {
    bool begun = false, failed = false, first = true, packed = false;
    size_t written = 0;
    GzPush gz;
    // Unpacked image bytes -> the slot; the first ones must start an ESP32 app image (0xE9)
    auto put = [&](const uint8_t* p, size_t n) {
        if (!n) return true;
        if (!begun) {
            if (p[0] != 0xE9) return s->error = "this isn't a firmware file", false;
            if (esp_ota_begin(s->part, OTA_WITH_SEQUENTIAL_WRITES, &s->ota) != ESP_OK)
                return s->error = "couldn't start writing the update", false;
            begun = true;
        }
        if (written + n > s->part->size) return s->error = "the firmware is too big for this device", false;
        if (esp_ota_write(s->ota, p, n) != ESP_OK) return s->error = "writing the update failed", false;
        written += n;
        return true;
    };
    for (;;) {
        Chunk* c = nullptr;
        if (xQueueReceive(s->queue, &c, portMAX_DELAY) != pdTRUE) continue;
        size_t len = c->len;
        if (len && len != SIZE_MAX && !failed) {
            const uint8_t* p = c->data;
            size_t n = len;
            if (first) {  // a .gz (firmware.bin.gz) is unpacked on the fly
                first = false;
                packed = n > 1 && p[0] == 0x1F && p[1] == 0x8B;
                size_t used = 0;
                if (packed && !gz.start(p, n, used, s->error)) failed = true;
                p += used;
                n -= used;
            }
            if (!failed) failed = packed ? !gz.feed(p, n, put, s->error) : !put(p, n);
        }
        if (len == 0 && packed && !failed && !gz.done()) {
            s->error = "the compressed file is cut short";
            failed = true;
        }
        if (len != 0 && len != SIZE_MAX) free(c);  // the end markers are static
        if (len == 0 || len == SIZE_MAX) {
            if (len == SIZE_MAX && s->error.empty()) s->error = "the upload stopped";
            if (begun && (failed || len == SIZE_MAX)) esp_ota_abort(s->ota);
            else if (begun) {
                esp_app_desc_t desc;
                if (esp_ota_end(s->ota) != ESP_OK) s->error = "the firmware file is damaged";
                else if (esp_ota_get_partition_description(s->part, &desc) != ESP_OK ||
                         strcmp(desc.project_name, "tonyos") != 0)
                    s->error = "this firmware isn't " OS_NAME;
                else if (esp_ota_set_boot_partition(s->part) != ESP_OK) s->error = "couldn't select the new firmware";
                else s->version = desc.version;
            } else if (s->error.empty()) {
                s->error = "the file was empty";
            }
            ESP_LOGI(TAG, "upload: %u bytes, %s", (unsigned)written, s->error.empty() ? "ok" : s->error.c_str());
            return;
        }
    }
}

void ota_writer(void* arg) {
    auto* s = (OtaStream*)arg;
    ota_write_all(s);
    xSemaphoreGive(s->finished);
    vTaskDelete(nullptr);
}

esp_err_t stream_update(httpd_req_t* r, const hal::WebRequest& base) {
    hal::WebRequest ask_req = base;
    hal::WebResponse res;
    ask_req.path = "/api/update/begin";
    if (!ask(ask_req, res)) return reply(r, 503, "application/json", "{\"error\":\"busy\"}");
    if (res.status != 200) return reply(r, res.status, res.type, res.body);

    OtaStream s;
    s.part = esp_ota_get_next_update_partition(nullptr);
    s.queue = xQueueCreate(QUEUE_LEN, sizeof(Chunk*));
    s.finished = xSemaphoreCreateBinary();
    auto cleanup = [&] {
        vQueueDelete(s.queue);
        vSemaphoreDelete(s.finished);
    };
    if (!s.part || !s.queue || !s.finished ||
        xTaskCreatePinnedToCore(ota_writer, "ota_rx", 8192, &s, 3, nullptr, 0) != pdPASS) {
        if (s.queue && s.finished) cleanup();
        return reply(r, 500, "application/json", "{\"error\":\"not enough memory to start the update\"}");
    }

    bool aborted = false;
    for (size_t got = 0; got < r->content_len && !aborted;) {
        auto* c = (Chunk*)heap_caps_malloc(sizeof(Chunk), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!c) {
            aborted = true;
            break;
        }
        size_t want = std::min(CHUNK, r->content_len - got), have = 0;
        while (have < want) {
            int n = httpd_req_recv(r, (char*)c->data + have, want - have);
            if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
            if (n <= 0) {
                aborted = true;
                break;
            }
            have += n;
        }
        if (aborted) {
            free(c);
            break;
        }
        c->len = have;
        got += have;
        xQueueSend(s.queue, &c, portMAX_DELAY);
    }
    auto* end = (Chunk*)(aborted ? &end_aborted : &end_ok);
    xQueueSend(s.queue, &end, portMAX_DELAY);
    xSemaphoreTake(s.finished, portMAX_DELAY);  // the writer is done with the queue and `s`
    cleanup();

    // Tell TonyOS: it shows the result and restarts into the new version
    ask_req.path = "/api/update/done";
    ask_req.body = s.error.empty() ? "{\"ok\":true,\"version\":" + json_text(s.version) + "}"
                                   : "{\"ok\":false,\"error\":" + json_text(s.error) + "}";
    if (!ask(ask_req, res)) return reply(r, 503, "application/json", "{\"error\":\"busy\"}");
    return reply(r, res.status, res.type, res.body);
}

esp_err_t on_request(httpd_req_t* r) {
    auto job = std::make_shared<Job>();
    hal::WebRequest& req = job->req;
    req.method = r->method == HTTP_GET ? "GET" : r->method == HTTP_POST ? "POST" : r->method == HTTP_DELETE ? "DELETE" : "OTHER";
    std::string uri = r->uri;
    size_t q = uri.find('?');
    req.path = uri.substr(0, q);
    if (q != std::string::npos) req.query = uri.substr(q + 1);
    req.auth = header(r, "Authorization");
    req.host = header(r, "Host");
    req.origin = header(r, "Origin");
    req.csrf = header(r, "X-TonyOS");

    // Firmware: streamed into flash instead of held in memory
    if (r->method == HTTP_POST && req.path == "/api/update" && r->content_len > 64 * 1024) return stream_update(r, req);
    esp32::mem_note("web request");
    if (r->content_len > hal::WEB_MAX_BODY) return reply(r, 413, "application/json", "{\"error\":\"too big\"}");
    req.body.resize(r->content_len);  // big uploads land in PSRAM
    for (size_t got = 0; got < r->content_len;) {
        int n = httpd_req_recv(r, req.body.data() + got, r->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return ESP_FAIL;  // client went away
        got += n;
    }

    run_on_ui(job);
    if (xSemaphoreTake(job->done, ANSWER_WAIT) != pdTRUE) {
        job->cancelled = true;
        return reply(r, 503, "application/json", "{\"error\":\"busy\"}");
    }
    return reply(r, job->res.status, job->res.type, job->res.body);
}

esp_err_t on_ws(httpd_req_t* r) {
    if (r->method == HTTP_GET) return ESP_OK;  // handshake done
    httpd_ws_frame_t f = {};
    if (httpd_ws_recv_frame(r, &f, 0) != ESP_OK) return ESP_FAIL;
    if (f.len > 0 && f.len < 256) {  // the panel doesn't send anything useful: read and drop
        uint8_t buf[256];
        f.payload = buf;
        httpd_ws_recv_frame(r, &f, f.len);
    }
    return ESP_OK;
}

struct Push {
    std::string text;
};

void push_work(void* arg) {
    std::unique_ptr<Push> p((Push*)arg);
    int fds[16];
    size_t count = sizeof(fds) / sizeof(fds[0]);
    if (httpd_get_client_list(server, &count, fds) != ESP_OK) return;
    for (size_t i = 0; i < count; i++) {
        if (httpd_ws_get_fd_info(server, fds[i]) != HTTPD_WS_CLIENT_WEBSOCKET) continue;
        httpd_ws_frame_t f = {};
        f.type = HTTPD_WS_TYPE_TEXT;
        f.payload = (uint8_t*)p->text.data();
        f.len = p->text.size();
        httpd_ws_send_frame_async(server, fds[i], &f);
    }
}

} // namespace

int hal::web_start(std::function<WebResponse(const WebRequest&)> fn) {
    if (server) return PORT;
    esp32::ensure_netif();
    handler = std::move(fn);
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = PORT;
    cfg.stack_size = 8192;
    cfg.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;  // stack in PSRAM: internal RAM is the scarce one
    cfg.core_id = 0;  // with the radios, away from the UI
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true;  // a phone that left doesn't block new clients
    if (httpd_start(&server, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "server didn't start");
        server = nullptr;
        return 0;
    }
    httpd_uri_t ws = {};
    ws.uri = "/ws";
    ws.method = HTTP_GET;
    ws.handler = on_ws;
    ws.is_websocket = true;
    httpd_register_uri_handler(server, &ws);  // before the wildcard: first match wins
    for (httpd_method_t m : {HTTP_GET, HTTP_POST, HTTP_DELETE}) {
        httpd_uri_t u = {};
        u.uri = "/*";
        u.method = m;
        u.handler = on_request;
        httpd_register_uri_handler(server, &u);
    }
    ESP_LOGI(TAG, "listening on port %d", PORT);
    return PORT;
}

void hal::web_push(const std::string& text) {
    if (!server) return;
    // Sent from the server's own task, which owns the sockets
    auto* p = new Push{text};
    if (httpd_queue_work(server, push_work, p) != ESP_OK) delete p;
}
