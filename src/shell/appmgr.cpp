#include "shell/apps.h"
#include "config.h"
#include "core/logs.h"
#include "core/notify.h"
#include "shell/os.h"
#include "core/settings.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "fonts/app_icons.h"
#include "fonts/fonts.h"

#include <algorithm>
#include <cstring>
#include <map>

namespace {

constexpr const char* DEFAULT_HOME = "\x01";  // apps_home never written: use AppInfo::pinned

// Apps opened since their last stop, with when they were last on screen
struct Usage {
    bool active = false;
    uint32_t last_used = 0;  // lv_tick_get()
};
std::map<std::string, Usage> usage;

std::vector<AppInfo> catalog;

void refresh_soon() {
    // Called from inside a dialog or a row of the screen that gets rebuilt
    lv_async_call([](void*) { os::refresh(); }, nullptr);
}

std::vector<const AppInfo*> sorted_apps() {
    std::vector<const AppInfo*> out;
    for (const auto& a : all_apps()) out.push_back(&a);
    std::sort(out.begin(), out.end(), [](const AppInfo* a, const AppInfo* b) { return strcmp(a->name, b->name) < 0; });
    return out;
}

const char* status(const AppInfo& a) {
    if (!apps::installed(a)) return "Uninstalled";
    if (apps::running(a)) return "Running";
    if (apps::in_background(a)) return "Running in the background";
    return a.system ? "System app" : "Installed";
}

void ask_force_stop(const AppInfo& app) {
    std::string title = "Force stop " + std::string(app.name) + "?";
    ui::confirm(title.c_str(), "If you force stop an app, it may misbehave.", [&app] {
        apps::force_stop(app);
        refresh_soon();
    });
}

void ask_uninstall(const AppInfo& app) {
    std::string title = "Uninstall " + std::string(app.name) + "?";
    ui::confirm(title.c_str(), "The app and everything it saved will be removed. You can install it again from Settings > Apps.",
                [&app] {
                    apps::set_installed(app, false);
                    refresh_soon();
                });
}

void ask_clear(const AppInfo& app) {
    std::string title = "Clear " + std::string(app.name) + " data?";
    ui::confirm(title.c_str(), "Everything this app saved will be deleted.", [&app] {
        app.clear_data();
        refresh_soon();
    });
}

void open_info(const AppInfo& app) {
    os::push("App info", [&app](lv_obj_t* c) { apps::build_info(c, app); });
}

} // namespace

const AppInfo* apps::find(const std::string& name) {
    for (const auto& a : all_apps()) {
        std::string n = a.name;
        if (n.size() == name.size() && std::equal(n.begin(), n.end(), name.begin(),
                                                  [](char x, char y) { return tolower(x) == tolower(y); }))
            return &a;
    }
    return nullptr;
}

const std::vector<AppInfo>& all_apps() { return catalog; }

void apps::set_catalog(std::vector<AppInfo> list) { catalog = std::move(list); }

bool apps::open_named(const std::string& name) {
    const AppInfo* a = find(name);
    if (!a || !installed(*a)) return false;
    open(*a);
    return true;
}

void apps::open(const AppInfo& app) {
    if (!installed(app)) return;
    if (running(app)) os::close(app.name);  // bring it to the front instead of stacking it twice
    usage[app.name] = {true, lv_tick_get()};
    os::push(app.name, app.build);
}

bool apps::in_background(const AppInfo& app) {
    auto it = usage.find(app.name);
    return app.stop && it != usage.end() && it->second.active && !running(app);
}

void apps::trim(bool low_memory) {
    uint32_t now = lv_tick_get();
    std::vector<const AppInfo*> idle;
    for (const auto& a : all_apps()) {
        auto it = usage.find(a.name);
        if (it == usage.end() || !it->second.active) continue;
        if (running(a)) {
            it->second.last_used = now;  // its page is in the stack: in use
            continue;
        }
        if (a.stop) idle.push_back(&a);
        else it->second.active = false;  // nothing left running once its page closed
    }
    if (idle.empty()) return;
    auto is_busy = [](const AppInfo* a) { return a->busy && a->busy(); };
    auto stop = [](const AppInfo* a, const char* why) {
        a->stop();
        usage[a->name].active = false;
        logs::add("mem", "stopped %s (%s)", a->name, why);
    };
    if (low_memory) {
        // Least recently used first, idle before busy: one per check, then see if it was enough
        std::sort(idle.begin(), idle.end(), [&](const AppInfo* x, const AppInfo* y) {
            if (is_busy(x) != is_busy(y)) return !is_busy(x);
            return usage[x->name].last_used < usage[y->name].last_used;
        });
        stop(idle.front(), "low memory");
        notify::post("System", ICON_MEMORY, 0xD0548E, "Memory was low",
                     std::string(idle.front()->name) + " was stopped to keep TonyOS running smoothly.");
        return;
    }
    if (!settings::app_trim()) return;
    for (const AppInfo* a : idle)
        if (!is_busy(a) && now - usage[a->name].last_used > IDLE_MIN * 60000u) stop(a, "idle");
}

