#pragma once
// App manager and launcher (shell layer): what an app is, the catalog, and the
// boot, lock and home screens. Apps themselves live in apps/ and register here.

#include "lvgl.h"

#include <functional>
#include <string>
#include <vector>

struct AppInfo {
    const char* name;
    const char* icon;    // ICON_* from fonts/fonts.h
    uint32_t color;      // icon color (shown as a tonal pair)
    std::function<void(lv_obj_t* content)> build;
    bool pinned = false; // on the home screen by default (all apps are in the drawer)
    bool system = false; // part of TonyOS: can't be uninstalled
    std::function<void()> clear_data;  // forget what the app saved; nullptr = nothing saved
    std::function<void()> stop;        // force stop: also end background work (nullptr = none)
    std::function<bool()> busy;        // doing useful work in the background: kept longer
    const lv_image_dsc_t* art = nullptr;  // colorful icon artwork, nullptr = tonal system glyph
    std::function<void(const std::string& url)> open_url;  // opens a link (remote "browse" command)
    bool keep_awake = false;  // while it is open (any of its pages), the screen never dims or sleeps
    std::function<bool()> keep_awake_setting = nullptr;  // optional per-app setting controlling keep_awake
    bool uses_bluetooth = false;  // on battery: opening it turns a paused Bluetooth back on
};

// The app catalog, installed or not. The apps layer fills it once at boot
// (register_apps() in apps/registry.cpp): the shell never names an app's code.
const std::vector<AppInfo>& all_apps();

// App management (shell/appmgr.cpp). Apps are built in, so "uninstall" hides
// the app everywhere and deletes its data; it can be installed again from
// Settings > Apps.
namespace apps {
void set_catalog(std::vector<AppInfo> list);
std::vector<const AppInfo*> home_order();
void set_home_order(const std::vector<std::string>& names);
const AppInfo* find(const std::string& name);
void open(const AppInfo& app);
bool open_named(const std::string& name);  // false if there is no such installed app
bool installed(const AppInfo& app);
void set_installed(const AppInfo& app, bool on);
bool on_home(const AppInfo& app);
void set_on_home(const AppInfo& app, bool on);
bool notifications(const AppInfo& app);
void set_notifications(const AppInfo& app, bool on);
bool running(const AppInfo& app);  // its page is open
void force_stop(const AppInfo& app);
// Apps with background work (`stop`) keep running after their page closes.
// Every 2 s (os housekeeping): with "Stop idle apps" on, those unused for
// IDLE_MIN minutes and not busy are stopped; when memory is low, the least
// recently used ones are stopped first (idle before busy, never the one on screen).
bool in_background(const AppInfo& app);
void trim(bool low_memory);
constexpr int IDLE_MIN = 15;
void menu(const AppInfo& app);     // long press on an app icon
void build_list(lv_obj_t* content);                      // Settings > Apps
void build_info(lv_obj_t* content, const AppInfo& app);  // one app's settings
// The app's icon at `size` px: its artwork (TonyOS's colorful illustration
// family), or a tonal system glyph for apps without artwork.
lv_obj_t* icon(lv_obj_t* parent, const AppInfo& app, int size);
}

namespace boot { lv_obj_t* create_screen(std::function<void()> done); }
namespace lock { lv_obj_t* create_screen(); }
namespace home {
lv_obj_t* create_screen();
void open_drawer();
void close_drawer();
bool drawer_open();
int page_count();                       // swipeable home pages
void show_page(int index, bool anim);   // also used by the performance test
}
