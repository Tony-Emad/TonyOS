#include "hal/hal.h"
#include "config.h"
#include "lvgl.h"
#include "hal/sim/sim.h"
#include "hal/gzip_header.h"
#include "src/display/lv_display_private.h"  // the SDL driver's flush callback

#include <CommonCrypto/CommonDigest.h>
#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <netinet/in.h>
#include <strings.h>
#include <random>
#include <sys/socket.h>
#include <map>
#include <mach/mach.h>
#include <mutex>
#include <sstream>
#include <thread>
#include <unistd.h>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;

namespace {

std::map<std::string, std::string> kv;
std::string kv_path;
std::string sd_root;  // the folder ~/TonyOS-SD stands in for the SD card
std::string data_root;  // ~/.tonyos_sim_data stands in for the LittleFS partition
constexpr uint64_t SIM_SD_SIZE = 32ull * 1024 * 1024 * 1024;
lv_obj_t* dim_overlay = nullptr;  // fakes the backlight

// Finished web requests waiting to be handed to the UI thread
std::mutex http_mutex;
std::vector<std::function<void()>> http_done;

void http_poll(lv_timer_t*) {
    std::vector<std::function<void()>> ready;
    {
        std::lock_guard<std::mutex> lock(http_mutex);
        ready.swap(http_done);
    }
    for (auto& fn : ready) fn();
}

} // namespace

void sim::post(std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(http_mutex);
    http_done.push_back(std::move(fn));
}

namespace {

// Fake radios
// Starts connected to TonyNet, like a board that remembers its last network
hal::WifiStatus wifi_now{true, "TonyNet", -48, "192.168.1.42", "02:00:00:54:4F:53"};
std::vector<std::string> wifi_known = {"TonyNet"};  // reconnect without a password
std::vector<hal::BtDevice> bt_devices = {
    {"My phone", "4C:11:AE:20:91:3B", true},
    {"Work laptop", "A8:7C:01:5E:22:F0", false},
};

// Run `fn` once after `ms` on the UI thread (fakes radio delays)
void later(uint32_t ms, std::function<void()> fn) {
    auto* f = new std::function<void()>(std::move(fn));
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        auto* f = (std::function<void()>*)lv_timer_get_user_data(t);
        (*f)();
        delete f;
    }, ms, f);
    lv_timer_set_repeat_count(t, 1);
}

// Unrotated copy of the screen for `make shots` (the SDL driver keeps its own
// rotated one). Filled by wrapping the driver's flush callback.
std::vector<uint16_t> shot_frame(SCREEN_W * SCREEN_H);
lv_display_flush_cb_t sdl_flush = nullptr;

void flush_and_copy(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    int32_t w = lv_area_get_width(area);
    uint32_t stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
    for (int32_t y = area->y1; y <= area->y2; y++) {
        memcpy(&shot_frame[y * SCREEN_W + area->x1], px_map + (y - area->y1) * stride, w * 2);
    }
    sdl_flush(disp, area, px_map);
}

void kv_parse(std::istream& in) {
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
}

void kv_load() {
    std::ifstream f(kv_path);
    kv_parse(f);
}

void kv_write() {
    std::ofstream f(kv_path);
    f << hal::kv_export();
}

uint64_t folder_size(const std::string& dir) {
    uint64_t total = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::end(it); it.increment(ec))
        if (it->is_regular_file(ec)) total += it->file_size(ec);
    return total;
}

} // namespace

