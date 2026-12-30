#include "shell/remote.h"
#include "shell/apps.h"
#include "config.h"
#include "core/events.h"
#include "core/json.h"
#include "core/media.h"
#include "core/network.h"
#include "core/notify.h"
#include "core/powersave.h"
#include "shell/os.h"
#include "shell/perf.h"
#include "core/settings.h"
#include "ui/theme.h"
#include "core/update.h"
#include "fonts/fonts.h"
#include "hal/hal.h"

#include <cstdlib>
#include <ctime>

namespace {

struct Setting {
    const char* key;
    int min, max, def;
    enum Apply { None, Brightness, Theme, Status, Rotation, Network } apply;
};

// Defaults match the settings:: getters
const Setting SETTINGS[] = {
    {settings::key::brightness, 5, 100, 100, Setting::Brightness},
    {settings::key::theme, 0, 2, 1, Setting::Theme},
    {settings::key::accent, 0, 5, 0, Setting::Theme},
    {settings::key::wallpaper, 0, 100, 0, Setting::Theme},
    {settings::key::font_size, 0, 2, 1, Setting::Theme},
    {settings::key::h24, 0, 1, 1, Setting::Theme},
    {settings::key::timeout, 0, 3600, 60, Setting::None},
    {settings::key::rotation, 0, 270, 0, Setting::Rotation},
    {settings::key::dnd, 0, 1, 0, Setting::Status},
    {settings::key::auto_update, 0, 1, 1, Setting::None},
    {settings::key::wifi, 0, 1, 1, Setting::Network},
    {settings::key::bt, 0, 1, 1, Setting::Status},
};

const Setting* find_setting(const std::string& key) {
    for (const auto& s : SETTINGS)
        if (key == s.key) return &s;
    return nullptr;
}

std::string get(const std::map<std::string, std::string>& m, const char* key) {
    auto it = m.find(key);
    return it == m.end() ? "" : it->second;
}

bool truthy(const std::string& v) { return v == "true" || v == "1" || v == "on"; }

std::string ok(const std::string& extra = "") { return "{\"ok\":true" + (extra.empty() ? "" : "," + extra) + "}"; }
std::string fail(const std::string& error) { return "{\"ok\":false,\"error\":" + json::quote(error) + "}"; }

} // namespace

const char* remote::icon_named(const std::string& n) {
    struct Named { const char* name; const char* icon; };
    static const Named icons[] = {
        {"mail", ICON_MAIL}, {"chat", ICON_CHAT}, {"alarm", ICON_ALARM}, {"warning", ICON_WARNING},
        {"info", ICON_INFO}, {"home", ICON_HOME}, {"event", ICON_EVENT}, {"calendar", ICON_CALENDAR_MONTH},
        {"delivery", ICON_LOCAL_SHIPPING}, {"music", ICON_MUSIC_NOTE}, {"phone", ICON_SMARTPHONE},
        {"weather", ICON_PARTLY_CLOUDY_DAY}, {"light", ICON_LIGHTBULB}, {"thermostat", ICON_THERMOSTAT},
        {"water", ICON_WATER_DROP}, {"cloud", ICON_CLOUD}, {"update", ICON_SYSTEM_UPDATE},
        {"campaign", ICON_CAMPAIGN}, {"check", ICON_CHECK_CIRCLE}, {"timer", ICON_TIMER},
        {"code", ICON_CODE}, {"lock", ICON_LOCK}, {"flag", ICON_FLAG}, {"web", ICON_LANGUAGE},
    };
    for (const auto& i : icons)
        if (n == i.name) return i.icon;
    return ICON_NOTIFICATIONS;
}

bool remote::apply_setting(const std::string& key, int value) {
    const Setting* s = find_setting(key);
    if (!s || value < s->min || value > s->max) return false;
    if (s->apply == Setting::Rotation && value % 90) return false;
    if (s->apply == Setting::Theme && key == settings::key::accent && value >= theme::accent_count()) return false;
    if (key == settings::key::wallpaper && value >= theme::wallpaper_count() &&
        !(value == theme::WALLPAPER_PHOTO && media::has_wallpaper()))
        return false;
    // USB and battery have separate remembered brightness levels.
    if (s->apply == Setting::Brightness) powersave::save_brightness(value);
    else settings::set_int(s->key, value);
    switch (s->apply) {
    case Setting::None: break;
    case Setting::Brightness: os::set_brightness(value); break;
    case Setting::Theme: os::apply_theme(); break;
    case Setting::Status: events::emit(events::Event::StatusIcons); break;
    case Setting::Rotation: hal::set_rotation(value); break;
    case Setting::Network:
        network::tick();
        events::emit(events::Event::StatusIcons);
        break;
    }
    return true;
}

std::string remote::settings_json() {
    std::string out = "{";
    for (const auto& s : SETTINGS) {
        if (out.size() > 1) out += ",";
        int value = s.apply == Setting::Brightness ? powersave::saved_brightness() : settings::get_int(s.key, s.def);
        out += json::quote(s.key) + ":" + std::to_string(value);
    }
    return out + "}";
}

