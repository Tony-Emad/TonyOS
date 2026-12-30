#include "shell/web.h"
#include "shell/apps.h"
#include "config.h"
#include "core/events.h"
#include "core/json.h"
#include "core/logs.h"
#include "core/media.h"
#include "core/network.h"
#include "core/notify.h"
#include "shell/os.h"
#include "shell/remote.h"
#include "core/settings.h"
#include "core/update.h"
#include "shell/web_page.h"
#include "fonts/fonts.h"
#include "hal/hal.h"
#include "lvgl.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>

namespace {

int port = 0;

using Req = hal::WebRequest;
using Res = hal::WebResponse;

Res json_res(const std::string& body, int status = 200) { return {status, "application/json", body}; }
Res ok(const std::string& extra = "") { return json_res("{\"ok\":true" + (extra.empty() ? "" : "," + extra) + "}"); }
Res fail(const std::string& error, int status = 400) {
    return json_res("{\"ok\":false,\"error\":" + json::quote(error) + "}", status);
}

int hex_digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// "%41" -> "A". A broken escape ("%zz", "%4") stays as typed; "%00" is dropped
// (a NUL would cut a file path short).
std::string url_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        int hi, lo;
        if (s[i] == '+') out += ' ';
        else if (s[i] == '%' && i + 2 < s.size() && (hi = hex_digit(s[i + 1])) >= 0 && (lo = hex_digit(s[i + 2])) >= 0) {
            if (hi || lo) out += (char)(hi << 4 | lo);
            i += 2;
        } else out += s[i];
    }
    return out;
}

std::map<std::string, std::string> query(const std::string& q) {
    std::map<std::string, std::string> out;
    size_t at = 0;
    while (at < q.size()) {
        size_t end = q.find('&', at);
        if (end == std::string::npos) end = q.size();
        std::string part = q.substr(at, end - at);
        size_t eq = part.find('=');
        if (eq != std::string::npos) out[url_decode(part.substr(0, eq))] = url_decode(part.substr(eq + 1));
        at = end + 1;
    }
    return out;
}

std::string base64_decode(const std::string& in) {
    std::string out;
    int val = 0, bits = -8;
    for (unsigned char c : in) {
        int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
              : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (d < 0) break;
        val = (val << 6) | d;
        bits += 6;
        if (bits >= 0) {
            out += (char)((val >> bits) & 0xFF);
            bits -= 8;
        }
    }
    return out;
}

// Compares without stopping at the first difference (no timing hints)
bool same(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); i++) diff |= a[i] ^ b[i];
    return diff == 0;
}

// The API token, only in the Authorization header: in the URL (?token=) it
// ended up in browser history and proxy logs
bool token_ok(const Req& r) {
    return r.auth.compare(0, 7, "Bearer ") == 0 && same(r.auth.substr(7), web::token());
}

// The panel password. With none set, the panel is locked: anyone on the
// Wi-Fi could otherwise flash firmware or read the files.
bool password_ok(const Req& r) {
    std::string pw = settings::get(settings::key::web_pass, "");
    if (pw.empty()) return false;
    if (r.auth.compare(0, 6, "Basic ") != 0) return false;
    std::string userpass = base64_decode(r.auth.substr(6));
    size_t colon = userpass.find(':');
    return colon != std::string::npos && same(userpass.substr(colon + 1), pw);  // any user name
}

// ---------- Request checks ----------

std::string host_part(std::string h) {  // "Tonyos.local:80" -> "tonyos.local"
    if (h.compare(0, 7, "http://") == 0) h.erase(0, 7);
    else if (h.compare(0, 8, "https://") == 0) h.erase(0, 8);
    h = h.substr(0, h.find_first_of(":/"));
    for (char& c : h) c = (char)tolower((unsigned char)c);
    return h;
}

bool ip_literal(const std::string& h) {
    return !h.empty() && h.find_first_not_of("0123456789.") == std::string::npos;
}

// DNS rebinding: a web page on evil.com re-points its own name at the panel's
// address, so the browser treats the panel as evil.com. Its requests then say
// "Host: evil.com". Only our own names and plain IP addresses are answered.
bool host_ok(const Req& r) {
    if (r.host.empty()) return true;  // HTTP/1.0 tools; browsers always send it
    std::string h = host_part(r.host);
    return h == HOSTNAME ".local" || h == "localhost" || ip_literal(h);
}

// Cross-site requests (CSRF): browsers resend a remembered Basic password even
// when another site makes the request. They always say which site in Origin,
// and other sites can't add the X-TonyOS header without the panel's OK (CORS,
// which this server never gives).
bool same_origin(const Req& r) { return r.origin.empty() || host_part(r.origin) == host_part(r.host); }