bool apps::installed(const AppInfo& app) { return app.system || !settings::in_list(settings::key::apps_off, app.name); }

void apps::set_installed(const AppInfo& app, bool on) {
    if (app.system) return;
    if (!on) {
        force_stop(app);
        if (app.clear_data) app.clear_data();
        set_on_home(app, false);
    }
    settings::set_in_list(settings::key::apps_off, app.name, !on);
}

bool apps::on_home(const AppInfo& app) {
    std::string list = settings::get(settings::key::apps_home, DEFAULT_HOME);
    if (list == DEFAULT_HOME) return app.pinned;
    return settings::in_list(settings::key::apps_home, app.name);
}

std::vector<const AppInfo*> apps::home_order() {
    std::vector<const AppInfo*> out;
    std::string saved = settings::get(settings::key::apps_order, "");

    auto add = [&out](const AppInfo* app) {
        if (!app || !apps::installed(*app)) return;
        if (std::find(out.begin(), out.end(), app) == out.end()) out.push_back(app);
    };

    // Keep the user's order first, then append newly installed apps in the
    // registry order so installing an app never makes it disappear from Home.
    for (size_t at = 0; at < saved.size();) {
        size_t nl = saved.find('\n', at);
        if (nl == std::string::npos) nl = saved.size();
        if (nl > at) add(apps::find(saved.substr(at, nl - at)));
        at = nl + 1;
    }
    for (const auto& app : all_apps()) add(&app);
    return out;
}

void apps::set_home_order(const std::vector<std::string>& names) {
    std::string saved;
    for (const auto& name : names) {
        if (name.empty()) continue;
        if (!saved.empty()) saved += '\n';
        saved += name;
    }
    settings::set(settings::key::apps_order, saved);
}

void apps::set_on_home(const AppInfo& app, bool on) {
    if (settings::get(settings::key::apps_home, DEFAULT_HOME) == DEFAULT_HOME) {
        // First change: write down the defaults, then edit them
        std::string list;
        for (const auto& a : all_apps())
            if (a.pinned) list += (list.empty() ? "" : "\n") + std::string(a.name);
        settings::set(settings::key::apps_home, list);
    }
    settings::set_in_list(settings::key::apps_home, app.name, on);
}

bool apps::notifications(const AppInfo& app) { return !settings::in_list(settings::key::apps_mute, app.name); }

void apps::set_notifications(const AppInfo& app, bool on) {
    settings::set_in_list(settings::key::apps_mute, app.name, !on);
}

bool apps::running(const AppInfo& app) { return os::is_open(app.name); }

void apps::force_stop(const AppInfo& app) {
    if (app.stop) app.stop();
    usage[app.name].active = false;
    os::close(app.name);
}

// ---------- Long-press menu ----------