void hal::init() {
    lv_display_t* disp = lv_sdl_window_create(SCREEN_W, SCREEN_H);  // also sets the tick source
    lv_sdl_window_set_title(disp, OS_NAME " Simulator");
    sdl_flush = disp->flush_cb;
    lv_display_set_flush_cb(disp, flush_and_copy);
    lv_sdl_mouse_create();
    lv_sdl_mousewheel_create();
    lv_sdl_keyboard_create();

    const char* home = getenv("HOME");
    kv_path = std::string(home ? home : ".") + "/.tonyos_sim_settings";
    const char* sd = getenv("TONYOS_SD");  // override, used by `make shots`
    sd_root = sd ? sd : std::string(home ? home : ".") + "/TonyOS-SD";
    data_root = std::string(home ? home : ".") + "/.tonyos_sim_data";
    kv_load();

    lv_timer_create(http_poll, 50, nullptr);

    dim_overlay = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(dim_overlay);
    lv_obj_set_size(dim_overlay, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(dim_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(dim_overlay, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(dim_overlay, LV_OBJ_FLAG_CLICKABLE);
}

void hal::delay_ms(uint32_t ms) { usleep(ms * 1000); }

uint32_t hal::micros() {
    return (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

void hal::set_brightness(uint8_t pct) {
    if (pct > 100) pct = 100;
    lv_obj_set_style_bg_opa(dim_overlay, (lv_opa_t)((100 - pct) * 255 / 100), 0);
}

std::string hal::kv_get(const char* key, const std::string& def) {
    auto it = kv.find(key);
    return it == kv.end() ? def : it->second;
}

void hal::kv_set(const char* key, const std::string& value) {
    kv[key] = value;
    kv_write();
}

void hal::kv_clear() {
    kv.clear();
    kv_write();
}

std::string hal::kv_export() {
    std::string out;
    for (auto& [k, v] : kv) out += k + '=' + v + '\n';
    return out;
}

void hal::kv_import(const std::string& text) {
    kv.clear();
    std::istringstream in(text);
    kv_parse(in);
    kv_write();
}

const char* hal::platform_name() { return "macOS Simulator"; }

bool hal::audio_available() { return false; }
void hal::audio_set_enabled(bool) {}
void hal::audio_tone(uint32_t, uint32_t) {}

void hal::set_power(const PowerState&) {}  // nothing to save on a Mac

hal::BatteryReading hal::battery_read() {
    const char* env = getenv("TONYOS_BATTERY");  // "85" or "85c" (charging)
    if (!env || !*env) return {0, -1};
    int pct = std::max(0, std::min(100, atoi(env)));
    bool charging = strchr(env, 'c') != nullptr;
    // The inverse of core/devbattery's Li-ion curve, so the status bar shows `pct`
    static const int V[] = {3300, 3500, 3600, 3700, 3750, 3800, 3850, 3900, 4000, 4100, 4200};
    static const int P[] = {0, 5, 10, 20, 30, 40, 50, 60, 75, 90, 100};
    int mv = 4200;
    for (int i = 1; i < 11; i++)
        if (pct <= P[i]) {
            mv = V[i - 1] + (pct - P[i - 1]) * (V[i] - V[i - 1]) / (P[i] - P[i - 1]) + 1;
            break;
        }
    return {mv, charging ? 1 : 0};
}

std::string hal::boot_problem() { return ""; }

uint32_t hal::random32() {
    static std::random_device rd;
    return rd();
}

hal::MemInfo hal::mem_info() {
    // The board's RAM can't be measured here; report what the simulator itself uses
    MemInfo m{};
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &count) == KERN_SUCCESS)
        m.process_used = info.resident_size;
    return m;
}

std::vector<hal::TaskStack> hal::task_stacks() { return {}; }
std::string hal::mem_activity() { return ""; }
void hal::mem_dump() {}

hal::StorageInfo hal::flash_info() {
    std::error_code ec;
    uint64_t used = fs::exists(kv_path, ec) ? fs::file_size(kv_path, ec) : 0;
    return {true, DATA_PARTITION_SIZE, used};
}

hal::StorageInfo hal::sd_info() {
    std::error_code ec;
    if (!fs::is_directory(sd_root, ec)) return {false, 0, 0};
    return {true, SIM_SD_SIZE, folder_size(sd_root)};
}

bool hal::sd_present() {
    std::error_code ec;
    return fs::is_directory(sd_root, ec);
}

void hal::sd_format(std::function<void(bool ok, std::string error)> done) {
    std::string root = sd_root;
    auto ok = std::make_shared<bool>(false);
    background([root, ok] {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) return;
        for (const auto& e : fs::directory_iterator(root, ec)) fs::remove_all(e.path(), ec);
        *ok = !ec;
    }, [done = std::move(done), ok] { done(*ok, *ok ? "" : "Could not empty ~/TonyOS-SD."); });
}

bool hal::sd_exists(const char* path) {
    std::error_code ec;
    return fs::is_directory(sd_root, ec) && fs::exists(sd_root + "/" + path, ec);
}

bool hal::sd_read(const char* path, std::string& out) {
    if (!sd_exists(path)) return false;
    std::ifstream f(sd_root + "/" + path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return (bool)f;
}

bool hal::sd_write(const char* path, const std::string& data) {
    std::error_code ec;
    if (!fs::is_directory(sd_root, ec)) return false;
    fs::path full = fs::path(sd_root) / path;
    fs::create_directories(full.parent_path(), ec);
    std::ofstream f(full, std::ios::binary);
    f << data;
    return (bool)f;
}

bool hal::sd_remove(const char* path) {
    std::error_code ec;
    return sd_exists(path) && fs::remove(fs::path(sd_root) / path, ec);
}

namespace {

std::vector<hal::FileEntry> list_folder(const fs::path& dir) {
    std::vector<hal::FileEntry> out;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::end(it); it.increment(ec)) {
        std::string name = it->path().filename().string();
        if (name.empty() || name[0] == '.') continue;  // macOS .DS_Store and friends
        bool d = it->is_directory(ec);
        out.push_back({name, d, d ? 0 : (uint64_t)it->file_size(ec)});
    }
    std::sort(out.begin(), out.end(), [](const hal::FileEntry& a, const hal::FileEntry& b) {
        return a.dir != b.dir ? a.dir : a.name < b.name;
    });
    return out;
}

} // namespace

std::vector<hal::FileEntry> hal::sd_list(const char* dir) {
    if (!sd_present()) return {};
    return list_folder(fs::path(sd_root) / dir);
}

std::vector<hal::FileEntry> hal::data_list(const char* dir) { return list_folder(fs::path(data_root) / dir); }

bool hal::data_read(const char* path, std::string& out) {
    std::ifstream f(fs::path(data_root) / path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool hal::data_write(const char* path, const std::string& data) {
    std::error_code ec;
    fs::path full = fs::path(data_root) / path;
    fs::create_directories(full.parent_path(), ec);
    std::ofstream f(full, std::ios::binary);
    f << data;
    return (bool)f;
}

bool hal::data_remove(const char* path) {
    std::error_code ec;
    return fs::remove(fs::path(data_root) / path, ec);
}

// ---------- Web server: one request at a time is plenty for testing ----------

namespace {

constexpr int WEB_PORT = 8080;

std::string header(const std::string& head, const std::string& name) {
    std::string lower = head;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    size_t at = lower.find("\r\n" + name + ":");
    if (at == std::string::npos) return "";
    at += name.size() + 3;
    size_t end = head.find("\r\n", at);
    std::string v = head.substr(at, end - at);
    v.erase(0, v.find_first_not_of(' '));
    return v;
}

void serve(int client, const std::function<hal::WebResponse(const hal::WebRequest&)>& handler) {
    std::string in;
    char buf[8192];
    size_t head_end;
    while ((head_end = in.find("\r\n\r\n")) == std::string::npos) {
        ssize_t n = recv(client, buf, sizeof(buf), 0);
        if (n <= 0 || in.size() > 16384) return;
        in.append(buf, n);
    }
    std::string head = in.substr(0, head_end);
    size_t want = std::strtoul(header(head, "content-length").c_str(), nullptr, 10);
    if (want > hal::WEB_MAX_BODY) return;
    std::string body = in.substr(head_end + 4);
    while (body.size() < want) {
        ssize_t n = recv(client, buf, sizeof(buf), 0);
        if (n <= 0) return;
        body.append(buf, n);
    }

    hal::WebRequest req;
    std::istringstream first(head.substr(0, head.find("\r\n")));
    std::string target;
    first >> req.method >> target;
    size_t q = target.find('?');
    req.path = target.substr(0, q);
    if (q != std::string::npos) req.query = target.substr(q + 1);
    req.auth = header(head, "authorization");
    req.host = header(head, "host");
    req.origin = header(head, "origin");
    req.csrf = header(head, "x-tonyos");
    req.body = std::move(body);

    // Answer on the UI thread, like the board
    std::promise<hal::WebResponse> answer;
    {
        std::lock_guard<std::mutex> lock(http_mutex);
        http_done.push_back([&] { answer.set_value(handler(req)); });
    }
    hal::WebResponse res = answer.get_future().get();

    const char* reason = res.status == 200 ? "OK" : res.status == 401 ? "Unauthorized" : res.status == 403 ? "Forbidden" : res.status == 429 ? "Too Many Requests" : res.status == 404 ? "Not Found" : "Error";
    std::string out = "HTTP/1.1 " + std::to_string(res.status) + " " + reason + "\r\nContent-Type: " + res.type +
                      "\r\nContent-Length: " + std::to_string(res.body.size()) + "\r\nConnection: close\r\n";
    if (res.status == 401) out += "WWW-Authenticate: Basic realm=\"" OS_NAME "\"\r\n";
    out += "\r\n" + res.body;
    for (size_t at = 0; at < out.size();) {
        ssize_t n = send(client, out.data() + at, out.size() - at, 0);
        if (n <= 0) break;
        at += n;
    }
}

} // namespace

int hal::web_start(std::function<WebResponse(const WebRequest&)> handler) {
    static bool started = false;
    if (started) return WEB_PORT;
    started = true;
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(WEB_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (sockaddr*)&addr, sizeof(addr)) != 0 || listen(sock, 8) != 0) {
        close(sock);
        return 0;
    }
    std::thread([sock, handler = std::move(handler)] {
        while (true) {
            int client = accept(sock, nullptr, nullptr);
            if (client < 0) continue;
            int on = 1;
            setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
            serve(client, handler);
            close(client);
        }
    }).detach();
    return WEB_PORT;
}

void hal::web_push(const std::string&) {}  // no WebSocket here: the panel polls

void hal::http_get(const std::string& url, std::function<void(int, std::string)> done, const Headers& headers) {
    http_request("GET", url, "", std::move(done), headers);
}

namespace {

// curl in a shell: the response body goes to a temporary file, the status
// code to stdout. Returns the status (0 = no connection). Callers percent-encode
// anything typed by the user, so the URL never contains a quote.
int curl(const std::string& method, const std::string& url, const std::string& body, const std::string& extra,
         std::string& out, size_t max) {
    std::string body_file;
    if (method != "GET") {
        std::string tmpl = (fs::temp_directory_path() / "tonyos-body-XXXXXX").string();
        int fd = mkstemp(tmpl.data());
        if (fd >= 0) {
            write(fd, body.data(), body.size());
            close(fd);
            body_file = tmpl;
        }
    }
    std::string out_tmpl = (fs::temp_directory_path() / "tonyos-resp-XXXXXX").string();
    int out_fd = mkstemp(out_tmpl.data());
    if (out_fd < 0) return 0;
    close(out_fd);
    std::string cmd = "curl -sL --max-time 60 -X " + method + " -H 'User-Agent: " OS_NAME "'" + extra +
                      (body_file.empty() ? "" : " --data-binary @'" + body_file + "'") + " -o '" + out_tmpl +
                      "' -w '%{http_code}' '" + url + "'";
    std::string code;
    if (FILE* f = popen(cmd.c_str(), "r")) {
        char buf[64];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) code.append(buf, n);
        pclose(f);
    }
    if (!body_file.empty()) unlink(body_file.c_str());
    std::ifstream in(out_tmpl, std::ios::binary);
    out.clear();
    char buf[16384];
    while (out.size() < max) {
        in.read(buf, sizeof(buf));
        if (in.gcount() <= 0) break;
        out.append(buf, std::min<size_t>((size_t)in.gcount(), max - out.size()));
    }
    unlink(out_tmpl.c_str());
    return std::atoi(code.c_str());
}

bool unsafe_for_shell(const std::string& method, const std::string& url, const hal::Headers& headers,
                      std::string& extra) {
    bool quote = url.find('\'') != std::string::npos || method.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos;
    for (const auto& [k, v] : headers) {
        quote |= k.find('\'') != std::string::npos || v.find('\'') != std::string::npos;
        extra += " -H '" + k + ": " + v + "'";
    }
    return quote;
}

} // namespace

void hal::http_request(const std::string& method, const std::string& url, const std::string& body,
                       std::function<void(int, std::string)> done, const Headers& headers) {
    std::string extra;
    if (unsafe_for_shell(method, url, headers, extra)) {  // would break out of the shell quotes
        std::lock_guard<std::mutex> lock(http_mutex);
        http_done.push_back([done] { done(0, ""); });
        return;
    }
    std::thread([method, url, body, extra, done = std::move(done)] {
        std::string out;
        int status = curl(method, url, body, extra, out, HTTP_MAX_BODY);
        std::lock_guard<std::mutex> lock(http_mutex);
        http_done.push_back([done, status, out] { done(status, out); });
    }).detach();
}

void hal::wifi_scan(std::function<void(std::vector<WifiNetwork>)> done) {
    later(1200, [done] {
        done({{"TonyNet", -48, true}, {"Home 5G", -61, true}, {"Cafe Guest", -72, false},
              {"DIRECT-HP-Printer", -80, true}, {"Neighbor_2.4", -88, true}});
    });
}

void hal::wifi_connect(const std::string& ssid, const std::string& password, std::function<void(bool)> done) {
    wifi_now.connected = false;
    later(1500, [ssid, password, done] {
        bool known = std::find(wifi_known.begin(), wifi_known.end(), ssid) != wifi_known.end();
        bool ok = ssid == "Cafe Guest" || password.size() >= 8 || (known && password.empty());
        if (ok) {
            wifi_now = {true, ssid, ssid == "TonyNet" ? -48 : -61, "192.168.1.42", wifi_now.mac};
            if (!known) wifi_known.push_back(ssid);
        }
        done(ok);
    });
}

void hal::wifi_disconnect() { wifi_now = {false, "", 0, "", wifi_now.mac}; }
void hal::wifi_radio(bool on) {
    if (!on) wifi_now = {false, "", 0, "", wifi_now.mac};
}

hal::WifiStatus hal::wifi_status() { return wifi_now; }

void hal::bt_start(const char*, std::function<std::string(const std::string&)>, std::function<void(uint32_t)>) {}
void hal::bt_stop() {}
void hal::bt_on_data(std::function<void(const std::string&)>) {}
bool hal::bt_connected() { return false; }
void hal::bt_notify(const std::string&) {}
void hal::bt_send(std::string, std::function<void(int)>, std::function<void(bool)> done) { done(false); }

std::vector<hal::BtDevice> hal::bt_paired() { return bt_devices; }

void hal::bt_forget(const std::string& address) {
    for (auto it = bt_devices.begin(); it != bt_devices.end(); ++it) {
        if (it->address == address) {
            bt_devices.erase(it);
            return;
        }
    }
}

bool hal::screen_copy(void* dst) {
    if (lv_display_get_rotation(lv_display_get_default()) != LV_DISPLAY_ROTATION_0) return false;
    memcpy(dst, shot_frame.data(), SCREEN_W * SCREEN_H * 2);
    return true;
}

// The simulator's slides go through LVGL
bool hal::compose_supported() { return false; }
bool hal::compose(const Span*, int, const Overlay*, int, const SpriteAt*, int, int, int) { return false; }
hal::Sprite* hal::sprite_make(const uint8_t*, int, int) { return nullptr; }
void hal::sprite_free(Sprite*) {}
bool hal::scroll_shift(int, int, int) { return false; }

void hal::set_rotation(int degrees) {
    lv_display_rotation_t r = degrees == 90    ? LV_DISPLAY_ROTATION_90
                              : degrees == 180 ? LV_DISPLAY_ROTATION_180
                              : degrees == 270 ? LV_DISPLAY_ROTATION_270
                                               : LV_DISPLAY_ROTATION_0;
    lv_display_set_rotation(lv_display_get_default(), r);
}

const uint16_t* sim::frame() { return shot_frame.data(); }

// Fake install: progress over ~3 s, nothing is written
void hal::ota_install(std::string image, std::function<void(int)> progress,
                      std::function<void(bool, std::string)> done) {
    struct Job { std::function<void(int)> progress; std::function<void(bool, std::string)> done; int pct; };
    auto* job = new Job{std::move(progress), std::move(done), 0};
    (void)image;
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) {
        auto* job = (Job*)lv_timer_get_user_data(t);
        job->pct += 4;
        job->progress(job->pct > 100 ? 100 : job->pct);
        if (job->pct >= 100) {
            lv_timer_delete(t);
            job->done(true, "");
            delete job;
        }
    }, 120, job);
    (void)t;
}

