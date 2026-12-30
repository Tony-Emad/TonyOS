// Simulator only: `make shots` walks through the main screens and saves a
// screenshot of each to the folder in $TONYOS_SHOTS, then exits.

#include "apps/apps.h"
#include "config.h"
#include "core/clocksvc.h"
#include "core/notify.h"
#include "core/tonyx.h"
#include "shell/os.h"
#include "shell/pinpad.h"
#include "hal/hal.h"
#include "hal/sim/sim.h"
#include "ui/ui.h"
#include "core/update.h"
#include "core/settings.h"
#include "shell/shade.h"
#include "shell/statusbar.h"
#include "ui/theme.h"
#include "fonts/fonts.h"
#include "lvgl.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

std::string dir;
size_t step = 0;
int theme_before = 1;
int wifi_before = 1;

void save(const char* name) {
    lv_refr_now(nullptr);
    const uint16_t* px = sim::frame();
    std::string path = dir + "/" + name + ".ppm";
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int y = 0; y < SCREEN_H; y++) {
        const uint16_t* row = px + y * SCREEN_W;
        for (int x = 0; x < SCREEN_W; x++) {
            uint16_t c = row[x];
            // RGB565 -> 8 bits per channel, repeating the top bits (white stays 255, as on the panel)
            uint8_t r = c >> 11, g = (c >> 5) & 0x3F, b = c & 0x1F;
            uint8_t rgb[3] = {(uint8_t)(r << 3 | r >> 2), (uint8_t)(g << 2 | g >> 4), (uint8_t)(b << 3 | b >> 2)};
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    printf("saved %s\n", path.c_str());
}

// Scrolls the first scrollable page content under `obj` down by `dy`
bool scroll_down(lv_obj_t* obj, int dy) {
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++) {
        lv_obj_t* ch = lv_obj_get_child(obj, i);
        if (lv_obj_has_flag(ch, LV_OBJ_FLAG_HIDDEN)) continue;
        if (lv_obj_get_scroll_bottom(ch) > 0) {
            lv_obj_scroll_by(ch, 0, -dy, LV_ANIM_OFF);
            return true;
        }
        if (scroll_down(ch, dy)) return true;
    }
    return false;
}

// The overlay a step opened on lv_layer_top (touch test,
// app menu): the newest visible full-screen child. Not simply the last child:
// the home bar moves itself to the front after every screen change.
void close_overlay() {
    lv_obj_t* top = lv_layer_top();
    for (int32_t i = (int32_t)lv_obj_get_child_count(top) - 1; i >= 0; i--) {
        lv_obj_t* c = lv_obj_get_child(top, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        if (lv_obj_get_width(c) >= SCREEN_W && lv_obj_get_height(c) >= SCREEN_H) {
            lv_obj_delete(c);
            return;
        }
    }
}

// Each step does something, the next one (700 ms later) takes the picture
// First object of a widget class on the screen (depth first)
lv_obj_t* find_class(lv_obj_t* o, const lv_obj_class_t* cls, int nth) {
    static int seen;
    if (o == lv_screen_active()) seen = 0;
    if (lv_obj_check_type(o, cls) && seen++ == nth) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++)
        if (lv_obj_t* f = find_class(lv_obj_get_child(o, i), cls, nth)) return f;
    return nullptr;
}

