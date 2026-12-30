#include "core/settings.h"
#include "hal/hal.h"

#include <cstdlib>
#include <ctime>

std::string settings::get(const char* key, const std::string& def) { return hal::kv_get(key, def); }

void settings::set(const char* key, const std::string& value) { hal::kv_set(key, value); }

int settings::get_int(const char* key, int def) {
    std::string v = hal::kv_get(key, "");
    return v.empty() ? def : std::atoi(v.c_str());
}

void settings::set_int(const char* key, int value) { hal::kv_set(key, std::to_string(value)); }

int settings::brightness() { return get_int(key::brightness, 100); }
int settings::battery_brightness() { return get_int(key::battery_brightness, 70); }
int settings::theme_mode() { return get_int(key::theme, get_int(key::dark, THEME_DARK)); }

namespace {
int dark_over = -1;
}

bool settings::dark() {
    if (dark_over >= 0) return dark_over == 1;
    int mode = theme_mode();
    if (mode != THEME_AUTO) return mode == THEME_DARK;
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    return t.tm_hour >= NIGHT_START || t.tm_hour < NIGHT_END;
}

int settings::wallpaper() { return get_int(key::wallpaper, 0); }
bool settings::auto_update() { return get_int(key::auto_update, 1) != 0; }
int settings::accent() { return get_int(key::accent, 0); }
int settings::icon_style() { return get_int(key::icon_style, 0); }
bool settings::h24() { return get_int(key::h24, 1) != 0; }
int settings::timeout() { return get_int(key::timeout, 60); }
bool settings::dnd_manual() { return get_int(key::dnd, 0) != 0; }
bool settings::dnd_sched() { return get_int(key::dnd_sched, 0) != 0; }
int settings::dnd_from() { return get_int(key::dnd_from, 22 * 60); }
int settings::dnd_to() { return get_int(key::dnd_to, 7 * 60); }

bool settings::dnd() {
    if (dnd_manual()) return true;
    if (!dnd_sched()) return false;
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    int m = t.tm_hour * 60 + t.tm_min, from = dnd_from(), to = dnd_to();
    if (from == to) return false;
    return from < to ? (m >= from && m < to) : (m >= from || m < to);  // may wrap past midnight
}
bool settings::wifi() { return get_int(key::wifi, 1) != 0; }
bool settings::bt() { return get_int(key::bt, 1) != 0; }
bool settings::perf() { return get_int(key::perf, 0) != 0; }
bool settings::double_tap_lock() { return get_int(key::dbl_lock, 1) != 0; }
bool settings::app_trim() { return get_int(key::app_trim, 1) != 0; }

bool settings::has_pin() { return !hal::kv_get(key::pin, "").empty(); }
bool settings::lock_pattern() { return hal::kv_get(key::pin, "").rfind('P', 0) == 0; }
bool settings::check_pin(const std::string& digits) {
    std::string saved = hal::kv_get(key::pin, "");
    if (saved.empty() || digits.empty()) return false;
    return saved == (saved[0] == 'P' ? "P" + digits : digits);
}
void settings::set_pin(const std::string& digits) { hal::kv_set(key::pin, digits); }
void settings::set_pattern(const std::string& dots) { hal::kv_set(key::pin, "P" + dots); }
int settings::pin_length() { return lock_pattern() ? 0 : (int)hal::kv_get(key::pin, "").size(); }

// Secrets stay on the device: anyone with the SD card could read them
namespace {
const char* const SECRET_KEYS[] = {settings::key::pin, settings::key::wifi_saved, settings::key::web_pass,
                                   settings::key::api_token, settings::key::gh_token,
                                   settings::key::tonyx_key};
constexpr size_t SECRET_COUNT = sizeof(SECRET_KEYS) / sizeof(SECRET_KEYS[0]);

bool secret_line(const std::string& line) {
    for (const char* k : SECRET_KEYS) {
        std::string prefix = std::string(k) + "=";
        if (line.compare(0, prefix.size(), prefix) == 0) return true;
    }
    return false;
}
} // namespace

bool settings::backup() {
    std::string out, all = hal::kv_export();
    for (size_t at = 0; at < all.size();) {
        size_t nl = all.find('\n', at);
        if (nl == std::string::npos) nl = all.size();
        std::string line = all.substr(at, nl - at);
        if (!secret_line(line)) out += line + "\n";
        at = nl + 1;
    }
    return hal::sd_write(BACKUP_PATH, out);
}

bool settings::restore() {
    std::string text;
    if (!hal::sd_read(BACKUP_PATH, text) || text.empty()) return false;
    std::string kept[SECRET_COUNT];
    for (size_t i = 0; i < SECRET_COUNT; i++) kept[i] = hal::kv_get(SECRET_KEYS[i], "");
    hal::kv_import(text);
    for (size_t i = 0; i < SECRET_COUNT; i++) hal::kv_set(SECRET_KEYS[i], kept[i]);
    return true;
}

void settings::factory_reset() { hal::kv_clear(); }

bool settings::in_list(const char* key, const std::string& name) {
    std::string list = "\n" + hal::kv_get(key, "") + "\n";
    return list.find("\n" + name + "\n") != std::string::npos;
}

void settings::set_in_list(const char* key, const std::string& name, bool on) {
    if (in_list(key, name) == on) return;
    std::string list = hal::kv_get(key, "");
    if (on) {
        list += (list.empty() ? "" : "\n") + name;
    } else {
        list = "\n" + list + "\n";
        list.erase(list.find("\n" + name + "\n"), name.size() + 1);
        list = list.substr(1, list.size() > 1 ? list.size() - 2 : 0);
    }
    hal::kv_set(key, list);
}