// Wrong passwords: after 5 in a row, every password is refused for 30 s (the
// right one too, so guessing gets nowhere). The API token still works.
constexpr int MAX_FAILS = 5;
constexpr uint32_t LOCKOUT_MS = 30000;
int fails = 0;
uint32_t locked_at = 0;

bool locked_out() {
    if (fails < MAX_FAILS) return false;
    if (lv_tick_elaps(locked_at) < LOCKOUT_MS) return true;
    fails = 0;
    return false;
}

void note_failure() {
    if (++fails == MAX_FAILS) {
        locked_at = lv_tick_get();
        logs::add("web", "%d wrong panel passwords: locked for %u s", MAX_FAILS, (unsigned)(LOCKOUT_MS / 1000));
    }
}

// ---------- Files: root=sd|flash, path relative to it ----------

bool safe_path(const std::string& p) { return p.find("..") == std::string::npos && (p.empty() || p[0] != '/'); }

const char* type_of(const std::string& name) {
    auto ends = [&](const char* ext) {
        size_t n = strlen(ext);
        return name.size() >= n && name.compare(name.size() - n, n, ext) == 0;
    };
    if (ends(".txt") || ends(".log") || ends(".csv") || ends(".md")) return "text/plain; charset=utf-8";
    if (ends(".json")) return "application/json";
    if (ends(".html")) return "text/plain; charset=utf-8";  // shown, never run on the panel's origin
    return "application/octet-stream";
}

Res files_list(bool sd, const std::string& path) {
    auto list = sd ? hal::sd_list(path.c_str()) : hal::data_list(path.c_str());
    std::string out = "[";
    for (const auto& f : list) {
        if (out.size() > 1) out += ",";
        out += "{\"name\":" + json::quote(f.name) + ",\"dir\":" + (f.dir ? "true" : "false") +
               ",\"size\":" + std::to_string(f.size) + "}";
    }
    return ok("\"files\":" + out + "]");
}

Res route_files(const Req& r, const std::map<std::string, std::string>& q) {
    bool sd = q.count("root") && q.at("root") == "sd";
    std::string path = q.count("path") ? q.at("path") : "";
    if (!safe_path(path)) return fail("bad path");
    if (sd && !hal::sd_present()) return fail("no SD card");
    if (r.path == "/api/files") return files_list(sd, path);
    if (path.empty()) return fail("path needed");
    if (r.path == "/api/file" && r.method == "GET") {
        std::string data;
        bool got = sd ? hal::sd_read(path.c_str(), data) : hal::data_read(path.c_str(), data);
        if (!got) return fail("not found", 404);
        return {200, type_of(path), data};
    }
    if (r.path == "/api/file" && r.method == "POST") {
        if (!sd) {  // keep room in flash for settings, logs and the wallpaper
            constexpr uint64_t KEEP_FREE = 256 * 1024;
            hal::StorageInfo fl = hal::flash_info();
            if (fl.present && fl.used + r.body.size() + KEEP_FREE > fl.total) return fail("not enough space in flash", 413);
        }
        bool done = sd ? hal::sd_write(path.c_str(), r.body) : hal::data_write(path.c_str(), r.body);
        return done ? ok() : fail("couldn't write the file", 500);
    }
    if (r.path == "/api/file/delete") {
        bool done = sd ? hal::sd_remove(path.c_str()) : hal::data_remove(path.c_str());
        return done ? ok() : fail("couldn't delete (folders must be empty)", 500);
    }
    return fail("not found", 404);
}

// ---------- API ----------