void apps::menu(const AppInfo& app) {
    auto& p = theme::p();
    lv_obj_t* scrim = ui::box(lv_layer_top());
    lv_obj_set_size(scrim, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scrim, LV_OPA_40, 0);
    lv_obj_add_flag(scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(scrim, LV_OBJ_FLAG_GESTURE_BUBBLE);
    ui::on_click(scrim, [scrim] { lv_obj_delete_async(scrim); });

    lv_obj_t* d = ui::box(scrim);
    lv_obj_add_flag(d, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(d, 300, LV_SIZE_CONTENT);
    // Anchored to the long-pressed icon: below it in the top half, above it in
    // the bottom half (centered when there is no pointer, e.g. from the web panel)
    lv_indev_t* indev = lv_indev_active();
    if (indev) {
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        int32_t x = LV_CLAMP(pt.x - 150, 12, SCREEN_W - 300 - 12);
        if (pt.y < SCREEN_H / 2) lv_obj_align(d, LV_ALIGN_TOP_LEFT, x, LV_MIN(pt.y + 44, SCREEN_H - 260));
        else lv_obj_align(d, LV_ALIGN_BOTTOM_LEFT, x, -LV_MAX(SCREEN_H - pt.y + 44, 24));
    } else {
        lv_obj_center(d);
    }
    lv_obj_set_style_bg_color(d, p.surface2, 0);
    lv_obj_set_style_border_color(d, p.outline, 0);
    lv_obj_set_style_border_width(d, 1, 0);
    lv_obj_set_style_shadow_color(d, lv_color_black(), 0);
    lv_obj_set_style_shadow_opa(d, LV_OPA_50, 0);
    lv_obj_set_style_shadow_width(d, 20, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(d, theme::RADIUS_L, 0);
    lv_obj_set_style_pad_all(d, 10, 0);
    lv_obj_set_style_pad_row(d, 4, 0);
    lv_obj_set_flex_flow(d, LV_FLEX_FLOW_COLUMN);

    lv_obj_t* head = ui::box(d);
    lv_obj_set_size(head, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(head, 8, 0);
    lv_obj_set_style_pad_column(head, 14, 0);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    apps::icon(head, app, 44);
    ui::label(head, app.name, p.text, FONT_TITLE_S);

    lv_obj_t* card = ui::card(d);
    // Actions, not pages: no chevron. Destructive ones in red.
    auto item = [scrim, card, &p](const char* icon, const char* title, std::function<void()> fn,
                                  bool danger = false) {
        lv_obj_t* r = ui::row(card, icon, title);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(r, p.surface2, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
        ui::clip_card_while_pressed(r);
        if (danger) {
            lv_color_t red = lv_color_hex(ui::DANGER);
            lv_obj_set_style_text_color(lv_obj_get_child(r, 0), red, 0);
            lv_obj_set_style_text_color(lv_obj_get_child(lv_obj_get_child(r, 1), 0), red, 0);
        }
        ui::on_click(r, [scrim, fn] {
            lv_obj_delete_async(scrim);
            fn();
        });
    };
    item(ICON_INFO, "App info", [&app] { open_info(app); });
    if (running(app)) item(ICON_STOP, "Force stop", [&app] { ask_force_stop(app); }, true);
    if (on_home(app)) item(ICON_HOME, "Remove from home", [&app] {
        set_on_home(app, false);
        refresh_soon();
    });
    else item(ICON_HOME, "Add to home", [&app] {
        set_on_home(app, true);
        refresh_soon();
    });
    if (!app.system) item(ICON_DELETE, "Uninstall", [&app] { ask_uninstall(app); }, true);

    ui::anim_translate_y(d, 16, 0, theme::ANIM_FAST);
}

// ---------- Settings > Apps ----------

void apps::build_list(lv_obj_t* c) {
    int count = 0, off = 0;
    for (const auto& a : all_apps()) {
        count++;
        if (!installed(a)) off++;
    }
    std::string sum = std::to_string(count - off) + " installed" + (off ? ", " + std::to_string(off) + " uninstalled" : "");
    ui::label(c, sum.c_str(), theme::p().text_dim, FONT_BODY);

    // Start-up app and idle trimming
    lv_obj_t* card = ui::card(c, "Start-up & memory");
    std::vector<std::string> names = {""};
    std::string opts = "None";
    int sel = 0;
    std::string current = settings::get(settings::key::autostart, "");
    for (const AppInfo* a : sorted_apps()) {
        if (!installed(*a) || strcmp(a->name, "Settings") == 0) continue;
        if (current == a->name) sel = (int)names.size();
        names.push_back(a->name);
        opts += std::string("\n") + a->name;
    }
    ui::row_dropdown(card, ICON_RESTART_ALT, "Open at start-up", opts.c_str(), sel, [names](int i) {
        settings::set(settings::key::autostart, names[i]);
    });
    std::string idle_sum = "Apps left in the background for " + std::to_string(IDLE_MIN) +
                           " minutes are stopped (not while busy)";
    ui::row_switch(card, ICON_MEMORY, "Stop idle apps", settings::app_trim(), [](bool on) {
        settings::set_int(settings::key::app_trim, on);
    }, idle_sum.c_str());

    card = ui::card(c, "All apps");
    for (const AppInfo* a : sorted_apps())
        ui::row_nav(card, a->icon, a->name, [a] { open_info(*a); }, status(*a), a->color);
}

void apps::build_info(lv_obj_t* c, const AppInfo& app) {
    auto& p = theme::p();
    bool inst = installed(app);

    lv_obj_t* hero = ui::box(c);
    lv_obj_set_size(hero, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(hero, 8, 0);
    lv_obj_set_style_pad_row(hero, 6, 0);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    apps::icon(hero, app, 72);
    ui::label(hero, app.name, p.text, FONT_HEADLINE);
    ui::label(hero, status(app), p.text_dim, FONT_BODY);

    // Open / Force stop / Uninstall, like Android's app info buttons
    lv_obj_t* btns = ui::box(c);
    lv_obj_set_size(btns, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btns, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(btns, 8, 0);
    // Hierarchy: the main action filled, the others tonal, destructive in red
    enum Kind { MAIN, SECONDARY, DESTRUCTIVE };
    auto action = [btns, &p](const char* icon, const char* text, bool on, std::function<void()> fn,
                             Kind kind = MAIN) {
        std::string t = std::string(icon) + "  " + text;
        lv_obj_t* b = !on                 ? ui::button(btns, t.c_str(), p.surface3, fn)
                      : kind == MAIN      ? ui::button(btns, t.c_str(), p.accent, fn)
                                          : ui::tonal_button(btns, t.c_str(), fn, kind == DESTRUCTIVE);
        lv_obj_set_flex_grow(b, 1);
        if (!on) {
            lv_obj_add_state(b, LV_STATE_DISABLED);
            lv_obj_set_style_text_color(lv_obj_get_child(b, 0), p.text_dim, 0);
        }
    };
    if (inst) {
        action(ICON_PLAY_ARROW, "Open", true, [&app] { open(app); });
        action(ICON_STOP, "Stop", running(app) || app.stop, [&app] { ask_force_stop(app); }, SECONDARY);
        if (!app.system) action(ICON_DELETE, "Uninstall", true, [&app] { ask_uninstall(app); }, DESTRUCTIVE);
    } else {
        action(ICON_DOWNLOAD, "Install", true, [&app] {
            set_installed(app, true);
            refresh_soon();
        });
    }
    if (!inst) return;

    lv_obj_t* card = ui::card(c, "Settings");
    ui::row_switch(card, ICON_HOME, "Show on home screen", on_home(app), [&app](bool on) { set_on_home(app, on); });
    ui::row_switch(card, ICON_NOTIFICATIONS, "Notifications", notifications(app),
                   [&app](bool on) { set_notifications(app, on); }, "Banners and the notification list");
    if (strcmp(app.name, "Settings") != 0)
        ui::row_switch(card, ICON_RESTART_ALT, "Open at start-up", settings::get(settings::key::autostart, "") == app.name,
                       [&app](bool on) { settings::set(settings::key::autostart, on ? app.name : ""); },
                       "Opens right after TonyOS starts");
    if (app.clear_data) ui::row_nav(card, ICON_CLEAR_ALL, "Clear data", [&app] { ask_clear(app); }, "Delete what the app saved");

    card = ui::card(c, "About");
    ui::row_value(card, ICON_INFO, "Version", OS_VERSION);
    ui::row_value(card, ICON_DEVELOPER_MODE, "Type", app.system ? "System app" : "Built-in app");
}

lv_obj_t* apps::icon(lv_obj_t* parent, const AppInfo& app, int size) {
    // Use a single authored illustration family for app identity. The tiles
    // are colorful, but matte and borderless so they do not read as a theme
    // pack or a glossy launcher shelf.
    const lv_image_dsc_t* img = app.art;
    if (img) {
        // Orbital mode adds the strong black contour from the reference style
        // without changing the artwork itself or introducing a launcher shelf.
        if (settings::icon_style() == 1) {
            lv_obj_t* ring = ui::box(parent);
            lv_obj_set_size(ring, size, size);
            lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(ring, lv_color_black(), 0);
            lv_obj_set_style_bg_opa(ring, LV_OPA_COVER, 0);
            lv_obj_set_style_pad_all(ring, 2, 0);
            lv_obj_set_style_clip_corner(ring, true, 0);
            lv_obj_t* o = lv_image_create(ring);
            lv_image_set_src(o, img);
            lv_obj_set_size(o, size - 4, size - 4);
            lv_image_set_scale(o, 256 * (size - 4) / APP_ICON_SIZE);
            lv_image_set_inner_align(o, LV_IMAGE_ALIGN_CENTER);
            lv_obj_center(o);
            lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
            return ring;
        }
        lv_obj_t* o = lv_image_create(parent);
        lv_image_set_src(o, img);
        if (size != APP_ICON_SIZE) {
            lv_image_set_scale(o, 256 * size / APP_ICON_SIZE);
            lv_obj_set_size(o, size, size);
            lv_image_set_inner_align(o, LV_IMAGE_ALIGN_CENTER);
        }
        lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
        return o;
    }
    const lv_font_t* font = size >= 56 ? FONT_ICON_L : FONT_ICON;
    return ui::icon_tile(parent, app.icon, size, theme::p().surface2, theme::p().accent, font);
}