const std::vector<std::function<void()>> steps = {
    [] { save("1-lock"); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2-home"); settings::set_int(settings::key::wallpaper, 0); os::apply_theme(); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2w-wallpaper-0"); settings::set_int(settings::key::wallpaper, 1); os::apply_theme(); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2w-wallpaper-1"); settings::set_int(settings::key::wallpaper, 2); os::apply_theme(); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2w-wallpaper-2"); settings::set_int(settings::key::wallpaper, 3); os::apply_theme(); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2w-wallpaper-3"); settings::set_int(settings::key::wallpaper, 4); os::apply_theme(); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2w-wallpaper-4"); settings::set_int(settings::key::wallpaper, 5); os::apply_theme(); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2w-wallpaper-5"); settings::set_int(settings::key::wallpaper, 6); os::apply_theme(); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2w-wallpaper-6"); settings::set_int(settings::key::wallpaper, 7); os::apply_theme(); os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("2w-wallpaper-7"); settings::set_int(settings::key::wallpaper, 0); os::apply_theme();
         os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { home::open_drawer(); },

    [] { save("3-drawer"); os::show_home(LV_SCR_LOAD_ANIM_NONE); shade::open(); },
    [] { save("4-shade"); shade::expand(); },
    [] { save("4b-shade-expanded"); shade::close(false);
         notify::post("Deliveries", ICON_LOCAL_SHIPPING, 0xE0A43A, "Package arriving today",
                      "Your order is out for delivery."); },
    [] { save("5-banner"); os::push("Settings", settings_app::build); },
    [] { save("6-settings"); os::push("About device", settings_app::build_about); },
    [] { save("7-about"); settings::backup(); os::push("Storage", settings_app::build_storage); },
    [] { save("7b-storage"); os::push("Developer options", settings_app::build_developer); },
    [] { save("7c-developer"); os::push("Wallpaper & style", settings_app::build_style); },
    [] { save("7d-style"); os::push("System update", settings_app::build_updates); },
    [] {  // press "Check for updates" (content -> second child)
        lv_obj_t* content = lv_obj_get_child(lv_screen_active(), 1);
        lv_obj_send_event(lv_obj_get_child(content, 1), LV_EVENT_CLICKED, nullptr);
    },
    [] {}, [] {}, [] {},
    [] { save("7e-updates"); pinpad::open("Enter PIN", [](const std::string&) { return std::string(); }); },
    [] { save("7f3-pin"); pinpad::open("Draw pattern", [](const std::string&) { return std::string("Wrong pattern"); },
                                       nullptr, 0, true); },
    [] { save("7f3b-pattern"); pinpad::close(); os::push("Network & internet", settings_app::build_network); },
    [] {}, [] {},  // fake scan takes 1.2 s
    [] { save("7f4-wifi"); os::push("TonyNet", [](lv_obj_t* c) {
             lv_obj_t* f = ui::text_field(c, "Password");
             ui::keyboard(lv_obj_get_screen(c), f, [] {}, true);
         }); },
    [] { save("7f5-keyboard"); os::push("Connected devices", settings_app::build_devices); },
    [] { save("7f6-bluetooth"); dev_tests::touch(); },
    [] { save("7f7-touch-test"); close_overlay();  // the test overlay
         os::push("Logs", dev_tests::build_logs); },
    [] { save("7f8-logs"); settings::set_int(settings::key::font_size, theme::FONT_SIZE_LARGE); os::apply_theme();
         os::push("Settings", settings_app::build); },
    [] { save("7f9-large-text"); settings::set_int(settings::key::font_size, theme::FONT_SIZE_NORMAL); os::apply_theme();
         clocksvc::alarms().push_back({7, 0, true});  // in memory only, not saved
         os::push("Clock", clock_app::build); },
    [] { save("7g-clock-alarm"); clocksvc::alarms().pop_back(); os::push("Apps", apps::build_list); },
    [] { save("7h-apps"); os::push("App info", [](lv_obj_t* c) { apps::build_info(c, *apps::find("Clock")); }); },
    [] { save("7h2-app-info"); os::push("To-Do", todo_app::build); },
    [] { save("7h3-todo");
         // Sample pictures, when present on the simulated SD card (pictures/test.jpg, .png)
         if (hal::sd_exists("pictures/test.jpg")) os::push("test.jpg", [](lv_obj_t* c) { files_app::build_file(c, true, "pictures/test.jpg"); }); },
    [] {},  // decoding in the background
    [] { if (hal::sd_exists("pictures/test.jpg")) save("7h4a-files-jpeg");
         if (hal::sd_exists("pictures/test.png")) os::push("test.png", [](lv_obj_t* c) { files_app::build_file(c, true, "pictures/test.png"); }); },
    [] {},
    [] { if (hal::sd_exists("pictures/test.png")) save("7h4b-files-png"); os::push("Files", files_app::build); },
    [] { save("7h4-files"); os::push("Snake", games::snake); },
    [] { save("7h5-snake"); os::push("2048", games::g2048); },
    [] { save("7h6-2048"); os::push("Tic-Tac-Toe", games::tictactoe); },
    [] { save("7h7-tictactoe"); os::push("Breakout", games::breakout); },
    [] { save("7h7a-breakout"); os::push("Unblock", games::unblock); },
    [] { save("7h7b-unblock"); os::push("Quotes", quotes_app::build); },
    [] {},
    [] { save("7h7f-quotes"); os::push("Web panel", settings_app::build_web); },
    [] { save("7h8-web-panel"); os::show_home(LV_SCR_LOAD_ANIM_NONE); apps::menu(*apps::find("Clock")); },
    [] { save("7h9-app-menu"); close_overlay(); },  // the menu
    [] { if (lv_obj_t* tv = find_class(lv_screen_active(), &lv_tileview_class, 0))
             lv_tileview_set_tile_by_index(tv, 1, 0, LV_ANIM_OFF); },
    [] { save("7k-home-page2"); settings::set_int(settings::key::theme, settings::THEME_LIGHT); os::apply_theme();
         os::show_home(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("8-home-light"); shade::open(); },
    [] { save("9-shade-light"); shade::close(false); os::show_lock(LV_SCR_LOAD_ANIM_NONE); },
    [] { save("10-lock-light"); os::push("Settings", settings_app::build); },
    [] { save("11-settings-light"); statusbar::set_visible(false);
         lv_screen_load(boot::create_screen([] {})); },
    [] { save("12-boot");
         // Installer, if a firmware file is on the simulated SD card
         if (hal::sd_exists(update::SD_FILE_GZ) || hal::sd_exists(update::SD_FILE)) update::install_sd();
         else printf("installer: no firmware file on the simulated SD card\n"); },
    [] { save("13-installing");
         settings::set_int(settings::key::theme, theme_before);
         settings::set_int(settings::key::wifi, wifi_before);
         exit(0); },
};