// Streamed install, simulated: reads the whole file (memory is no issue on a
// computer), checks it like the board does, then the same fake progress
void hal::ota_install_stream(const std::string& source, const Headers& headers, const std::string& sha256,
                             std::function<void(int)> progress,
                             std::function<void(bool, std::string, std::string)> done) {
    std::thread([source, headers, sha256, progress = std::move(progress), done = std::move(done)] {
        std::string file, err, version;
        if (source.compare(0, 3, "sd:") == 0) {
            if (!hal::sd_read(source.c_str() + 3, file)) err = "Couldn't read the file from the SD card.";
        } else {
            std::string extra;
            int status = unsafe_for_shell("GET", source, headers, extra) ? 0 : curl("GET", source, "", extra, file, SIZE_MAX);
            if (status == 0) err = "The download stopped. Check the Wi-Fi connection and try again.";
            else if (status != 200) err = "The server answered with error " + std::to_string(status) + ".";
        }
        if (err.empty() && !sha256.empty()) {
            unsigned char d[CC_SHA256_DIGEST_LENGTH];
            CC_SHA256(file.data(), (CC_LONG)file.size(), d);
            char hex[65];
            for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", d[i]);
            if (strcasecmp(hex, sha256.c_str()) != 0)
                err = "The downloaded file doesn't match the published one (SHA-256). Nothing was changed.";
        }
        std::string image;
        if (err.empty()) {
            if (gz::is_gzip(file)) {
                if (!hal::gunzip(file, image)) err = "The compressed file is damaged.";
            } else {
                image = std::move(file);
            }
        }
        if (err.empty()) {
            if (image.size() < 1024 || (uint8_t)image[0] != 0xE9) err = "This isn't a firmware file.";
            else if (std::string(image.c_str() + 80, strnlen(image.c_str() + 80, 32)) != "tonyos")
                err = "This firmware isn't " OS_NAME ".";
            else version = std::string(image.c_str() + 48, strnlen(image.c_str() + 48, 32));
            if (!version.empty() && version[0] == 'v') version.erase(0, 1);
        }
        std::lock_guard<std::mutex> lock(http_mutex);
        http_done.push_back([progress, done, err, version] {
            if (!err.empty()) return done(false, err, "");
            hal::ota_install("", progress, [done, version](bool ok, std::string e) { done(ok, e, version); });
        });
    }).detach();
}