std::string remote::status_json() {
    hal::WifiStatus w = hal::wifi_status();
    hal::MemInfo m = hal::mem_info();
    std::string out = "{";
    out += "\"name\":" + json::quote(OS_NAME) + ",\"version\":" + json::quote(OS_VERSION);
    out += ",\"platform\":" + json::quote(hal::platform_name());
    out += ",\"hostname\":" + json::quote(HOSTNAME ".local");
    out += ",\"uptime\":" + std::to_string(lv_tick_get() / 1000);
    out += ",\"time\":" + std::to_string((long)time(nullptr));
    out += ",\"wifi\":{\"connected\":" + std::string(w.connected ? "true" : "false") + ",\"ssid\":" + json::quote(w.ssid) +
           ",\"rssi\":" + std::to_string(w.rssi) + ",\"ip\":" + json::quote(w.ip) + ",\"mac\":" + json::quote(w.mac) + "}";
    out += ",\"memory\":{\"internal_free\":" + std::to_string(m.internal_free) + ",\"internal_total\":" +
           std::to_string(m.internal_total) + ",\"internal_min_free\":" + std::to_string(m.internal_min_free) + ",\"psram_free\":" + std::to_string(m.psram_free) + ",\"psram_total\":" +
           std::to_string(m.psram_total);
    out += ",\"stack_min_free\":{";
    bool first = true;
    for (const auto& s : hal::task_stacks()) {
        out += (first ? "" : ",") + json::quote(s.name) + ":" + std::to_string(s.min_free);
        first = false;
    }
    out += "}}";
    hal::StorageInfo fl = hal::flash_info(), sd = hal::sd_info();
    out += ",\"storage\":{\"flash_used\":" + std::to_string(fl.used) + ",\"flash_total\":" + std::to_string(fl.total) +
           ",\"sd\":" + (sd.present ? "true" : "false") + ",\"sd_used\":" + std::to_string(sd.used) +
           ",\"sd_total\":" + std::to_string(sd.total) + "}";
    out += ",\"notifications\":" + std::to_string(notify::items().size());
    out += ",\"dnd\":" + std::string(settings::dnd() ? "true" : "false");
    out += ",\"settings\":" + settings_json();
    return out + "}";
}

std::string remote::run_json(const std::string& text) {
    std::map<std::string, std::string> cmd;
    if (!json::parse(text, cmd)) return fail("not a JSON object");
    return run(cmd);
}

std::string remote::run(const std::map<std::string, std::string>& c) {
    std::string cmd = get(c, "cmd");
    if (cmd == "notify") {
        std::string title = get(c, "title"), body = get(c, "body"), app = get(c, "app");
        if (title.empty() && body.empty()) return fail("title or body needed");
        if (title.size() > 80) title.resize(80);
        if (body.size() > 400) body.resize(400);
        std::string app_name = app.empty() ? "Remote" : app.substr(0, 24);
        uint32_t color = c.count("color") ? (uint32_t)std::strtoul(get(c, "color").c_str(), nullptr, 16) : 0x3F8EC9;
        notify::post(app_name.c_str(), icon_named(get(c, "icon")), color, title, body);
        return ok();
    }
    if (cmd == "brightness" || cmd == "dnd" || cmd == "theme" || cmd == "accent") {
        std::string v = get(c, "value");
        int value = cmd == "dnd"     ? truthy(v)
                    : cmd == "theme" ? (v == "light" ? 0 : v == "dark" ? 1 : v == "auto" ? 2 : std::atoi(v.c_str()))
                                     : std::atoi(v.c_str());
        const char* key = cmd == "dnd" ? settings::key::dnd : cmd == "theme" ? settings::key::theme
                          : cmd == "accent" ? settings::key::accent : settings::key::brightness;
        return apply_setting(key, value) ? ok() : fail("bad value");
    }
    if (cmd == "set") {
        std::string v = get(c, "value");
        int value = v == "true" ? 1 : v == "false" ? 0 : std::atoi(v.c_str());
        return apply_setting(get(c, "key"), value) ? ok() : fail("unknown setting or bad value");
    }
    if (cmd == "home") {
        os::wake();
        os::show_home();  // asks for the PIN on the screen if one is set
        return ok();
    }
    if (cmd == "back") {
        os::back();
        return ok();
    }
    if (cmd == "lock") {
        os::show_lock();
        return ok();
    }
    if (cmd == "wake") {
        os::wake();
        return ok();
    }
    if (cmd == "open") {
        const AppInfo* a = apps::find(get(c, "app"));
        if (!a || !apps::installed(*a)) return fail("no such app");
        os::wake();
        apps::open(*a);
        return ok();
    }
    if (cmd == "wifi") {
        std::string ssid = get(c, "ssid"), pw = get(c, "password");
        if (ssid.empty()) return fail("ssid needed");
        settings::set_int(settings::key::wifi, 1);
        network::connect(ssid, pw);  // the result shows on the status bar
        return ok("\"connecting\":true");
    }
    if (cmd == "status") return ok("\"status\":" + status_json());
    if (cmd == "perf") {
        if (perf::running()) return fail("already running");
        os::wake();
        perf::run([](const perf::Result& r) {
            std::string text = std::to_string(r.fps) + " FPS at " + std::to_string(r.rotation) + "\xC2\xB0";
            if (r.internal_min) text += ", internal RAM low " + std::to_string(r.internal_min / 1024) + " KB";
            notify::post("System", ICON_SPEED, 0x6B7A90, "Performance test", text);
        });
        return ok("\"seconds\":10");
    }
    if (cmd == "flashing") {
        update::show_flashing(get(c, "via") != "wifi");
        return ok();
    }
    if (cmd == "apps") {
        std::string list = "[";
        for (const auto& a : all_apps()) {
            if (!apps::installed(a)) continue;
            if (list.size() > 1) list += ",";
            list += json::quote(a.name);
        }
        return ok("\"apps\":" + list + "]");
    }
    return fail("unknown command");
}