void next(lv_timer_t*) {
    // The run takes minutes: without "touches" auto sleep turned the screen off
    // and every later picture came out black
    lv_display_trigger_activity(nullptr);
    if (step < steps.size()) steps[step++]();
}

// ---------- TonyX run against a real TonyX for Mac ----------
// TONYOS_SHOTS=<dir> TONYOS_TONYX_E2E=1: needs TonyX for Mac running in
// simulator mode. Pairs for real (taps Allow), sends real commands to the
// Companion's test config, saves screenshots, prints "E2E PASS/FAIL" lines.

struct PhStep {
    const char* what;
    std::function<bool()> run;  // true: go to the next step
};
std::vector<PhStep> ph_steps;
size_t ph_at = 0;
int ph_tries = 0, ph_fail = 0, ph_wait = 0;
std::function<void(bool)> ph_pair_answer;
std::map<std::string, std::string> ph_results;  // command -> status

void ph_check(const char* what, bool ok, const std::string& detail = "") {
    printf("E2E %s: %s%s%s\n", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : " - ", detail.c_str());
    if (!ok) ph_fail++;
}

// Taps the visible button whose label is `text` (anywhere on screen or the top layer)
lv_obj_t* find_text(lv_obj_t* o, const char* text) {
    if (lv_obj_check_type(o, &lv_label_class) && strcmp(lv_label_get_text(o), text) == 0) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++)
        if (lv_obj_t* f = find_text(lv_obj_get_child(o, i), text)) return f;
    return nullptr;
}
bool tap(const char* text) {
    lv_obj_t* l = find_text(lv_layer_top(), text);
    if (!l) l = find_text(lv_screen_active(), text);
    if (!l) return false;
    lv_obj_t* target = lv_obj_has_flag(l, LV_OBJ_FLAG_CLICKABLE) ? l : lv_obj_get_parent(l);
    lv_obj_send_event(target, LV_EVENT_CLICKED, nullptr);
    return true;
}

