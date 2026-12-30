#include "apps/apps.h"
#include "config.h"
#include "core/devbattery.h"
#include "core/audio.h"
#include "core/powersave.h"
#include "core/clocksvc.h"
#include "core/events.h"
#include "core/logs.h"
#include "core/media.h"
#include "core/network.h"
#include "core/notify.h"
#include "shell/os.h"
#include "shell/perf.h"
#include "shell/pinpad.h"
#include "core/update.h"
#include "shell/web.h"
#include "core/settings.h"
#include "ui/theme.h"
#include "core/timeutil.h"
#include "ui/ui.h"
#include "fonts/logo.h"
#include "hal/hal.h"

#include <memory>
#include <string>

namespace {

// Screen timeout choices (seconds, 0 = never)
const int TIMEOUTS[] = {15, 30, 60, 300, 0};
const char* TIMEOUT_OPTIONS = "15 seconds\n30 seconds\n1 minute\n5 minutes\nNever";


std::string bytes(uint64_t b) {
    char buf[32];
    if (b >= 1024ull * 1024 * 1024) lv_snprintf(buf, sizeof(buf), "%.1f GB", b / (1024.0 * 1024 * 1024));
    else if (b >= 1024 * 1024) lv_snprintf(buf, sizeof(buf), "%.1f MB", b / (1024.0 * 1024));
    else if (b >= 1024) lv_snprintf(buf, sizeof(buf), "%u KB", (unsigned)(b / 1024));
    else return b ? "< 1 KB" : "0 KB";
    return buf;
}

std::string usage_text(const hal::StorageInfo& s) {
    return bytes(s.used) + " of " + bytes(s.total) + " used";
}

// Title, "x of y used" and a progress bar
void usage_row(lv_obj_t* card, const char* icon, const char* title, const hal::StorageInfo& s) {
    auto& p = theme::p();
    ui::row(card, icon, title, usage_text(s).c_str());
    lv_obj_t* wrap = ui::box(card);
    lv_obj_set_size(wrap, lv_pct(100), 22);
    lv_obj_set_style_pad_left(wrap, 60, 0);  // line up with the row text
    lv_obj_set_style_pad_right(wrap, 16, 0);
    lv_obj_t* bar = lv_bar_create(wrap);
    lv_obj_set_size(bar, lv_pct(100), 10);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(bar, p.surface3, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(bar, 5, 0);
    lv_obj_set_style_bg_color(bar, p.accent, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, 5, LV_PART_INDICATOR);
    lv_bar_set_range(bar, 0, 1000);
    int permille = s.total ? (int)(s.used * 1000 / s.total) : 0;
    lv_bar_set_value(bar, permille > 0 && permille < 10 ? 10 : permille, LV_ANIM_OFF);  // keep a sliver visible
}

int timeout_index() {
    int t = settings::timeout();
    for (int i = 0; i < 5; i++) if (TIMEOUTS[i] == t) return i;
    return 2;
}

// ---------- Pages ----------

// ---------- Wi-Fi ----------

lv_obj_t* scan_card = nullptr;   // nullptr once the page closes (scan results arrive later)
lv_obj_t* pw_message = nullptr; // password page message, same idea

void wifi_details_page(lv_obj_t* c, const std::string& ssid) {
    hal::WifiStatus st = hal::wifi_status();
    lv_obj_t* card = ui::card(c);
    if (st.connected && st.ssid == ssid) {
        ui::row_value(card, network::signal_icon(st.rssi), "Signal", network::signal_name(st.rssi));
        ui::row_value(card, ICON_LANGUAGE, "IP address", st.ip.c_str());
    } else {
        ui::row_value(card, ICON_WIFI_OFF, "Status", "Not connected");
    }
    ui::row_value(card, ICON_DEVICES, "MAC address", st.mac.c_str());
    ui::row_value(card, ICON_PUBLIC, "Hostname", HOSTNAME ".local");
    if (settings::wifi() && !(st.connected && st.ssid == ssid)) {
        lv_obj_t* connect = ui::button(c, ICON_WIFI "  Connect", theme::p().accent, [ssid] {
            network::reconnect(ssid);
            os::back();
        });
        lv_obj_set_style_margin_top(connect, 8, 0);
    }
    lv_obj_t* forget = ui::button(c, ICON_DELETE "  Forget network", theme::p().accent, [ssid] {
        std::string text = "TonyOS won't join " + ssid + " on its own any more, and you'll need the password to connect again.";
        ui::confirm(("Forget " + ssid + "?").c_str(), text.c_str(), [ssid] {
            network::forget(ssid);
            os::back();
        });
    });
    lv_obj_set_style_margin_top(forget, 8, 0);
}

void wifi_saved_page(lv_obj_t* c) {
    events::bind(c, events::Event::StatusIcons, [] { os::refresh(); });
    hal::WifiStatus st = hal::wifi_status();
    auto list = network::saved();
    lv_obj_t* card = ui::card(c);
    if (list.empty()) ui::row(card, ICON_WIFI_OFF, "No saved networks", "Networks you join are saved here");
    for (const auto& ssid : list) {
        bool here = st.connected && st.ssid == ssid;
        ui::row_nav(card, here ? network::signal_icon(st.rssi) : ICON_WIFI, ssid.c_str(), [ssid] {
            os::push(ssid.c_str(), [ssid](lv_obj_t* c) { wifi_details_page(c, ssid); });
        }, here ? "Connected" : "Saved");
    }
}

void wifi_password_page(lv_obj_t* c, const std::string& ssid) {
    lv_obj_set_style_pad_bottom(c, ui::KEYBOARD_H + 12, 0);
    lv_obj_t* field = ui::text_field(c, "Password");
    lv_textarea_set_password_mode(field, true);
    lv_obj_t* card = ui::card(c);
    ui::row_switch(card, ICON_VISIBILITY, "Show password", false,
                   [field](bool on) { lv_textarea_set_password_mode(field, !on); });
    pw_message = ui::label(c, "", theme::p().text_dim, FONT_BODY);
    ui::on_event(pw_message, LV_EVENT_DELETE, [](lv_event_t*) { pw_message = nullptr; });

    ui::keyboard(lv_obj_get_screen(c), field, [field, ssid] {
        std::string pw = lv_textarea_get_text(field);
        if (pw.size() < 8) {
            lv_label_set_text(pw_message, "Wi-Fi passwords have at least 8 characters");
            return;
        }
        lv_label_set_text(pw_message, ("Connecting to " + ssid + "...").c_str());
        network::connect(ssid, pw, [](bool ok) {
            if (!pw_message) return;
            if (ok) os::back();
            else lv_label_set_text(pw_message, "Couldn't connect. Check the password.");
        });
    }, true);
}

void start_scan();

void fill_scan(const std::vector<hal::WifiNetwork>& list) {
    lv_obj_clean(scan_card);
    std::string current = hal::wifi_status().connected ? hal::wifi_status().ssid : "";
    for (const auto& n : list) {
        if (n.ssid == current) continue;  // shown above
        bool saved = network::is_saved(n.ssid);
        std::string sum = std::string(network::signal_name(n.rssi)) + "  \xE2\x80\xA2  " +
                          (saved ? "Saved" : n.secure ? "Secured" : "Open");
        ui::row_nav(scan_card, network::signal_icon(n.rssi), n.ssid.c_str(), [n, saved] {
            if (saved) network::reconnect(n.ssid);
            else if (!n.secure) network::connect(n.ssid, "");
            else os::push(n.ssid.c_str(), [ssid = n.ssid](lv_obj_t* c) { wifi_password_page(c, ssid); });
        }, sum.c_str());
    }
    if (lv_obj_get_child_count(scan_card) == 0) ui::row(scan_card, ICON_WIFI_OFF, "No other networks found");
    ui::row_nav(scan_card, ICON_SYNC, "Scan again", start_scan);
}

bool wifi_scanning = false;

void start_scan() {
    if (!scan_card || wifi_scanning) return;
    wifi_scanning = true;
    lv_obj_clean(scan_card);
    ui::row(scan_card, ICON_SYNC, "Scanning...");
    hal::wifi_scan([](std::vector<hal::WifiNetwork> list) {
        wifi_scanning = false;
        if (scan_card) fill_scan(list);
    });
}

} // namespace

void settings_app::build_network(lv_obj_t* c) {
    events::bind(c, events::Event::StatusIcons, [] { os::refresh(); });  // connected / disconnected
    hal::WifiStatus st = hal::wifi_status();
    std::string sum = !settings::wifi()          ? "Off"
                      : network::connecting()    ? "Connecting to " + network::target() + "..."
                      : st.connected             ? st.ssid
                                                 : "Not connected";
    lv_obj_t* card = ui::card(c);
    ui::row_switch(card, ICON_WIFI, "Wi-Fi", settings::wifi(), [](bool on) {
        settings::set_int(settings::key::wifi, on);
        network::tick();  // disconnect now, or reconnect to the last network
        events::emit(events::Event::StatusIcons);  // also rebuilds this page
    }, sum.c_str());

    if (settings::wifi()) {
        if (st.connected) {
            card = ui::card(c, "Connected");
            ui::row_nav(card, network::signal_icon(st.rssi), st.ssid.c_str(), [ssid = st.ssid] {
                os::push(ssid.c_str(), [ssid](lv_obj_t* c) { wifi_details_page(c, ssid); });
            }, network::signal_name(st.rssi));
        }
        scan_card = ui::card(c, "Available networks");
        ui::on_event(scan_card, LV_EVENT_DELETE, [](lv_event_t*) { scan_card = nullptr; });
        start_scan();
    }

    card = ui::card(c, "More");
    size_t saved = network::saved().size();
    std::string saved_sum = saved == 0 ? "None" : saved == 1 ? "1 network" : std::to_string(saved) + " networks";
    ui::row_nav(card, ICON_WIFI, "Saved networks", [] { os::push("Saved networks", wifi_saved_page); }, saved_sum.c_str());
    ui::row_nav(card, ICON_LANGUAGE, "Web panel", [] { os::push("Web panel", settings_app::build_web); },
                "http://" HOSTNAME ".local");
}

// ---------- Web panel ----------

namespace {

lv_obj_t* web_message = nullptr;  // password page message, nullptr once it closes

void web_password_page(lv_obj_t* c) {
    lv_obj_set_style_pad_bottom(c, ui::KEYBOARD_H + 12, 0);
    lv_obj_t* field = ui::text_field(c, "New password");
    lv_textarea_set_password_mode(field, true);
    lv_obj_t* card = ui::card(c);
    ui::row_switch(card, ICON_VISIBILITY, "Show password", false,
                   [field](bool on) { lv_textarea_set_password_mode(field, !on); });
    web_message = ui::label(c, "The browser asks for it once. Any user name works.", theme::p().text_dim, FONT_BODY);
    ui::on_event(web_message, LV_EVENT_DELETE, [](lv_event_t*) { web_message = nullptr; });
    ui::keyboard(lv_obj_get_screen(c), field, [field] {
        std::string pw = lv_textarea_get_text(field);
        if (pw.size() < 6) {
            lv_label_set_text(web_message, "Use at least 6 characters");
            return;
        }
        web::set_password(pw);
        os::back();
    }, true);
}

} // namespace

void settings_app::build_web(lv_obj_t* c) {
    auto& p = theme::p();
    events::bind(c, events::Event::StatusIcons, [] { os::refresh(); });  // Wi-Fi came up: show the address
    bool on = settings::get_int(settings::key::web, 1);
    std::string url = web::url();
    lv_obj_t* card = ui::card(c);
    ui::row_switch(card, ICON_LANGUAGE, "Web panel", on, [](bool v) {
        settings::set_int(settings::key::web, v);
        os::refresh();
    }, !on ? "Off" : url.empty() ? "Connect to Wi-Fi to use it" : url.c_str());
    if (!on) return;

    if (!url.empty()) {
        card = ui::card(c, "Open on your phone");
        lv_obj_t* box = ui::box(card);
        lv_obj_set_size(box, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(box, 12, 0);
        lv_obj_set_style_pad_row(box, 8, 0);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t* qr = lv_qrcode_create(box);
        lv_qrcode_set_size(qr, 176);
        lv_qrcode_set_dark_color(qr, lv_color_black());
        lv_qrcode_set_light_color(qr, lv_color_white());
        lv_obj_set_style_border_color(qr, lv_color_white(), 0);  // quiet zone, so phones read it on dark cards
        lv_obj_set_style_border_width(qr, 10, 0);
        lv_qrcode_update(qr, url.c_str(), url.size());
        ui::label(box, "Scan with the camera, same Wi-Fi network", p.text_dim, FONT_SMALL);
        ui::row_value(card, ICON_PUBLIC, "Address", url.c_str());
        ui::row_value(card, ICON_LANGUAGE, "Name", "http://" HOSTNAME ".local");
    }

    card = ui::card(c, "Security");
    if (web::has_password()) {
        ui::row_nav(card, ICON_LOCK, "Change password", [] { os::push("Web panel password", web_password_page); });
        ui::row_nav(card, ICON_LOCK_OPEN, "Remove password", [] {
            ui::confirm("Remove the password?", "The web panel locks until you set a new one. Scripts with the API token keep working.", [] {
                web::set_password("");
                os::refresh();
            });
        });
    } else {
        ui::row_nav(card, ICON_LOCK, "Set a password", [] { os::push("Web panel password", web_password_page); },
                    "Needed: the panel stays locked until it has one");
    }

    card = ui::card(c, "For scripts and apps");
    std::string token = web::token();
    ui::row(card, ICON_CODE, "API token", token.c_str());
    ui::row_nav(card, ICON_SYNC, "Make a new token", [] {
        ui::confirm("Make a new token?", "Scripts using the old token stop working until you update them.", [] {
            web::new_token();
            os::refresh();
        });
    });
    lv_obj_t* hint = ui::label(c, "POST /api/notify with \"Authorization: Bearer <token>\" and "
                               "{\"title\":\"...\",\"body\":\"...\"} shows a notification.", p.text_dim, FONT_SMALL);
    lv_obj_set_width(hint, lv_pct(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
}

// ---------- Bluetooth ----------

namespace {

lv_obj_t* bt_scan_card = nullptr;  // nullptr once the page closes (scan results arrive later)
bool bt_scanning = false;

void start_bt_scan() {
    if (!bt_scan_card || bt_scanning) return;
    bt_scanning = true;
    lv_obj_clean(bt_scan_card);
    ui::row(bt_scan_card, ICON_SYNC, "Scanning...", "About 5 seconds");
    hal::ble_scan([](std::vector<hal::BleFound> list) {
        bt_scanning = false;
        if (!bt_scan_card) return;
        lv_obj_clean(bt_scan_card);
        for (const auto& d : list) {
            std::string sum = std::string(network::signal_name(d.rssi)) + "  \xE2\x80\xA2  " + d.address;
            ui::row(bt_scan_card, ICON_BLUETOOTH, d.name.empty() ? "Unnamed device" : d.name.c_str(), sum.c_str());
        }
        if (list.empty()) ui::row(bt_scan_card, ICON_BLUETOOTH, "No devices found");
        ui::row_nav(bt_scan_card, ICON_SYNC, "Scan again", start_bt_scan);
    });
}

} // namespace

void settings_app::build_devices(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c);
    ui::row_switch(card, ICON_BLUETOOTH, "Bluetooth", settings::bt(), [](bool on) {
        settings::set_int(settings::key::bt, on);
        events::emit(events::Event::StatusIcons);
        os::refresh();
    }, settings::bt() ? "Visible as \"" OS_NAME "\"" : "Off");
    if (!settings::bt()) return;

    card = ui::card(c, "Paired devices");
    auto devices = hal::bt_paired();
    if (devices.empty()) ui::row(card, ICON_DEVICES, "No devices yet");
    for (const auto& d : devices) {
        ui::row_nav(card, ICON_SMARTPHONE, d.name.c_str(), [d] {
            std::string text = d.name + " will need to pair again to use the remote.";
            ui::confirm(("Forget " + d.name + "?").c_str(), text.c_str(), [addr = d.address] {
                hal::bt_forget(addr);
                os::refresh();
            });
        }, d.connected ? "Connected" : "Paired");
    }

    bt_scan_card = ui::card(c, "Nearby devices");
    ui::on_event(bt_scan_card, LV_EVENT_DELETE, [](lv_event_t*) { bt_scan_card = nullptr; });
    ui::row_nav(bt_scan_card, ICON_SYNC, "Scan", start_bt_scan, "Bluetooth LE devices around TonyOS");

    // Phones don't list TonyOS in their own Bluetooth settings: it pairs from the remote page
    card = ui::card(c, "Connect a phone or computer");
    ui::row(card, ICON_SMARTPHONE, "Open the TonyOS remote page",
            "docs/remote.html: Chrome on Android or a computer, the Bluefy app on iPhone");
    ui::row(card, ICON_BLUETOOTH, "Tap Connect, choose \"" OS_NAME "\"", "The first time, type the code shown here");
    ui::row(card, ICON_DOWNLOAD, "Send files both ways", "Remote page: Files. Here: Files app > a file > Send via Bluetooth");
}

namespace {

// Schedule start / end row; opens the time picker
void dnd_time_row(lv_obj_t* card, const char* title, const char* key, int minutes) {
    std::string when = clocksvc::format(minutes / 60, minutes % 60);
    ui::row_nav(card, ICON_SCHEDULE, title, [title, key, minutes] {
        ui::time_picker(title, minutes / 60, minutes % 60, [key](int h, int m) {
            settings::set_int(key, h * 60 + m);
            events::emit(events::Event::StatusIcons);
            os::refresh();
        });
    }, when.c_str());
}

void notifications_page(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c);
    ui::row_switch(card, ICON_DO_NOT_DISTURB_ON, "Do Not Disturb", settings::dnd_manual(), [](bool on) {
        settings::set_int(settings::key::dnd, on);
        events::emit(events::Event::StatusIcons);
    }, "Hide pop-up banners");

    card = ui::card(c, "Schedule");
    ui::row_switch(card, ICON_SCHEDULE, "Turn on automatically", settings::dnd_sched(), [](bool on) {
        settings::set_int(settings::key::dnd_sched, on);
        events::emit(events::Event::StatusIcons);
    }, "Every day");
    dnd_time_row(card, "Starts", settings::key::dnd_from, settings::dnd_from());
    dnd_time_row(card, "Ends", settings::key::dnd_to, settings::dnd_to());

    card = ui::card(c, "Try it");
    ui::row_nav(card, ICON_CAMPAIGN, "Send test notification", [] {
        static int n = 0;
        const char* bodies[] = {"Your package is out for delivery.", "Living room is 24°C.",
                                "Front door was unlocked.", "New firmware is available."};
        const char* apps[] = {"Deliveries", "Sensors", "Security", "Updates"};
        const char* icons[] = {ICON_LOCAL_SHIPPING, ICON_THERMOSTAT, ICON_LOCK_OPEN, ICON_UPDATE};
        const uint32_t colors[] = {0xE0A43A, 0xE0803A, 0xD0548E, 0x3E9B5F};
        int i = n++ % 4;
        notify::post(apps[i], icons[i], colors[i], apps[i], bodies[i]);
    }, "Shows a banner at the top");
    ui::row_nav(card, ICON_CLEAR_ALL, "Clear all notifications", [] { notify::clear(); });
}

void display_page(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c, "Brightness");
    lv_obj_t* s = ui::slider(card, 5, 100, powersave::saved_brightness(),
                             [](int v) { os::set_brightness(v); });
    ui::on_event(s, LV_EVENT_RELEASED, [](lv_event_t* e) {  // save once, not on every slider step
        powersave::save_brightness(lv_slider_get_value(lv_event_get_target_obj(e)));
    });

    card = ui::card(c, "Sleep");
    ui::row_dropdown(card, ICON_MODE_NIGHT, "Screen timeout", TIMEOUT_OPTIONS, timeout_index(),
                     [](int i) { settings::set_int(settings::key::timeout, TIMEOUTS[i]); });

    card = ui::card(c, "Battery");
    ui::row_dropdown(card, ICON_BATTERY_ANDROID_3, "Battery saver", "Off\nAuto at 20%\nOn battery", powersave::mode(),
                     [](int i) {
        powersave::set_mode(i);
        os::power_settings_changed();
        lv_async_call([](void*) { os::refresh(); }, nullptr);  // "On now" line (not inside the dropdown's own event)
    });
    if (!devbattery::present()) {
        // No reading wire on GPIO 1: the board can't tell battery from USB by itself
        ui::row_switch(card, ICON_BATTERY_ANDROID_ALERT, "Running on battery",
                       settings::get_int(settings::key::batt_manual, 0) == 1, [](bool on) {
            settings::set_int(settings::key::batt_manual, on);
            os::power_settings_changed();
            lv_async_call([](void*) { os::refresh(); }, nullptr);
        }, "No battery reading wire: turn on when unplugged from USB, off on USB");
    }
    if (devbattery::present() && devbattery::charging() != -1) {
        ui::row_switch(card, ICON_POWER_SETTINGS_NEW, "Turn off when unplugged",
                       settings::get_int(settings::key::cable_only, 0) == 1, [](bool on) {
            settings::set_int(settings::key::cable_only, on);
            os::power_settings_changed();
        }, "Unplugging the cable turns it off after 10 s; plugging it in turns it on");
    }
    const char* battery_hint = !powersave::on_battery()
                                   ? "Inactive while charging or when no battery is detected"
                               : powersave::active()
                                   ? "On now: at most 50% brightness, sleeps after 30 s, screen off on dashboards, lower Wi-Fi power"
                                   : powersave::mode() == powersave::AUTO
                                   ? "Waiting for 20% (Auto mode)"
                                   : "Off: dashboards can keep the screen awake on battery";
    ui::row(card, ICON_BATTERY_ANDROID_BOLT, "While on battery", battery_hint);
    ui::row(card, ICON_WIFI_OFF, "Idle radios",
            "On battery: Wi-Fi turns off 3 min after the screen, Bluetooth after 3 min unused. "
            "Both come back by themselves when you wake the screen or open TonyX or Settings");

    card = ui::card(c, "More");
    ui::row_dropdown(card, ICON_SCREEN_ROTATION, "Rotation", "0°\n90°\n180°\n270°",
                     settings::get_int(settings::key::rotation, 0) / 90, [](int i) {
        settings::set_int(settings::key::rotation, i * 90);
        hal::set_rotation(i * 90);
    });
    ui::row_dropdown(card, ICON_FORMAT_SIZE, "Font size", "Small\nNormal\nLarge",
                     settings::get_int(settings::key::font_size, theme::FONT_SIZE_NORMAL), [](int i) {
        settings::set_int(settings::key::font_size, i);
        lv_async_call([](void*) { os::apply_theme(); }, nullptr);  // rebuilds every screen
    });
}

void sound_page(lv_obj_t* c) {
    if (!audio::available()) {
        ui::notice(c, ICON_MUSIC_NOTE, "Speaker output unavailable",
                   "This firmware is built for the relay-wired board. The speaker connector needs the speaker-board wiring selected before I2S can be enabled.",
                   0xFFB45C);
        return;
    }
    lv_obj_t* card = ui::card(c, "Speaker");
    ui::row_switch(card, ICON_MUSIC_NOTE, "System sounds", audio::enabled(), [](bool on) {
        audio::set_enabled(on);
        os::refresh();  // drops the saved Settings picture, so "Sound: On/Off" is current on back
    }, "Play a short sound when enabled");
    ui::row_nav(card, ICON_PLAY_ARROW, "Test speaker", [] { audio::test(); }, "Play a test tone");
    ui::row(card, ICON_INFO, "Output", "NS4168 I2S speaker");
}

// Selectable tile used by the theme and wallpaper pickers
lv_obj_t* choice(lv_obj_t* parent, int w, bool selected, std::function<void()> fn) {
    auto& p = theme::p();
    lv_obj_t* o = ui::box(parent);
    lv_obj_set_size(o, w, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(o, 8, 0);
    lv_obj_set_style_pad_row(o, 8, 0);
    lv_obj_set_style_radius(o, theme::RADIUS_M, 0);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_border_width(o, 2, 0);
    lv_obj_set_style_border_color(o, selected ? p.accent : p.surface, 0);
    lv_obj_set_style_bg_color(o, selected ? p.accent_container : p.surface3, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
    if (selected) {
        lv_obj_set_style_bg_color(o, p.accent_container, 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    }
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    ui::on_click(o, std::move(fn));
    return o;
}

lv_obj_t* choice_row(lv_obj_t* card) {
    lv_obj_t* r = ui::box(card);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(r, 4, 0);
    lv_obj_set_style_pad_row(r, 6, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    return r;
}

// Tiny phone-like preview of a light or dark screen
void theme_preview(lv_obj_t* parent, bool dark, bool split) {
    lv_color_t accent = theme::accent_color(settings::accent());
    lv_obj_t* box = ui::box(parent);
    lv_obj_set_size(box, 104, 64);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_clip_corner(box, true, 0);
    lv_obj_set_style_bg_color(box, lv_color_hex(dark ? 0x16181C : 0xF4F5F9), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    if (split) {  // Auto: half light, half dark
        lv_obj_set_style_bg_color(box, lv_color_hex(0xF4F5F9), 0);
        lv_obj_t* half = ui::box(box);
        lv_obj_set_size(half, 52, 64);
        lv_obj_align(half, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_bg_color(half, lv_color_hex(0x16181C), 0);
        lv_obj_set_style_bg_opa(half, LV_OPA_COVER, 0);
    }
    // Keep the preview geometric and line-free: the icon language is circular,
    // so three quiet circles communicate the style without another colored
    // rail appearing in Settings.
    const int xs[] = {16, 44, 72};
    const int ys[] = {18, 34, 46};
    const int sizes[] = {18, 14, 10};
    for (int i = 0; i < 3; i++) {
        lv_obj_t* dot = ui::box(box);
        lv_obj_set_size(dot, sizes[i], sizes[i]);
        lv_obj_set_pos(dot, xs[i], ys[i]);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, i == 0 ? accent : lv_color_hex(0x8A8F98), 0);
        lv_obj_set_style_bg_opa(dot, i == 0 ? LV_OPA_COVER : LV_OPA_50, 0);
    }
}

} // namespace

void settings_app::build_style(lv_obj_t* c) {
    auto& p = theme::p();

    // Light / Dark / Auto
    lv_obj_t* card = ui::card(c, "Theme");
    lv_obj_t* row = choice_row(card);
    struct Mode { const char* name; int mode; };
    const Mode modes[] = {{"Light", settings::THEME_LIGHT}, {"Dark", settings::THEME_DARK},
                          {"Auto", settings::THEME_AUTO}};
    for (const auto& m : modes) {
        int mode = m.mode;
        lv_obj_t* o = choice(row, 128, settings::theme_mode() == mode, [mode] {
            settings::set_int(settings::key::theme, mode);
            os::apply_theme();
        });
        theme_preview(o, mode == settings::THEME_DARK, mode == settings::THEME_AUTO);
        ui::label(o, m.name, p.text, FONT_LABEL);
    }
    if (settings::theme_mode() == settings::THEME_AUTO) {
        static char hint[48];
        lv_snprintf(hint, sizeof(hint), "Dark from %02d:00 to %02d:00", settings::NIGHT_START,
                    settings::NIGHT_END);
        ui::row(card, ICON_BRIGHTNESS_AUTO, "Auto", hint);
    }

    // App icon family. Orbital keeps the same authored drawings but adds a
    // crisp black circular contour inspired by the user's reference image.
    card = ui::card(c, "Icon style");
    row = choice_row(card);
    struct IconStyle { const char* name; int style; };
    const IconStyle icon_styles[] = {{"TonyOS Color", 0}, {"Orbital Circles", 1}};
    for (const auto& s : icon_styles) {
        int style = s.style;
        lv_obj_t* o = choice(row, 180, settings::icon_style() == style, [style] {
            settings::set_int(settings::key::icon_style, style);
            os::apply_theme();
        });
        lv_obj_t* sample = ui::icon_tile(o, ICON_APPS, 52,
                                         style == 1 ? lv_color_black() : p.accent_container,
                                         style == 1 ? lv_color_hex(0x9BEA35) : p.on_accent_container,
                                         FONT_ICON);
        if (style == 1) {
            lv_obj_set_style_outline_color(sample, p.text, 0);
            lv_obj_set_style_outline_width(sample, 2, 0);
            lv_obj_set_style_outline_pad(sample, 1, 0);
        }
        ui::label(o, s.name, p.text, FONT_LABEL);
    }

    // Wallpapers
    card = ui::card(c, "Wallpaper");
    row = choice_row(card);
    for (int i = 0; i < theme::wallpaper_count(); i++) {
        bool selected = i == settings::wallpaper();
        lv_obj_t* o = choice(row, 128, selected, [i] {
            settings::set_int(settings::key::wallpaper, i);
            os::apply_theme();
        });
        // Same three colors as the real wallpaper (the style keeps a pointer: static)
        static lv_grad_dsc_t grads[8];
        lv_grad_dsc_t& g = grads[i % 8];
        lv_color_t top, mid, bottom;
        theme::wallpaper_colors(i, top, mid, bottom);
        g.dir = LV_GRAD_DIR_VER;
        g.stops_count = 3;
        g.stops[0] = {top, LV_OPA_COVER, 0};
        g.stops[1] = {mid, LV_OPA_COVER, 128};
        g.stops[2] = {bottom, LV_OPA_COVER, 255};
        lv_obj_t* thumb = ui::box(o);
        lv_obj_set_size(thumb, 104, 72);
        lv_obj_set_style_radius(thumb, theme::RADIUS_M, 0);
        lv_obj_set_style_bg_color(thumb, top, 0);
        lv_obj_set_style_bg_grad(thumb, &g, 0);
        lv_obj_set_style_bg_opa(thumb, LV_OPA_COVER, 0);
        if (selected) {
            lv_obj_t* tick = ui::icon_tile(thumb, ICON_CHECK, 28, p.accent, p.on_accent, FONT_ICON_S);
            lv_obj_center(tick);
        }
        ui::label(o, theme::wallpaper_name(i), p.text, FONT_LABEL);
    }
    if (const lv_image_dsc_t* photo = media::wallpaper()) {
        bool selected = settings::wallpaper() == theme::WALLPAPER_PHOTO;
        lv_obj_t* o = choice(row, 128, selected, [] {
            settings::set_int(settings::key::wallpaper, theme::WALLPAPER_PHOTO);
            os::apply_theme();
        });
        lv_obj_t* thumb = lv_image_create(o);
        lv_image_set_src(thumb, photo);
        lv_image_set_scale(thumb, 256 * 104 / SCREEN_W);
        lv_image_set_inner_align(thumb, LV_IMAGE_ALIGN_CENTER);
        lv_obj_set_size(thumb, 104, 72);
        lv_obj_set_style_radius(thumb, 12, 0);
        lv_obj_set_style_clip_corner(thumb, true, 0);
        ui::label(o, "Photo", p.text, FONT_LABEL);
    }

    // Accent color
    card = ui::card(c, "Color");
    lv_obj_t* chips = ui::box(card);
    lv_obj_set_size(chips, lv_pct(100), 84);
    lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chips, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < theme::accent_count(); i++) {
        bool selected = i == settings::accent();
        lv_color_t col = theme::accent_color(i);
        lv_obj_t* chip = ui::icon_tile(chips, selected ? ICON_CHECK : "", 52, col, lv_color_white(),
                                         FONT_ICON);
        if (selected) {
            lv_obj_set_style_outline_color(chip, p.text, 0);
            lv_obj_set_style_outline_width(chip, 3, 0);
            lv_obj_set_style_outline_pad(chip, 3, 0);
        }
        lv_obj_add_flag(chip, LV_OBJ_FLAG_CLICKABLE);
        ui::on_click(chip, [i] {
            settings::set_int(settings::key::accent, i);
            os::apply_theme();
        });
    }
    ui::row_value(card, ICON_PALETTE, "Selected color", theme::accent_name(settings::accent()));
}

namespace {

// New PIN, then the same again to confirm
void choose_pin() {
    pinpad::open("New PIN", [](const std::string& first) -> std::string {
        pinpad::open("Confirm PIN", [first](const std::string& again) -> std::string {
            if (again != first) return "PINs don't match";
            settings::set_pin(first);
            os::refresh();
            return "";
        }, nullptr, (int)first.size());
        return "";
    });
}

// New pattern, then the same again to confirm
void choose_pattern() {
    pinpad::open("Draw a pattern", [](const std::string& first) -> std::string {
        pinpad::open("Draw it again", [first](const std::string& again) -> std::string {
            if (again != first) return "Patterns don't match";
            settings::set_pattern(first);
            os::refresh();
            return "";
        }, nullptr, 0, true);
        return "";
    }, nullptr, 0, true);
}

// Ask for the current PIN / pattern before `then`
void verify_pin(std::function<void()> then) {
    bool pattern = settings::lock_pattern();
    pinpad::open(pattern ? "Current pattern" : "Current PIN", [then, pattern](const std::string& digits) -> std::string {
        if (!settings::check_pin(digits)) return pattern ? "Wrong pattern" : "Wrong PIN";
        then();
        return "";
    }, nullptr, settings::pin_length(), pattern);
}

void lock_page(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c);
    ui::row_nav(card, ICON_LOCK, "Lock now", [] { os::show_lock(LV_SCR_LOAD_ANIM_FADE_IN); });
    ui::row_switch(card, ICON_TOUCH_APP, "Double-tap to lock", settings::double_tap_lock(), [](bool on) {
        settings::set_int(settings::key::dbl_lock, on);
    }, "Double-tap an empty spot on the home or lock screen to lock and turn the screen off");

    card = ui::card(c, "Screen lock");
    if (!settings::has_pin()) {
        ui::row_nav(card, ICON_PIN, "Set PIN", choose_pin, "4-6 digits to unlock");
        ui::row_nav(card, ICON_APPS, "Set pattern", choose_pattern, "Join 4 or more dots to unlock");
        return;
    }
    bool pattern = settings::lock_pattern();
    if (pattern) {
        ui::row_nav(card, ICON_APPS, "Change pattern", [] { verify_pin(choose_pattern); });
        ui::row_nav(card, ICON_PIN, "Use a PIN instead", [] { verify_pin(choose_pin); });
    } else {
        ui::row_nav(card, ICON_PIN, "Change PIN", [] { verify_pin(choose_pin); });
        ui::row_nav(card, ICON_APPS, "Use a pattern instead", [] { verify_pin(choose_pattern); });
    }
    ui::row_nav(card, ICON_LOCK_OPEN, pattern ? "Remove pattern" : "Remove PIN", [] {
        verify_pin([] {
            settings::set_pin("");
            os::refresh();
        });
    }, "Swipe to unlock");
}

void timezone_page(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c);
    int current = timeutil::zone_index();
    for (int i = 0; i < timeutil::zone_count(); i++) {
        const timeutil::Zone& z = timeutil::zone(i);
        ui::row_nav(card, i == current ? ICON_CHECK : ICON_PUBLIC, z.label, [i] {
            settings::set(settings::key::tz, timeutil::zone(i).id);
            timeutil::apply_zone();
            os::back();
        }, z.gmt);
    }
    // Start scrolled to the selected zone
    lv_obj_update_layout(c);
    lv_obj_scroll_to_view(lv_obj_get_child(card, current), LV_ANIM_OFF);
}

void datetime_page(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c, "Format");
    ui::row_switch(card, ICON_SCHEDULE, "Use 24-hour format", settings::h24(), [](bool on) {
        settings::set_int(settings::key::h24, on);
    }, "13:00");

    card = ui::card(c, "Time zone");
    const timeutil::Zone& z = timeutil::zone(timeutil::zone_index());
    std::string zs = std::string(z.label) + " (" + z.gmt + ")";
    ui::row_nav(card, ICON_PUBLIC, "Time zone", [] { os::push("Time zone", timezone_page); }, zs.c_str());
    ui::row_value(card, ICON_UPDATE, "Set time automatically", "Over Wi-Fi");
}

struct MemRows { lv_obj_t* a; lv_obj_t* b; lv_obj_t* c; };

void update_mem(MemRows* r) {
    hal::MemInfo m = hal::mem_info();
    if (m.psram_total) {
        lv_label_set_text(r->a, (bytes(m.psram_free) + " free of " + bytes(m.psram_total)).c_str());
        lv_label_set_text(r->b, ((os::memory_low ? "Low: " : "") + bytes(m.internal_free) + " free of " +
                                 bytes(m.internal_total)).c_str());
        lv_label_set_text(r->c, bytes(m.largest_block).c_str());
    } else {
        lv_label_set_text(r->a, (bytes(m.process_used) + " in use").c_str());
    }
}

} // namespace

void settings_app::build_storage(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c, "Internal storage");
    usage_row(card, ICON_STORAGE, "Flash (data)", hal::flash_info());
    ui::row_nav(card, ICON_CLEAR_ALL, "Clear cache", [] {
        ui::confirm("Clear cache?", "Decoded images and logs are removed. Settings stay.", [] {
            lv_image_cache_drop(nullptr);
            logs::clear();
            logs::add("os", "cache cleared");
            os::refresh();
        });
    }, "Images, logs");

    card = ui::card(c, "SD card");
    hal::StorageInfo sd = hal::sd_info();
    if (!sd.present) {
        ui::row(card, ICON_SD_CARD, "No SD card",
#ifdef TONYOS_SIM
                "Simulator: create the folder ~/TonyOS-SD");
#else
                "Insert a microSD card (FAT32)");
#endif
        return;
    }
    usage_row(card, ICON_SD_CARD, "microSD", sd);
    ui::row_nav(card, ICON_DELETE, "Format SD card", [] {
        ui::confirm("Format SD card?", "Everything on the card is erased: photos, files and the settings backup.", [] {
            static bool busy = false;
            if (busy) return;
            busy = true;
            notify::post("Storage", ICON_SD_CARD, 0x3E9B5F, "Formatting SD card...", "Don't remove the card.");
            logs::add("os", "SD card format started");
            hal::sd_format([](bool ok, std::string error) {
                busy = false;
                logs::add("os", "SD card format: %s", ok ? "done" : error.c_str());
                notify::post("Storage", ICON_SD_CARD, ok ? 0x3E9B5F : 0xE5484D,
                             ok ? "SD card formatted" : "Format failed", ok ? "The card is empty." : error);
                os::refresh();
            });
        });
    }, "Erase everything on the card");