Res route_api(const Req& r) {
    auto q = query(r.query);
    const std::string& p = r.path;
    bool post = r.method == "POST";

    if (p == "/api/status") return json_res(remote::status_json());
    if (p == "/api/settings" && !post) return json_res(remote::settings_json());
    if (p == "/api/settings" && post) {
        std::map<std::string, std::string> m;
        if (!json::parse(r.body, m)) return fail("not a JSON object");
        std::string bad;
        for (const auto& [k, v] : m) {
            int value = v == "true" ? 1 : v == "false" ? 0 : std::atoi(v.c_str());
            if (!remote::apply_setting(k, value)) bad += (bad.empty() ? "" : ", ") + k;
        }
        return bad.empty() ? ok() : fail("not changed: " + bad);
    }
    if (p == "/api/notify" && post) {
        std::map<std::string, std::string> m;
        if (!json::parse(r.body, m)) return fail("not a JSON object");
        m["cmd"] = "notify";
        return json_res(remote::run(m));
    }
    if (p == "/api/notifications") {
        std::string out = "[";
        for (const auto& n : notify::items()) {
            if (out.size() > 1) out += ",";
            out += "{\"id\":" + std::to_string(n.id) + ",\"app\":" + json::quote(n.app) + ",\"title\":" +
                   json::quote(n.title) + ",\"body\":" + json::quote(n.body) + ",\"time\":" + std::to_string(n.time) + "}";
        }
        return json_res(out + "]");
    }
    if (p == "/api/notifications/clear" && post) {
        notify::clear();
        return ok();
    }
    if (p == "/api/notifications/dismiss" && post) {
        notify::dismiss((uint32_t)std::strtoul(q["id"].c_str(), nullptr, 10));
        return ok();
    }
    if (p == "/api/command" && post) return json_res(remote::run_json(r.body));
    if (p == "/api/logs") {
        std::string out = "[";
        for (const auto& l : logs::lines()) out += (out.size() > 1 ? "," : "") + json::quote(l);
        return json_res(out + "]");
    }
    if (p == "/api/restart" && post) {
        logs::add("web", "restart from the web panel");
        lv_timer_t* t = lv_timer_create([](lv_timer_t*) { hal::restart(); }, 800, nullptr);  // after the reply
        lv_timer_set_repeat_count(t, 1);
        return ok();
    }
    // Streamed firmware upload (the ESP32 server writes it to flash as it
    // arrives): before it starts, and the result after
    if (p == "/api/update/begin" && post) {
        logs::add("web", "firmware upload started");
        update::show_flashing(false);
        return ok();
    }
    if (p == "/api/update/done" && post) {
        std::map<std::string, std::string> m;
        json::parse(r.body, m);
        if (m["ok"] != "true") {
            update::upload_failed(m["error"].empty() ? "the upload failed" : m["error"]);
            return fail(m["error"].empty() ? "the upload failed" : m["error"]);
        }
        update::upload_installed(m["version"]);
        return ok("\"version\":" + json::quote(m["version"]));
    }
#ifdef TONYOS_SIM
    // Simulator only: the whole upload in memory. The ESP32 server streams
    // /api/update into flash itself (a .gz unpacked on the fly) and only calls
    // /api/update/begin and /done above; holding the image here (plus its
    // unpacked copy for a .gz) ran the board out of PSRAM.
    if (p == "/api/update" && post) {
        // Take the uploaded body instead of copying it (the server drops the request after this handler)
        std::string body = std::move(const_cast<std::string&>(r.body));
        std::string image, version, error;
        bool packed = body.size() > 2 && (uint8_t)body[0] == 0x1F && (uint8_t)body[1] == 0x8B;
        if (packed && !hal::gunzip(body, image)) return fail("the compressed file is damaged");
        if (packed) std::string().swap(body);
        else image = std::move(body);
        if (!update::inspect(image, version, error)) return fail(error);
        logs::add("web", "firmware upload: %s", version.c_str());
        update::install(std::move(image), version);
        return ok("\"version\":" + json::quote(version));
    }
#endif
    if (p == "/api/ota" && !post) {
        return ok("\"version\":" + json::quote(OS_VERSION) + ",\"has_token\":" +
                  (update::has_github_token() ? "true" : "false") + ",\"url\":" +
                  json::quote(settings::get(settings::key::ota_url, "")) + ",\"manifest\":" + json::quote(update::manifest_url()));
    }
    if (p == "/api/ota" && post) {
        // {"token":"github_pat_..."} and / or {"url":"https://.../ota.json"}; "" clears either
        std::map<std::string, std::string> m;
        if (!json::parse(r.body, m)) return fail("not a JSON object");
        if (m.count("token")) update::set_github_token(m["token"]);
        if (m.count("url")) {
            if (!m["url"].empty() && !network::url_allowed(m["url"]))
                return fail("the URL must start with https:// (http:// only for addresses on this network)");
            update::set_manifest_url(m["url"]);
        }
        return ok();
    }
    if (p == "/api/ota/install" && post) {
        // Checks now; the answer comes on the device (and in the notification list)
        update::check([](update::Status st, const update::Release& rel) {
            if (st == update::Status::Available) return update::install_release(rel);
            const char* text = st == update::Status::UpToDate     ? "Already up to date."
                               : st == update::Status::NeedsToken ? "GitHub refused: check the token."
                               : st == update::Status::NoReleases ? "No update published yet."
                               : st == update::Status::Offline    ? "No internet connection."
                                                                  : "The update server gave an unexpected answer.";
            notify::post("System", ICON_SYSTEM_UPDATE, 0x3E9B5F, "Update check", text);
        });
        return ok();
    }
    if (p == "/api/wallpaper" && post) {
        if (!media::set_wallpaper(r.body)) return fail("expected a 480x480 RGB565 image (460800 bytes)");
        os::apply_theme();
        return ok();
    }
    if (p == "/api/wallpaper/remove" && post) {
        media::remove_wallpaper();
        os::apply_theme();
        return ok();
    }
    if (p == "/api/photos" && !post) {
        std::string out = "[";
        for (const auto& n : media::photos()) out += (out.size() > 1 ? "," : "") + json::quote(n);
        return ok("\"sd\":" + std::string(hal::sd_present() ? "true" : "false") + ",\"photos\":" + out + "]");
    }
    if (p == "/api/photos" && post) {
        if (!hal::sd_present()) return fail("insert an SD card first");
        std::string name;
        if (!media::add_photo(r.body, name)) return fail("expected a 480x480 RGB565 image (460800 bytes)");
        return ok("\"name\":" + json::quote(name));
    }
    if (p == "/api/photos/remove" && post) return media::remove_photo(q["name"]) ? ok() : fail("not found", 404);
    if (p == "/api/apps" && !post) {
        std::string out = "[";
        for (const auto& a : all_apps()) {
            if (out.size() > 1) out += ",";
            out += "{\"name\":" + json::quote(a.name) + ",\"installed\":" + (apps::installed(a) ? "true" : "false") +
                   ",\"running\":" + (apps::running(a) ? "true" : "false") + ",\"home\":" +
                   (apps::on_home(a) ? "true" : "false") + ",\"system\":" + (a.system ? "true" : "false") + "}";
        }
        return json_res(out + "]");
    }
    if (p == "/api/apps" && post) {
        const AppInfo* a = apps::find(q["name"]);
        if (!a) return fail("no such app", 404);
        std::string act = q["action"];
        if (act == "stop") apps::force_stop(*a);
        else if (act == "uninstall" && !a->system) apps::set_installed(*a, false);
        else if (act == "install") apps::set_installed(*a, true);
        else if (act == "home" || act == "unhome") apps::set_on_home(*a, act == "home");
        else return fail("unknown action");
        os::refresh();
        return ok();
    }
    if (p == "/api/files" || p == "/api/file" || p == "/api/file/delete") return route_files(r, q);
    return fail("not found", 404);
}