void ph_cmd(const std::string& action, const std::string& target, const std::string& value = "") {
    std::string key = action + " " + target;
    ph_results.erase(key);
    tonyx::command(action, target, value, [key](const std::string& st, const std::string& err, const std::string& data) {
        ph_results[key] = st;
        printf("command %s -> %s %s (%u bytes of data)\n", key.c_str(), st.c_str(), err.c_str(), (unsigned)data.size());
    });
}
bool ph_done(const std::string& key) { return ph_results.count(key) > 0; }

const tonyx::Project* ph_project(const char* id) {
    for (const auto& p : tonyx::projects()) if (p.id == id) return &p;
    return nullptr;
}

bool pause_steps(int n) { return ++ph_wait > n ? (ph_wait = 0, true) : false; }

void tonyx_e2e() {
    ph_steps = {
        {"open", [] {
            tonyx::View v;
            v.code = [](uint32_t) {};
            v.pair_request = [](const std::string& mac, std::function<void(bool)> answer) {
                printf("pair request from %s\n", mac.c_str());
                ph_pair_answer = answer;
            };
            tonyx::forget();
            tonyx::set_view(v);
            tonyx::set_enabled(true);
            settings::set_int(settings::key::tonyx_tab, 0);
            settings::set_int(settings::key::tonyx_full, 1);
            os::show_home(LV_SCR_LOAD_ANIM_NONE);
            os::push("TonyX", tonyx_app::build);
            return true; }},
        {"waiting screen", [] { if (!pause_steps(1)) return false; save("ph-0-waiting"); return true; }},
        {"pair request", [] { return (bool)ph_pair_answer; }},
        {"allow", [] { ph_check("Companion asked to pair", true); ph_pair_answer(true); ph_pair_answer = nullptr; return true; }},
        {"ready", [] { return tonyx::link() == tonyx::Link::Ready && tonyx::has_system(); }},
        {"glance", [] {
            if (!pause_steps(16)) return false;  // the "Mac paired" banner is gone by then
            save("ph-1-glance");
            settings::set_int(settings::key::tonyx_full, 0);  // the tabs for the rest
            os::back();
            os::push("TonyX", tonyx_app::build);
            return true; }},
        {"home", [] {
            if (!pause_steps(3)) return false;
            ph_check("authorized and streaming", tonyx::link() == tonyx::Link::Ready && !tonyx::stale());
            const auto& s = tonyx::system();
            ph_check("system frame", s.mem_total_mb > 0 && s.cpu_x10 >= 0 && !s.cores.empty(),
                     std::to_string(s.cores.size()) + " cores, " + std::to_string(s.mem_total_mb) + " MB");
            save("ph-1b-home-tab");
            return tap("System"); }},
        {"system", [] { if (!pause_steps(3)) return false; save("ph-2-system"); return tap("AI"); }},
        {"ai", [] {
            if (!pause_steps(2)) return false;
            ph_check("AI providers reported", !tonyx::ai().empty(), std::to_string(tonyx::ai().size()) + " providers");
            save("ph-3-ai");
            return tap("Projects"); }},
        {"projects", [] {
            if (!pause_steps(2)) return false;
            ph_check("projects list", ph_project("e2e-sleep") != nullptr);
            save("ph-4-projects");
            ph_cmd("proj.start", "e2e-sleep");
            return true; }},
        {"start", [] { return ph_done("proj.start e2e-sleep"); }},
        {"started", [] {
            ph_check("proj.start ok", ph_results["proj.start e2e-sleep"] == "ok", ph_results["proj.start e2e-sleep"]);
            return true; }},
        {"running", [] {
            auto* p = ph_project("e2e-sleep");
            if (!p || p->state != "running") return false;
            ph_check("project shows running", true);
            return true; }},
        {"duplicate start", [] {
            if (!pause_steps(1)) return false;
            save("ph-5-project-running");
            ph_cmd("proj.start", "e2e-sleep");
            return true; }},
        {"dup result", [] {
            if (!ph_done("proj.start e2e-sleep")) return false;
            ph_check("second start refused", ph_results["proj.start e2e-sleep"] == "error");
            ph_cmd("proj.logs", "e2e-sleep");
            return true; }},
        {"logs", [] { if (!ph_done("proj.logs e2e-sleep")) return false; ph_check("logs", ph_results["proj.logs e2e-sleep"] == "ok");
                      ph_cmd("proj.stop", "e2e-sleep"); return true; }},
        {"stop", [] { if (!ph_done("proj.stop e2e-sleep")) return false; ph_check("proj.stop ok", ph_results["proj.stop e2e-sleep"] == "ok");
                      ph_cmd("proj.start", "no-such-project"); return true; }},
        {"unknown", [] { if (!ph_done("proj.start no-such-project")) return false;
                         ph_check("unknown target refused", ph_results["proj.start no-such-project"] == "unknown");
                         ph_cmd("build.run", "e2e-build"); return true; }},
        {"build", [] { if (!ph_done("build.run e2e-build")) return false; ph_check("build.run ok", ph_results["build.run e2e-build"] == "ok");
                       return true; }},
        {"build finished", [] {
            for (const auto& b : tonyx::builds())
                if (b.id == "e2e-build" && b.state == "ok") { ph_check("build reported ok", true); return tap("Dev"); }
            return false; }},
        {"dev", [] { if (!pause_steps(2)) return false; save("ph-6-dev"); os::push("TonyX settings", tonyx_app::build_settings); return true; }},
        {"settings", [] { if (!pause_steps(1)) return false; save("ph-7-settings"); return true; }},
        {"done", [] {
            settings::set_int(settings::key::tonyx_full, 1);
            tonyx::forget();
            tonyx::set_enabled(false);
            printf("E2E %s (%d failed)\n", ph_fail ? "FAILED" : "ALL PASSED", ph_fail);
            exit(ph_fail ? 1 : 0);
            return true; }},
    };
    lv_timer_create([](lv_timer_t*) {
        lv_display_trigger_activity(nullptr);
        if (ph_at >= ph_steps.size()) return;
        if (ph_steps[ph_at].run()) {
            ph_at++;
            ph_tries = 0;
        } else if (++ph_tries > 90) {  // 45 s
            ph_check(ph_steps[ph_at].what, false, "timed out");
            printf("E2E FAILED at %s\n", ph_steps[ph_at].what);
            tonyx::set_enabled(false);
            exit(1);
        }
    }, 500, nullptr);
}

} // namespace

void sim_shots_start() {
    const char* d = getenv("TONYOS_SHOTS");
    if (!d) return;
    dir = d;
    if (getenv("TONYOS_TONYX_E2E")) {
        lv_timer_t* t = lv_timer_create([](lv_timer_t*) { tonyx_e2e(); }, 3000, nullptr);
        lv_timer_set_repeat_count(t, 1);
        return;
    }
    theme_before = settings::theme_mode();
    wifi_before = settings::wifi();
    settings::set_int(settings::key::wifi, 1);  // update checks need "Wi-Fi"
    settings::set_int(settings::key::theme, settings::THEME_DARK);  // first set dark, later ones light
    os::apply_theme();
    lv_timer_t* t = lv_timer_create(next, 700, nullptr);
    lv_timer_set_period(t, 700);
    lv_timer_pause(t);
    // Wait for the boot animation, then one step every 700 ms
    lv_timer_t* start = lv_timer_create([](lv_timer_t* s) {
        lv_timer_resume((lv_timer_t*)lv_timer_get_user_data(s));
    }, 2800, t);
    lv_timer_set_repeat_count(start, 1);
}
