#include "core/network.h"
#include "core/events.h"
#include "core/logs.h"
#include "core/settings.h"
#include "fonts/fonts.h"
#include "hal/hal.h"
#include "lvgl.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace {

// Saved networks, most recent first: records split by \x1e, ssid \x1f password
// (control characters, so no SSID or password can contain them in practice)
struct Saved { std::string ssid, password; };

constexpr uint32_t RETRY_MS = 30000;
// A failed attempt often fails within a second (Bluetooth busy at boot, the
// router still waking up): try again soon a few times before the long wait
constexpr uint32_t QUICK_RETRY_MS = 3000;
constexpr int QUICK_RETRIES = 3;
int fails = 0;  // failed attempts in a row

bool busy = false;
uint32_t scan_at = 0;  // auto-connect scan running since (0 = none)
std::string busy_ssid;
uint32_t next_try = 0;  // lv_tick_get() of the next auto-reconnect
bool was_connected = false;
bool is_paused = false;

std::vector<Saved> load() {
    std::vector<Saved> out;
    std::string s = settings::get(settings::key::wifi_saved, "");
    size_t at = 0;
    while (at < s.size()) {
        size_t end = s.find('\x1e', at);
        if (end == std::string::npos) end = s.size();
        std::string rec = s.substr(at, end - at);
        size_t sep = rec.find('\x1f');
        if (sep != std::string::npos) out.push_back({rec.substr(0, sep), rec.substr(sep + 1)});
        at = end + 1;
    }
    return out;
}

void store(const std::vector<Saved>& list) {
    std::string s;
    for (const auto& n : list) s += (s.empty() ? "" : "\x1e") + n.ssid + '\x1f' + n.password;
    settings::set(settings::key::wifi_saved, s);
}

void remember(const std::string& ssid, const std::string& password) {
    auto list = load();
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (it->ssid == ssid) {
            list.erase(it);
            break;
        }
    }
    list.insert(list.begin(), {ssid, password});
    store(list);
}

void changed() { events::emit(events::Event::StatusIcons); }

// Out of reach of every saved network for long (the car, away from home):
// each try costs internal RAM (scan, handshake) next to the Bluetooth retries,
// and together they hit "Memory is low". Tries thin out: 30 s, then 2, then 5 min.
constexpr uint32_t RETRY_SLOW_MS = 2 * 60000, RETRY_SLOWEST_MS = 5 * 60000;
void backoff() {
    ++fails;
    next_try = lv_tick_get() + (fails <= QUICK_RETRIES ? QUICK_RETRY_MS : fails <= 12 ? RETRY_MS
                                : fails <= 24 ? RETRY_SLOW_MS : RETRY_SLOWEST_MS);
}

// Reconnect: scan, then join the strongest saved network in range. It used to
// try only the last network used, so away from it (home -> phone hotspot in
// the car) it never joined any of the others.
void auto_connect() {
    auto saved = load();
    if (saved.empty()) return;
    // A scan takes a few KB of internal RAM for a moment; with Bluetooth links
    // up it sits near the "Memory is low" line (16 KB): try the saved ones in turn instead
    if (hal::mem_info().internal_free < 22 * 1024) {
        const Saved& n = saved[fails % saved.size()];
        return network::connect(n.ssid, n.password);
    }
    busy = true;  // the scan counts as an attempt: tick doesn't start another
    uint32_t mine = scan_at = std::max<uint32_t>(1, lv_tick_get());
    hal::wifi_scan([mine](std::vector<hal::WifiNetwork> found) {
        if (mine != scan_at) return;  // given up on (see tick) or replaced
        scan_at = 0;
        if (!busy || is_paused || !settings::wifi() || hal::wifi_status().connected) {
            busy = false;
            return;
        }
        busy = false;
        auto list = load();
        if (list.empty()) return;
        const Saved* best = nullptr;
        int best_rssi = -1000;
        for (const auto& n : list)
            for (const auto& w : found)
                if (w.ssid == n.ssid && w.rssi > best_rssi) best = &n, best_rssi = w.rssi;
        if (!best) {
            // Nothing saved in sight. Hidden networks never show in a scan, and an
            // empty scan may be a busy radio: try the saved ones in turn.
            if (!found.empty() && fails >= QUICK_RETRIES) return backoff();
            best = &list[fails % list.size()];
        }
        network::connect(best->ssid, best->password);
    });
}

} // namespace

