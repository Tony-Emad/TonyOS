#pragma once
// Typed access to persistent settings (backed by hal::kv_*).

#include <string>

namespace settings {

// Keys and their defaults
namespace key {
constexpr const char* brightness = "brightness";  // 5..100 while on USB / charger
constexpr const char* battery_brightness = "battery_brightness"; // 5..100 while running from the cell, default 70
constexpr const char* dark       = "dark";        // 0/1, old setting, read when "theme" is missing
constexpr const char* theme      = "theme";       // ThemeMode
constexpr const char* wallpaper  = "wallpaper";   // index into theme wallpapers
constexpr const char* auto_update = "auto_update"; // 0/1 check GitHub for updates
constexpr const char* accent     = "accent";      // index into theme accents
constexpr const char* icon_style = "icon_style";  // 0 = TonyOS Color, 1 = Orbital Circles
constexpr const char* h24        = "h24";         // 0/1
constexpr const char* tz         = "tz";          // time zone id, see timeutil::zones()
constexpr const char* font_size  = "font_size";   // theme::FontSize
constexpr const char* rotation   = "rotation";    // 0 / 90 / 180 / 270
constexpr const char* timeout    = "timeout";     // seconds until sleep, 0 = never
constexpr const char* saver      = "saver";       // battery saver: 0 off, 1 auto at 20%, 2 on battery (default)
constexpr const char* cable_only = "cable_only"; // 0/1 turn off when the charger cable is unplugged, back on when plugged in
constexpr const char* batt_manual = "batt_manual"; // 0/1 runs on a cell with no reading wire (GPIO 1): count as on battery
constexpr const char* dnd        = "dnd";         // 0/1 Do Not Disturb (manual switch)
constexpr const char* dnd_sched  = "dnd_sched";   // 0/1 Do Not Disturb on a schedule
constexpr const char* dnd_from   = "dnd_from";    // schedule start, minutes after midnight
constexpr const char* dnd_to     = "dnd_to";      // schedule end, minutes after midnight
constexpr const char* wifi       = "wifi";        // 0/1
constexpr const char* bt         = "bt";          // 0/1
constexpr const char* perf       = "perf";        // 0/1 FPS / CPU overlay
constexpr const char* pin        = "pin";         // lock screen PIN digits, "" = none (never backed up)
constexpr const char* wifi_saved = "wifi_saved";  // saved Wi-Fi networks, see network:: (never backed up)
constexpr const char* apps_off   = "apps_off";    // uninstalled apps (names, see in_list)
constexpr const char* apps_home  = "apps_home";   // apps on the home screen, missing = the defaults
constexpr const char* apps_order = "apps_order";  // user order of installed home apps, one name per line
constexpr const char* apps_mute  = "apps_mute";   // apps whose notifications are off
constexpr const char* web        = "web";         // 0/1 web panel and API
constexpr const char* web_pass   = "web_pass";    // web panel password, "" = none (never backed up)
constexpr const char* api_token  = "api_token";   // token for scripts: /api/notify (never backed up)
constexpr const char* gh_token   = "gh_token";    // GitHub token to read updates from the private repo (never backed up)
constexpr const char* autostart  = "autostart";  // app opened after boot, "" = none
constexpr const char* dbl_lock   = "dbl_lock";   // 0/1 double-tap empty space on home / lock to lock and sleep
constexpr const char* app_trim   = "app_trim";   // 0/1 stop idle background apps to keep memory free
constexpr const char* tonyx    = "tonyx";       // TonyX: 0/1 link to the Mac companion (default off)
constexpr const char* tonyx_key = "tonyx_key";   // TonyX: paired Mac's key, hex (never backed up)
constexpr const char* tonyx_kid = "tonyx_kid";   // TonyX: that key's id
constexpr const char* tonyx_mac = "tonyx_mac";   // TonyX: paired Mac's name
constexpr const char* tonyx_peer = "tonyx_peer"; // TonyX: the allowed Mac's Bluetooth identity (pairs again without asking)
constexpr const char* tonyx_iv  = "tonyx_iv";    // TonyX: update interval ms while open (default 1000)
constexpr const char* tonyx_warn = "tonyx_warn"; // TonyX: AI usage warnings 0 off, 1 = 95%, 2 = 85/95%, 3 = 70/85/95% (default)
constexpr const char* tonyx_warned = "tonyx_warned"; // TonyX: usage warnings already shown (kept across restarts)
constexpr const char* tonyx_tab = "tonyx_tab";   // TonyX: tab it opens on
constexpr const char* tonyx_awake = "tonyx_awake"; // TonyX: 0/1 keep the screen on while open
constexpr const char* tonyx_full = "tonyx_full";  // TonyX: 0/1 open as the full-screen Glance (default on)
constexpr const char* tonyx_profiles = "tonyx_prof"; // TonyX: 0/1 follow the Mac's front app (default on)
constexpr const char* ota_url    = "ota_url";     // other update manifest URL, "" = OTA_MANIFEST in UPDATE_REPO
constexpr const char* sound      = "sound";       // 0/1 system speaker sounds (default off)
}

// Name lists stored in one key, one name per line
bool in_list(const char* key, const std::string& name);
void set_in_list(const char* key, const std::string& name, bool on);

std::string get(const char* key, const std::string& def = "");
void set(const char* key, const std::string& value);
int get_int(const char* key, int def);
void set_int(const char* key, int value);

constexpr int WALLPAPER_PHOTO = 50;  // wallpaper value: the uploaded picture (core/media)

enum ThemeMode { THEME_LIGHT = 0, THEME_DARK = 1, THEME_AUTO = 2 };
constexpr int NIGHT_START = 19;  // Auto theme: dark from 19:00 to 07:00
constexpr int NIGHT_END = 7;

int brightness();
int battery_brightness();
int theme_mode();
bool dark();  // effective: follows the clock in Auto mode
int wallpaper();
bool auto_update();
int accent();
int icon_style();
bool h24();
int timeout();
bool dnd();         // effective: manual switch or inside the schedule
bool dnd_manual();
bool dnd_sched();
int dnd_from();    // minutes after midnight, default 22:00
int dnd_to();      // default 07:00
bool wifi();
bool bt();
bool perf();
bool double_tap_lock();  // default on
bool app_trim();         // default on
// Screen lock: a PIN (digits) or a drawn pattern (the dots in order, "1".."9").
// Both live in key::pin; a pattern is saved with a 'P' in front.
bool has_pin();       // any screen lock is set
bool lock_pattern();  // it is a pattern
bool check_pin(const std::string& digits);  // the PIN, or the pattern's dots
int pin_length();  // digits in the saved PIN, 0 = none or a pattern (the unlock pad continues on its own at this length)
void set_pin(const std::string& digits);  // "" removes the lock
void set_pattern(const std::string& dots);

// Backup / restore all settings as a text file on the SD card
constexpr const char* BACKUP_PATH = "TonyOS/backups/settings.txt";
bool backup();
bool restore();

void factory_reset();

} // namespace settings