Res handle(const Req& r) {
    if (!settings::get_int(settings::key::web, 1)) return fail("the web panel is turned off on the device", 403);
    if (!host_ok(r)) return fail("unknown host name", 403);
    if (!same_origin(r)) return fail("request from another site", 403);
    bool api = r.path.compare(0, 5, "/api/") == 0;
    bool page = r.path == "/" || r.path == "/index.html";

    if (api && token_ok(r)) return route_api(r);  // scripts: the token is unguessable, no lockout
    // Scripts (iOS Shortcut...) with a wrong token: say so in Settings > Logs
    if (api && r.auth.compare(0, 7, "Bearer ") == 0) logs::add("web", "%s refused: wrong API token", r.path.c_str());
    if (!web::has_password()) {
        // 403, not 401: no browser password box that nothing could answer
        if (page) return {200, "text/html; charset=utf-8", WEB_PAGE};  // it shows how to set one
        return fail("set a web panel password on the device first: Settings > Network > Web panel", 403);
    }
    if (locked_out()) return fail("too many wrong passwords: try again in 30 seconds", 429);
    if (!password_ok(r)) {
        if (r.auth.compare(0, 6, "Basic ") == 0) note_failure();
        return fail("password needed", 401);
    }
    fails = 0;
    if (page) return {200, "text/html; charset=utf-8", WEB_PAGE};
    if (!api) return fail("not found", 404);
    // Changes from a browser must come from the panel's own page
    if (r.method != "GET" && r.csrf != "1") return fail("missing X-TonyOS header", 403);
    return route_api(r);
}

void push(const char* event) { hal::web_push(std::string("{\"event\":\"") + event + "\"}"); }

} // namespace

void web::start() {
    if (port) return;
    port = hal::web_start(handle);
    if (port) logs::add("web", "panel on port %d", port);
    events::subscribe(events::Event::Notifications, [] { push("notifications"); });
    events::subscribe(events::Event::StatusIcons, [] { push("status"); });
}

bool web::running() { return port && settings::get_int(settings::key::web, 1); }

std::string web::url() {
    hal::WifiStatus w = hal::wifi_status();
    std::string host = w.connected ? w.ip : "";
#ifdef TONYOS_SIM
    host = "localhost";  // the simulator's server is on this computer
#endif
    if (host.empty() || !port) return "";
    return "http://" + host + (port == 80 ? "" : ":" + std::to_string(port));
}

// Made on first use, not at boot: the ESP32's random numbers are only truly
// random once the radio runs, which it does by the time anyone asks
std::string web::token() {
    std::string t = settings::get(settings::key::api_token, "");
    if (t.empty()) {
        new_token();
        t = settings::get(settings::key::api_token, "");
    }
    return t;
}

void web::new_token() {
    char buf[33];
    for (int i = 0; i < 4; i++) snprintf(buf + i * 8, 9, "%08x", (unsigned)hal::random32());
    settings::set(settings::key::api_token, buf);
}

bool web::has_password() { return !settings::get(settings::key::web_pass, "").empty(); }

void web::set_password(const std::string& pw) { settings::set(settings::key::web_pass, pw); }