    card = ui::card(c, "Backup");
    ui::row_nav(card, ICON_SETTINGS_BACKUP_RESTORE, "Back up settings", [] {
        bool ok = settings::backup();
        notify::post("Storage", ICON_SD_CARD, 0x3E9B5F, ok ? "Settings backed up" : "Backup failed",
                     ok ? settings::BACKUP_PATH : "Could not write to the SD card.");
    }, "Save to the SD card");
    if (hal::sd_exists(settings::BACKUP_PATH)) {
        ui::row_nav(card, ICON_RESTART_ALT, "Restore settings", [] {
            ui::confirm("Restore settings?", "Current settings will be replaced and " OS_NAME " will restart.", [] {
                if (settings::restore()) os::start();
            });
        }, "From the backup on the SD card");
    }
}

void settings_app::build_developer(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c, "Performance");
    ui::row_switch(card, ICON_SPEED, "Show FPS and CPU", settings::perf(), [](bool on) {
        settings::set_int(settings::key::perf, on);
        os::show_perf(on);
    }, "Overlay in the bottom-right corner");

    // Live memory numbers, refreshed every second while this page is open
    card = ui::card(c, "Memory");
    hal::MemInfo m = hal::mem_info();
    auto* rows = new MemRows{};
    if (m.psram_total) {
        rows->a = ui::row_value(card, ICON_MEMORY, "PSRAM", "");
        rows->b = ui::row_value(card, ICON_MEMORY, "Internal RAM", "");
        rows->c = ui::row_value(card, ICON_MONITORING, "Largest free block", "");
    } else {
        ui::row_value(card, ICON_MEMORY, "Board RAM", "Measured on the real device");
        rows->a = ui::row_value(card, ICON_MONITORING, "Simulator process", "");
    }
    update_mem(rows);
    lv_timer_t* t = lv_timer_create([](lv_timer_t* t) { update_mem((MemRows*)lv_timer_get_user_data(t)); },
                                    1000, rows);
    ui::on_event(card, LV_EVENT_DELETE, [t, rows](lv_event_t*) {
        lv_timer_delete(t);
        delete rows;
    });

    card = ui::card(c, "Tests");
    ui::row_nav(card, ICON_SPEED, "Performance test", [] {
        perf::run([](const perf::Result& r) {
            auto kb = [](uint32_t b) { return std::to_string(b / 1024) + " KB"; };
            bool fps_ok = r.fps >= perf::TARGET_FPS;
            bool ram_known = r.internal_min > 0;
            bool ram_ok = r.internal_min >= perf::TARGET_INTERNAL_FREE;
            std::string text = "Swiping: " + std::to_string(r.fps) + " FPS at " + std::to_string(r.rotation) + "\xC2\xB0 " +
                               (fps_ok ? "(OK, target 30)" : "(below the 30 FPS target)") + "\n";
            if (ram_known) {
                text += "Internal RAM, lowest free: " + kb(r.internal_min) + (ram_ok ? " (OK, target 40 KB)" : " (below 40 KB!)") +
                        "\nLowest since boot: " + kb(r.internal_min_boot) + "\nPSRAM, lowest free: " + kb(r.psram_min) + "\n";
            } else {
                text += "RAM can only be measured on the board.\n";
            }
            text += std::string("Wi-Fi ") + (r.wifi ? "connected" : "off") + ", Bluetooth " + (r.bt ? "on" : "off") +
                    (r.wifi && r.bt ? "" : "\nTurn both on for the real measurement.");
            ui::confirm("Performance test", text.c_str(), [] {});
        });
    }, "10 s of swiping: FPS and free RAM");
    ui::row_nav(card, ICON_TOUCH_APP, "Touch test", dev_tests::touch, "Check every corner responds");
    ui::row_nav(card, ICON_DISPLAY_SETTINGS, "Screen test", dev_tests::screen, "Solid colors to spot dead pixels");
    ui::row_nav(card, ICON_CODE, "Logs", [] { os::push("Logs", dev_tests::build_logs); },
                "Recent system messages");
}