void network::start() {
    hal::WifiStatus st = hal::wifi_status();
    // Connected by the radio's own memory (first boot): save it so reconnects work
    if (st.connected && !is_saved(st.ssid)) remember(st.ssid, "");
    was_connected = st.connected;
    tick();
}

void network::tick() {
    hal::WifiStatus st = hal::wifi_status();
    // A scan that never reported back must not block reconnecting forever
    if (scan_at && lv_tick_elaps(scan_at) > 15000) {
        scan_at = 0;
        busy = false;
    }
    if (is_paused) {
        // radio off: nothing to do until set_paused(false)
    } else if (!settings::wifi()) {
        if (st.connected) {
            logs::add("wifi", "turned off");
            hal::wifi_disconnect();
        }
    } else if (!st.connected && !busy && lv_tick_get() >= next_try) {
        auto_connect();
    }
    bool now = hal::wifi_status().connected;
    if (now != was_connected) changed();
    was_connected = now;
}

void network::set_paused(bool paused) {
    if (paused == is_paused) return;
    is_paused = paused;
    if (paused) {
        logs::add("wifi", "radio off to save battery");
        hal::wifi_radio(false);
        busy = false;
        scan_at = 0;
    } else {
        logs::add("wifi", "radio on");
        hal::wifi_radio(true);
        fails = 0;
        next_try = 0;  // reconnect now
    }
    tick();
    changed();
}

bool network::paused() { return is_paused; }

void network::connect(const std::string& ssid, const std::string& password, std::function<void(bool)> done) {
    is_paused = false;  // a connect turns the radio on (hal::wifi_connect starts it)
    busy = true;
    busy_ssid = ssid;
    logs::add("wifi", "connecting to %s", ssid.c_str());
    changed();
    hal::wifi_connect(ssid, password, [ssid, password, done](bool ok) {
        busy = false;
        logs::add("wifi", ok ? "connected to %s" : "could not connect to %s", ssid.c_str());
        if (ok) {
            remember(ssid, password);
            fails = 0;
        } else {
            backoff();
        }
        was_connected = ok;
        changed();
        if (done) done(ok);
    });
}

void network::forget(const std::string& ssid) {
    auto list = load();
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (it->ssid == ssid) {
            list.erase(it);
            break;
        }
    }
    store(list);
    if (hal::wifi_status().ssid == ssid) hal::wifi_disconnect();
    changed();
}

void network::reconnect(const std::string& ssid) {
    for (const auto& n : load()) {
        if (n.ssid == ssid) return connect(n.ssid, n.password);
    }
}

bool network::is_saved(const std::string& ssid) {
    for (const auto& n : load()) if (n.ssid == ssid) return true;
    return false;
}

std::vector<std::string> network::saved() {
    std::vector<std::string> out;
    for (const auto& n : load()) out.push_back(n.ssid);
    return out;
}

bool network::connecting() { return busy; }
bool network::online() { return !is_paused && settings::wifi() && hal::wifi_status().connected; }
const std::string& network::target() { return busy_ssid; }

const char* network::signal_icon(int rssi) {
    if (rssi >= -55) return ICON_WIFI;
    if (rssi >= -67) return ICON_NETWORK_WIFI_3_BAR;
    if (rssi >= -78) return ICON_NETWORK_WIFI_2_BAR;
    return ICON_NETWORK_WIFI_1_BAR;
}

const char* network::signal_name(int rssi) {
    if (rssi >= -55) return "Excellent";
    if (rssi >= -67) return "Good";
    if (rssi >= -78) return "Fair";
    return "Weak";
}

bool network::url_allowed(const std::string& url) {
    if (url.compare(0, 8, "https://") == 0) return url.size() > 8;
    if (url.compare(0, 7, "http://") != 0) return false;
    std::string host = url.substr(7, url.find_first_of(":/?#", 7) - 7);
    for (char& c : host) c = (char)tolower((unsigned char)c);
    if (host.empty() || host.find('@') != std::string::npos) return false;
    auto ends = [&](const char* tail) {
        size_t n = strlen(tail);
        return host.size() > n && host.compare(host.size() - n, n, tail) == 0;
    };
    if (host == "localhost" || ends(".local")) return true;
    unsigned a, b, c, d;
    char extra;
    if (sscanf(host.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
        return false;
    return a == 10 || a == 127 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b <= 31);
}
