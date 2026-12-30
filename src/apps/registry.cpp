#include "apps/apps.h"
#include "core/clocksvc.h"
#include "core/tonyx.h"
#include "core/settings.h"
#include "fonts/app_icons.h"
#include "fonts/fonts.h"

#include <cstring>

namespace {

const lv_image_dsc_t* artwork(const char* name) {
    static const std::pair<const char*, const lv_image_dsc_t*> art[] = {
        {"Clock", &appicon_clock},       {"Photos", &appicon_photos},   {"Settings", &appicon_settings},
        {"To-Do", &appicon_todo},        {"Files", &appicon_files},
        {"About", &appicon_about},       {"Snake", &appicon_snake},
        {"2048", &appicon_g2048},        {"Tic-Tac-Toe", &appicon_tictactoe},
        {"Breakout", &appicon_breakout}, {"Unblock", &appicon_unblock},
        {"TonyX", &appicon_tonyx},
    };
    for (const auto& [n, img] : art)
        if (strcmp(n, name) == 0) return img;
    return nullptr;
}

} // namespace

void register_apps() {
    // name, icon, color, build, on home by default, system app, clear data, force stop
    std::vector<AppInfo> list = {
        {"Clock",       ICON_SCHEDULE,          0x5856D6, clock_app::build, true, false, [] {
            clocksvc::alarms().clear();
            clocksvc::save_alarms();
        }, clocksvc::stop_ringing},
        {"Photos",      ICON_PHOTO_LIBRARY,     0xFF9F0A, photos_app::build, true},
        {"Settings",    ICON_SETTINGS,          0x8E8E93, settings_app::build, true, true},
        {"To-Do",       ICON_CHECKLIST,         0xFF453A, todo_app::build, true, false, todo_app::clear},
        {"Quotes",      ICON_FORMAT_QUOTE,      0xFFB800, quotes_app::build, true, false, quotes_app::clear},
        {"TonyX", ICON_DEVELOPER_MODE,   0x22D3EE, tonyx_app::build, false, false, tonyx_app::clear, nullptr,
         [] { return tonyx::link() == tonyx::Link::Ready; }},
        {"Files",       ICON_FOLDER,            0x32ADE6, files_app::build, true, true},
        {"About",       ICON_INFO,              0x5E5CE6, settings_app::build_about, false, true},
        {"Snake",       ICON_SPORTS_ESPORTS,    0x34C759, games::snake, false, false, [] { games::clear("snake"); }},
        {"2048",        ICON_GRID_VIEW,         0xFFB800, games::g2048, false, false, [] { games::clear("2048"); }},
        {"Tic-Tac-Toe", ICON_TAG,               0xFF2D55, games::tictactoe, false, false, [] { games::clear("ttt"); }},
        {"Breakout",    ICON_SPORTS_ESPORTS,    0xAF52DE, games::breakout, false, false, [] { games::clear("breakout"); }},
        {"Unblock",     ICON_APPS,              0xB9834F, games::unblock, false, false, [] { games::clear("unblock"); }},
    };
    for (auto& a : list) {
        a.art = artwork(a.name);
        if (strcmp(a.name, "Settings") == 0) a.open_url = settings_app::open_page;  // shade long press
        // Dashboards: the screen stays on while they are open
        if (strcmp(a.name, "TonyX") == 0) a.keep_awake = true;
        // The Mac link, the Bluetooth settings page
        for (const char* n : {"TonyX", "Settings"})
            if (strcmp(a.name, n) == 0) a.uses_bluetooth = true;
        if (strcmp(a.name, "TonyX") == 0)
            a.keep_awake_setting = [] { return settings::get_int(settings::key::tonyx_awake, 1) != 0; };
    }
    apps::set_catalog(std::move(list));
    // The Browser app was removed: drop its saved history and bookmarks
    for (const char* k : {"browser_hist", "browser_marks"})
        if (!settings::get(k, "").empty()) settings::set(k, "");
}