namespace {

void system_page(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c);
    ui::row_nav(card, ICON_SYSTEM_UPDATE, "System update", [] { os::push("System update", settings_app::build_updates); },
                "Version " OS_VERSION);
    ui::row_nav(card, ICON_DEVELOPER_MODE, "Developer options", [] { os::push("Developer options", settings_app::build_developer); },
                "FPS, memory monitor, tests");

    card = ui::card(c, "Reset");
    ui::row_nav(card, ICON_POWER_SETTINGS_NEW, "Power off", [] {
        ui::confirm("Power off?", "To turn it on again, plug in the charger or press the battery button.", [] {
            logs::add("power", "powered off from Settings");
            hal::power_off();
        });
    });
    ui::row_nav(card, ICON_RESTART_ALT, "Restart", [] {
        ui::confirm("Restart?", OS_NAME " will restart now.", [] { os::start(); });
    });
    ui::row_nav(card, ICON_DELETE, "Factory reset", [] {
        ui::confirm("Erase all settings?", "All settings will be reset and " OS_NAME " will restart.", [] {
            settings::factory_reset();
            os::start();
        });
    });
}

} // namespace

void settings_app::build_about(lv_obj_t* c) {
    auto& p = theme::p();

    // Big header card
    lv_obj_t* hero = ui::card(c);
    lv_obj_set_style_pad_all(hero, 20, 0);
    lv_obj_set_style_pad_column(hero, 18, 0);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(hero, p.accent_container, 0);
    lv_image_set_src(lv_image_create(hero), &logo_64);
    lv_obj_t* texts = ui::box(hero);
    lv_obj_set_size(texts, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(texts, 4, 0);
    ui::label(texts, OS_NAME, p.on_accent_container, FONT_DISPLAY);
    ui::label(texts, "Version " OS_VERSION, p.on_accent_container, FONT_BODY);

    lv_obj_t* card = ui::card(c, "Software");
    ui::row_value(card, ICON_INFO, "Build date", __DATE__);
    static char lvgl_ver[24];
    lv_snprintf(lvgl_ver, sizeof(lvgl_ver), "LVGL %d.%d.%d", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
                LVGL_VERSION_PATCH);
    ui::row_value(card, ICON_CODE, "Graphics", lvgl_ver);

    card = ui::card(c, "Hardware");
    ui::row_value(card, ICON_MEMORY, "Platform", hal::platform_name());
    ui::row_value(card, ICON_DISPLAY_SETTINGS, "Display", "480 x 480");
    hal::MemInfo m = hal::mem_info();
    std::string mem = m.psram_total ? bytes(m.psram_total) + " PSRAM" : "8 MB PSRAM (on the board)";
    ui::row_value(card, ICON_MEMORY, "Memory", mem.c_str());
    if (devbattery::present()) {
        char batt[64];
        int chg = devbattery::charging();
        int mv = devbattery::millivolts();
        snprintf(batt, sizeof(batt), "%d%% \xC2\xB7 %d.%02d V%s", devbattery::percent(), mv / 1000,
                 mv % 1000 / 10, chg == 1 ? " \xC2\xB7 Charging" : "");
        ui::row_value(card, devbattery::icon(), "Battery", batt);
    }
}

void settings_app::build_updates(lv_obj_t* c) {
    auto& p = theme::p();

    // Status card
    lv_obj_t* hero = ui::card(c);
    lv_obj_set_style_pad_all(hero, 20, 0);
    lv_obj_set_style_pad_row(hero, 6, 0);
    lv_obj_set_style_bg_color(hero, p.accent_container, 0);
    lv_obj_t* ic = ui::icon_tile(hero, ICON_SYSTEM_UPDATE, 56, p.accent, p.on_accent, FONT_ICON_L);
    lv_obj_set_style_margin_bottom(ic, 6, 0);
    ui::label(hero, OS_NAME " " OS_VERSION, p.on_accent_container, FONT_HEADLINE);

    struct State {
        lv_obj_t* hero;
        lv_obj_t* icon;
        lv_obj_t* title;
        lv_obj_t* status;
        lv_obj_t* notes;
        lv_obj_t* btn_label;
        bool alive = true;
        bool checking = false;
        bool available = false;
        update::Release release;
    };
    auto st = std::make_shared<State>();
    st->hero = hero;
    st->icon = ic;
    st->title = lv_obj_get_child(hero, -1);
    // Problems (no token, offline, server error) get the amber warning look,
    // not the accent "hero" look that good news uses
    auto set_problem = [](State& s, bool problem) {
        auto& p = theme::p();
        lv_color_t amber = lv_color_hex(0xFFB020);
        lv_color_t bg = problem ? lv_color_mix(amber, p.surface, p.dark ? 40 : 30) : p.accent_container;
        lv_color_t fg = problem ? p.text : p.on_accent_container;
        lv_obj_set_style_bg_color(s.hero, bg, 0);
        lv_obj_set_style_border_color(s.hero, problem ? amber : p.outline, 0);
        lv_obj_set_style_bg_color(s.icon, problem ? amber : p.accent, 0);
        lv_label_set_text(lv_obj_get_child(s.icon, 0), problem ? ICON_WARNING : ICON_SYSTEM_UPDATE);
        lv_obj_set_style_text_font(lv_obj_get_child(s.icon, 0), problem ? FONT_ICON : FONT_ICON_L, 0);
        lv_obj_set_style_text_color(s.title, fg, 0);
        lv_obj_set_style_text_color(s.status, problem ? p.text_dim : fg, 0);
        lv_obj_set_style_text_color(s.notes, fg, 0);
    };
    st->status = ui::label(hero, "Updates come from " UPDATE_REPO " (" OTA_MANIFEST ").",
                           p.on_accent_container, FONT_BODY);
    lv_obj_set_width(st->status, lv_pct(100));
    lv_label_set_long_mode(st->status, LV_LABEL_LONG_WRAP);
    st->notes = ui::label(hero, "", p.on_accent_container, FONT_SMALL);
    lv_obj_set_width(st->notes, lv_pct(100));
    lv_label_set_long_mode(st->notes, LV_LABEL_LONG_WRAP);
    lv_obj_add_flag(st->notes, LV_OBJ_FLAG_HIDDEN);
    ui::on_event(hero, LV_EVENT_DELETE, [st](lv_event_t*) { st->alive = false; });

    lv_obj_t* btn = ui::button(c, "Check for updates", p.accent, [st, set_problem] {
        if (st->available) {
            std::string text = "Download and install " OS_NAME " " + st->release.version +
                               "? The device restarts when it's done. If the new version doesn't start, "
                               "the current one comes back.";
            ui::confirm("Install update?", text.c_str(), [r = st->release] { update::install_release(r); });
            return;
        }
        if (st->checking) return;
        st->checking = true;
        lv_label_set_text(st->status, "Checking GitHub...");
        lv_label_set_text(st->btn_label, "Checking...");
        update::check([st, set_problem](update::Status s, const update::Release& r) {
            if (!st->alive) return;  // page was closed meanwhile
            st->checking = false;
            lv_label_set_text(st->btn_label, "Check again");
            set_problem(*st, s == update::Status::NeedsToken || s == update::Status::Offline ||
                                 s == update::Status::Error);
            switch (s) {
            case update::Status::UpToDate:
                lv_label_set_text(st->status, "You're up to date.");
                break;
            case update::Status::Available:
                st->available = true;
                st->release = r;
                lv_label_set_text_fmt(st->status, "Version %s is available.", r.version.c_str());
                lv_label_set_text(st->btn_label, "Download and install");
                if (!r.notes.empty()) {
                    lv_label_set_text(st->notes, r.notes.c_str());
                    lv_obj_remove_flag(st->notes, LV_OBJ_FLAG_HIDDEN);
                }
                break;
            case update::Status::NoReleases:
                lv_label_set_text(st->status, "No update published yet (" OTA_MANIFEST " is missing).");
                break;
            case update::Status::NeedsToken:
                lv_label_set_text(st->status, "Can't check for updates yet. Add a read-only GitHub token in the "
                                              "web panel (System > Updates).");
                break;
            case update::Status::Offline:
                lv_label_set_text(st->status, "Can't reach GitHub. Check the Wi-Fi connection.");
                break;
            case update::Status::Error:
                lv_label_set_text(st->status, "The update server returned an unexpected answer. Try again later.");
                break;
            }
        });
    });
    lv_obj_set_style_margin_top(btn, 6, 0);
    st->btn_label = lv_obj_get_child(btn, 0);

    lv_obj_t* card = ui::card(c, "Options");
    ui::row_switch(card, ICON_SYNC, "Check automatically", settings::auto_update(), [](bool on) {
        settings::set_int(settings::key::auto_update, on);
    }, "At startup, when Wi-Fi is on");

    card = ui::card(c, "Offline update");
    bool packed = hal::sd_exists(update::SD_FILE_GZ);
    if (packed || hal::sd_exists(update::SD_FILE)) {
        ui::row_nav(card, ICON_SD_CARD, "Install from SD card", [packed] {
            // Written to the other slot while it's read (the whole image didn't fit in
            // memory) and checked before it's used: a wrong file changes nothing
            std::string text = std::string("Install ") + (packed ? "tonyos.bin.gz" : "tonyos.bin") +
                               " from the SD card (now " OS_VERSION ")? The device restarts when it's done. "
                               "If the new version doesn't start, the current one comes back.";
            ui::confirm("Install from SD card?", text.c_str(), [] { update::install_sd(); });
        }, packed ? "Found tonyos.bin.gz" : "Found tonyos.bin");
    } else {
        ui::row(card, ICON_SD_CARD, "Install from SD card", "Put tonyos.bin.gz (or .bin) in TonyOS/update/");
    }
}

void settings_app::build(lv_obj_t* c) {
    auto& p = theme::p();
    // Device card: the logo, the name and the version (opens About)
    lv_obj_t* card = ui::card(c);
    lv_obj_t* dev = ui::box(card);
    lv_obj_set_size(dev, lv_pct(100), 84);
    lv_obj_set_style_pad_hor(dev, 14, 0);
    lv_obj_set_style_pad_column(dev, 14, 0);
    lv_obj_set_flex_flow(dev, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dev, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(dev, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(dev, p.surface2, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(dev, LV_OPA_COVER, LV_STATE_PRESSED);
    ui::clip_card_while_pressed(dev);
    lv_obj_t* badge = ui::box(dev);
    lv_obj_set_size(badge, 56, 56);
    lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(badge, lv_color_hex(0x05080F), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(badge, p.accent, 0);  // accent ring: the device, not a row
    lv_obj_set_style_border_opa(badge, LV_OPA_70, 0);
    lv_obj_set_style_border_width(badge, 2, 0);
    lv_obj_t* logo = lv_image_create(badge);
    lv_image_set_src(logo, &logo_64);
    lv_image_set_scale(logo, 256 * 44 / 64);
    lv_obj_center(logo);
    lv_obj_t* names = ui::box(dev);
    lv_obj_set_size(names, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(names, 1);
    lv_obj_set_flex_flow(names, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(names, 2, 0);
    lv_obj_t* tag = ui::label(names, "TONYOS // DEVICE", p.accent, FONT_SMALL);
    lv_obj_set_style_text_letter_space(tag, 1, 0);
    ui::label(names, hal::platform_name(), p.text, FONT_TITLE);
    std::string sub = std::string("Version ") + OS_VERSION;
    ui::label(names, sub.c_str(), p.text_dim, FONT_SMALL);
    lv_obj_t* more = ui::label(dev, ICON_CHEVRON_RIGHT, p.text_dim, FONT_ICON_S);
    lv_obj_set_style_text_opa(more, LV_OPA_70, 0);
    ui::on_click(dev, [] { os::push("About device", settings_app::build_about); });

    card = ui::card(c, "Connections");
    hal::WifiStatus wifi = hal::wifi_status();
    std::string net = !settings::wifi() ? "Wi-Fi off" : wifi.connected ? wifi.ssid : "Not connected";
    ui::row_nav(card, ICON_WIFI, "Network & internet", [] { os::push("Network & internet", settings_app::build_network); },
                net.c_str());
    ui::row_nav(card, ICON_DEVICES, "Connected devices", [] { os::push("Connected devices", settings_app::build_devices); },
                "Bluetooth");
    ui::row_nav(card, ICON_MUSIC_NOTE, "Sound", [] { os::push("Sound", sound_page); },
                audio::available() ? (audio::enabled() ? "On" : "Off") : "Speaker path unavailable");

    card = ui::card(c, "Device");
    ui::row_nav(card, ICON_APPS, "Apps", [] { os::push("Apps", apps::build_list); },
                "Installed apps, force stop, uninstall");
    ui::row_nav(card, ICON_NOTIFICATIONS, "Notifications", [] { os::push("Notifications", notifications_page); },
                "Do Not Disturb, test");
    ui::row_nav(card, ICON_DISPLAY_SETTINGS, "Display", [] { os::push("Display", display_page); },
                "Brightness, sleep, rotation");
    ui::row_nav(card, ICON_PALETTE, "Wallpaper & style", [] { os::push("Wallpaper & style", settings_app::build_style); },
                "Light, dark, wallpaper, colors");
    ui::row_nav(card, ICON_LOCK, "Security", [] { os::push("Security", lock_page); },
                !settings::has_pin() ? "Swipe to unlock" : settings::lock_pattern() ? "Pattern on" : "PIN on");
    std::string storage = std::to_string((int)(hal::flash_info().used * 100 / DATA_PARTITION_SIZE)) +
                          "% used" + (hal::sd_present() ? "  \xE2\x80\xA2  SD card" : "");
    ui::row_nav(card, ICON_SD_CARD, "Storage", [] { os::push("Storage", settings_app::build_storage); },
                storage.c_str());

    card = ui::card(c, "System");
    ui::row_nav(card, ICON_SCHEDULE, "Date & time", [] { os::push("Date & time", datetime_page); },
                timeutil::zone(timeutil::zone_index()).label);
    ui::row_nav(card, ICON_SETTINGS, "System", [] { os::push("System", system_page); },
                "Updates, developer options, reset");
    ui::row_nav(card, ICON_INFO, "About device", [] { os::push("About device", settings_app::build_about); },
                OS_NAME " " OS_VERSION);
}

void settings_app::open_page(const std::string& page) {
    if (!apps::open_named("Settings")) return;
    if (page == "network") os::push("Network & internet", build_network);
    else if (page == "bluetooth") os::push("Connected devices", build_devices);
}
