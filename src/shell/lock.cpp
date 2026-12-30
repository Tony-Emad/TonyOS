#include "shell/apps.h"
#include "config.h"
#include "core/events.h"
#include "core/notify.h"
#include "core/quotes.h"
#include <ctime>
#include "shell/os.h"
#include "shell/pinpad.h"
#include "core/settings.h"
#include "shell/shade.h"
#include "ui/theme.h"
#include "core/timeutil.h"
#include "ui/ui.h"

#include <string>

namespace {

constexpr int SIDE = 28;
constexpr int CHIP_Y = ui::STATUS_H + 10;
constexpr int CLOCK_Y = CHIP_Y + 36;
constexpr int DATE_Y = CLOCK_Y + 116;
constexpr int NOTIF_Y = DATE_Y + 46;

struct LockUi {
    lv_obj_t* clock;
    lv_obj_t* ampm;  // 12-hour time: small, beside the digits
    lv_obj_t* date;
    lv_obj_t* notifs;
    lv_timer_t* timer;
};

lv_obj_t* content = nullptr;  // clock, date, cards (the entry animation moves them)
size_t max_cards = 2;  // 1 when today's quote is shown (room on screen)

// Swipe right to left: the lock screen follows the finger and the PIN screen
// (or home, without a PIN) comes in from the right (os::unlock_drag_begin)
lv_point_t press{};
int32_t last_x = 0;
uint32_t last_t = 0;
int32_t speed = 0;      // px per 100 ms, leftwards positive
bool dragging = false;  // the slide follows the finger

void unlock() { os::show_home(LV_SCR_LOAD_ANIM_MOVE_LEFT); }  // the PIN screen first, if there is a PIN

void bob(void* obj, int32_t v) { lv_obj_set_style_translate_x((lv_obj_t*)obj, v, 0); }

void update_time(LockUi* u) {
    lv_label_set_text(u->clock, timeutil::clock_digits().c_str());
    std::string a = timeutil::ampm();
    lv_label_set_text(u->ampm, a.c_str());
    if (a.empty()) lv_obj_add_flag(u->ampm, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(u->ampm, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(u->date, timeutil::date_long().c_str());
}

// One compact notification card: [icon] title / app · time
void notif_card(lv_obj_t* parent, const notify::Item& n) {
    auto& p = theme::p();
    lv_obj_t* card = ui::box(parent);
    lv_obj_set_size(card, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(card, 9, 0);
    lv_obj_set_style_pad_column(card, 12, 0);
    ui::glass(card, theme::RADIUS_L);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(card, LV_OBJ_FLAG_EVENT_BUBBLE);  // a tap opens the shade (the list's handler)

    if (const AppInfo* app = apps::find(n.app)) apps::icon(card, *app, 36);
    else ui::icon_tile(card, n.icon, 36, lv_color_hex(n.color), lv_color_white(), FONT_ICON_S);

    lv_obj_t* texts = ui::box(card);
    lv_obj_set_height(texts, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(texts, 1);
    lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(texts, 1, 0);
    lv_obj_t* t = ui::label(texts, n.title.c_str(), p.on_glass, FONT_TITLE_S);
    lv_obj_set_width(t, lv_pct(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    std::string meta = n.app + "  \xE2\x80\xA2  " + timeutil::ago(n.time);
    lv_obj_t* m = ui::label(texts, meta.c_str(), p.on_glass_dim, FONT_SMALL);
    lv_obj_set_width(m, lv_pct(100));
    lv_label_set_long_mode(m, LV_LABEL_LONG_DOT);
}

// The two newest notifications as cards, then a "+N more" pill for the rest.
// Tap anywhere on them to open the shade.
void fill_notifs(lv_obj_t* list) {
    auto& p = theme::p();
    lv_obj_clean(list);
    const auto& items = notify::items();
    if (items.empty()) {
        lv_obj_add_flag(list, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(list, LV_OBJ_FLAG_HIDDEN);
    size_t shown = LV_MIN(items.size(), max_cards);
    for (size_t i = 0; i < shown; i++) notif_card(list, items[i]);
    if (items.size() > shown) {
        std::string more = "+" + std::to_string(items.size() - shown) + " more";
        lv_obj_t* pill = ui::box(list);
        lv_obj_set_size(pill, LV_SIZE_CONTENT, 26);
        lv_obj_set_style_pad_hor(pill, 12, 0);
        ui::glass(pill, LV_RADIUS_CIRCLE);
        lv_obj_add_flag(pill, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_center(ui::label(pill, more.c_str(), p.on_glass, FONT_SMALL));
    }
}

} // namespace

lv_obj_t* lock::create_screen() {
    auto& p = theme::p();
    auto* u = new LockUi{};
    dragging = false;

    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    ui::wallpaper(scr);

    // Everything a swipe up moves; the wallpaper stays put (cheap to redraw)
    content = ui::box(scr);
    lv_obj_set_size(content, SCREEN_W, SCREEN_H);
    lv_obj_add_flag(content, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(content, LV_OBJ_FLAG_GESTURE_BUBBLE);
    ui::on_event(content, LV_EVENT_DELETE, [](lv_event_t* e) {
        if (content == lv_event_get_target_obj(e)) content = nullptr;
    });

    // Lock state pill: the brand mark and whether a PIN protects the device
    bool pin = settings::has_pin();
    lv_obj_t* chip = ui::box(content);
    lv_obj_set_size(chip, LV_SIZE_CONTENT, 26);
    lv_obj_set_style_pad_hor(chip, 12, 0);
    lv_obj_set_style_pad_column(chip, 6, 0);
    ui::glass(chip, LV_RADIUS_CIRCLE);
    lv_obj_set_flex_flow(chip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chip, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(chip, LV_ALIGN_TOP_MID, 0, CHIP_Y);
    ui::label(chip, pin ? ICON_LOCK : ICON_LOCK_OPEN, p.on_glass, FONT_ICON_S);
    lv_obj_t* mark = ui::label(chip, pin ? "TONYOS // SECURE" : "TONYOS", p.on_glass, FONT_SMALL);
    lv_obj_set_style_text_letter_space(mark, 2, 0);

    // One big clock, the date under it
    lv_obj_t* clock_row = ui::box(content);  // digits + AM / PM, centered together
    lv_obj_set_size(clock_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(clock_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clock_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(clock_row, 8, 0);
    lv_obj_align(clock_row, LV_ALIGN_TOP_MID, 0, CLOCK_Y);
    u->clock = ui::label(clock_row, "", p.on_wall, FONT_CLOCK);
    u->ampm = ui::label(clock_row, "", p.on_wall_dim, FONT_TITLE_S);
    lv_obj_set_style_pad_bottom(u->ampm, 24, 0);  // near the digits' baseline
    u->date = ui::label(content, "", p.on_wall_dim, FONT_TITLE_S);
    lv_obj_set_style_text_letter_space(u->date, 1, 0);
    lv_obj_align(u->date, LV_ALIGN_TOP_MID, 0, DATE_Y);

    // Under the date: today's quote (Quotes app, at most two lines), then the
    // notifications: the newest as cards, "+N more" for the rest
    lv_obj_t* stack = ui::box(content);
    lv_obj_set_size(stack, SCREEN_W - 2 * SIDE, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(stack, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(stack, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(stack, 12, 0);
    lv_obj_add_flag(stack, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(stack, LV_OBJ_FLAG_GESTURE_BUBBLE);
    max_cards = 2;
    if (quotes::on_lock()) {
        quotes::reload();
        const auto& all = quotes::all();
        if (!all.empty()) {
            const auto& q = all[quotes::today()];
            std::string t = "\xE2\x80\x9C" + q.text + "\xE2\x80\x9D";
            if (!q.author.empty()) t += "  \xE2\x80\x94 " + q.author;
            lv_obj_t* ql = ui::label(stack, t.c_str(), p.on_wall, FONT_BODY);
            lv_obj_set_width(ql, lv_pct(100));
            lv_obj_set_style_text_align(ql, LV_TEXT_ALIGN_CENTER, 0);
            lv_label_set_long_mode(ql, LV_LABEL_LONG_DOT);
            lv_obj_set_style_max_height(ql, 2 * lv_font_get_line_height(FONT_BODY) + 2, 0);
            lv_obj_add_flag(ql, LV_OBJ_FLAG_EVENT_BUBBLE);
            lv_obj_add_flag(ql, LV_OBJ_FLAG_GESTURE_BUBBLE);
            max_cards = 1;
        }
    }
    lv_obj_align(stack, LV_ALIGN_TOP_MID, 0, max_cards == 1 ? NOTIF_Y - 14 : NOTIF_Y);  // a quote: a bit higher
    u->notifs = ui::box(stack);
    lv_obj_set_size(u->notifs, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(u->notifs, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(u->notifs, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(u->notifs, 8, 0);
    lv_obj_add_flag(u->notifs, LV_OBJ_FLAG_CLICKABLE);
    ui::on_click(u->notifs, [] { shade::open(); });
    fill_notifs(u->notifs);
    lv_obj_t* notifs = u->notifs;
    events::bind(notifs, events::Event::Notifications, [notifs] { fill_notifs(notifs); });

    // Unlock hint: a bobbing arrow over one line of text (tap works too)
    lv_obj_t* hint_box = ui::box(content);
    lv_obj_set_size(hint_box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hint_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(hint_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(hint_box, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_add_flag(hint_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(hint_box, 20);
    lv_obj_t* arrow = ui::label(hint_box, ICON_ARROW_BACK, p.on_wall, FONT_ICON);
    ui::label(hint_box, !pin ? "Swipe left to unlock" : settings::lock_pattern() ? "Swipe left to draw pattern" : "Swipe left to enter PIN", p.on_wall_dim, FONT_SMALL);
    ui::on_click(hint_box, unlock);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, arrow);
    lv_anim_set_exec_cb(&a, bob);
    lv_anim_set_values(&a, 0, -10);
    lv_anim_set_duration(&a, 900);
    lv_anim_set_playback_duration(&a, 900);
    lv_anim_set_repeat_delay(&a, 600);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);

    // Right to left: the slide follows the finger; a third of the way or a
    // flick goes on, else it springs back. Swipe down: notification shade.
    ui::on_event(scr, LV_EVENT_PRESSED, [](lv_event_t*) {
        lv_indev_get_point(lv_indev_active(), &press);
        last_x = press.x;
        last_t = lv_tick_get();
        speed = 0;
        dragging = false;
    });
    ui::on_event(scr, LV_EVENT_PRESSING, [](lv_event_t*) {
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        uint32_t dt = lv_tick_elaps(last_t);
        if (dt >= 16) {
            speed = (last_x - pt.x) * 100 / (int32_t)dt;
            last_x = pt.x;
            last_t = lv_tick_get();
        }
        int32_t dx = press.x - pt.x, dy = pt.y - press.y;
        if (!dragging) {
            if (dx < 12 || dx < LV_ABS(dy)) return;
            dragging = os::unlock_drag_begin();
            if (!dragging) return;
        }
        os::drag_move(dx);
    });
    auto release = [](lv_event_t*) {
        if (!dragging) return;
        dragging = false;
        lv_point_t pt;
        lv_indev_get_point(lv_indev_active(), &pt);
        os::drag_end(press.x - pt.x > SCREEN_W / 3 || speed > 60);
    };
    ui::on_event(scr, LV_EVENT_RELEASED, release);
    ui::on_event(scr, LV_EVENT_PRESS_LOST, release);
    ui::on_event(scr, LV_EVENT_GESTURE, [](lv_event_t*) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        if (dir == LV_DIR_LEFT && !dragging) unlock();
        else if (dir == LV_DIR_BOTTOM && !dragging) shade::open();
    });

    update_time(u);
    u->timer = lv_timer_create([](lv_timer_t* t) { update_time((LockUi*)lv_timer_get_user_data(t)); },
                               1000, u);
    ui::on_event(scr, LV_EVENT_DELETE, [u](lv_event_t*) {
        lv_timer_delete(u->timer);
        delete u;
    });

    // Double-tap an empty spot: screen off (Settings > Lock screen)
    ui::on_double_tap(scr, [] { if (settings::double_tap_lock()) os::sleep_now(); });

    // Arrives with a short rise (only the content: the wallpaper stays)
    ui::anim_translate_y(content, 16, 0, theme::ANIM_NORMAL + 60);

    return scr;
}