bool hal::ota_unconfirmed() { return false; }
void hal::ota_confirm() {}

namespace {
std::function<void()> restart_fn;
}

void sim::on_restart(std::function<void()> fn) { restart_fn = std::move(fn); }

void hal::on_serial_line(std::function<void(std::string)>) {}

void hal::restart() {  // the simulator "reboots" in place
    if (restart_fn) restart_fn();
}

void hal::power_off(bool) { std::exit(0); }  // the window closes

void hal::background(std::function<void()> work, std::function<void()> done) {
    std::thread([work = std::move(work), done = std::move(done)] {
        work();
        std::lock_guard<std::mutex> lock(http_mutex);  // handed to the UI thread like web replies
        http_done.push_back(done);
    }).detach();
}

bool hal::gunzip(const std::string& in, std::string& out) {
    size_t at, len;
    uint32_t size;
    if (!gz::parse(in, at, len, size)) return false;
    out.assign(size, '\0');
    z_stream z = {};
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return false;  // raw deflate, header parsed above
    z.next_in = (Bytef*)in.data() + at;
    z.avail_in = (uInt)len;
    z.next_out = (Bytef*)out.data();
    z.avail_out = size;
    int rc = inflate(&z, Z_FINISH);
    inflateEnd(&z);
    return rc == Z_STREAM_END && z.total_out == size;
}

