// Quotes: today's quote and motivation word, browse, favourites. The lists
// live in core/quotes (built in, or TonyOS/quotes.txt / words.txt on the SD card).
#include "apps/apps.h"
#include "core/quotes.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <string>

namespace {

const char* const DASH = "\xE2\x80\x94";

struct Pane {  // one browsable card: the quote or the word
    bool word;
    int at = 0;  // index in its list
    lv_obj_t* caption;
    lv_obj_t* text;
    lv_obj_t* sub;   // author or meaning
    lv_obj_t* star;
};

struct QuotesUi {
    Pane quote{false}, word{true};
    lv_obj_t* favs = nullptr;  // favourites card
};

const std::vector<quotes::Item>& items(const Pane& p) { return p.word ? quotes::words() : quotes::all(); }
int today(const Pane& p) { return p.word ? quotes::word_today() : quotes::today(); }

void fill_favs(QuotesUi* u);

void paint(Pane& pn) {
    auto& p = theme::p();
    const auto& list = items(pn);
    if (list.empty()) return;
    const auto& it = list[pn.at];
    int n = (int)list.size();
    std::string cap = pn.at == today(pn) ? (pn.word ? "WORD OF THE DAY" : "QUOTE OF THE DAY")
                                         : std::string(pn.word ? "WORD " : "QUOTE ") + std::to_string(pn.at + 1) +
                                               " OF " + std::to_string(n);
    lv_label_set_text(pn.caption, cap.c_str());
    if (pn.word) {
        lv_label_set_text(pn.text, it.text.c_str());
        lv_label_set_text(pn.sub, it.author.c_str());
    } else {
        std::string t = "\xE2\x80\x9C" + it.text + "\xE2\x80\x9D";  // curly quotes
        lv_label_set_text(pn.text, t.c_str());
        lv_label_set_text(pn.sub, it.author.empty() ? "" : (std::string(DASH) + " " + it.author).c_str());
    }
    bool f = quotes::fav(it);
    lv_obj_set_style_text_color(pn.star, f ? lv_color_hex(0xFFB800) : p.text_dim, 0);
}

void step(Pane& pn, int by) {
    int n = (int)items(pn).size();
    if (n == 0) return;
    pn.at = ((pn.at + by) % n + n) % n;
    paint(pn);
    lv_obj_t* moved = lv_obj_get_parent(pn.text);
    ui::anim_fade(moved, LV_OPA_40, LV_OPA_COVER, theme::ANIM_FAST);
}

lv_obj_t* round_button(lv_obj_t* parent, const char* icon, std::function<void()> fn) {
    auto& p = theme::p();
    lv_obj_t* b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, 44, 44);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, p.surface3, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_60, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_t* l = ui::label(b, icon, p.text, FONT_ICON);
    lv_obj_center(l);
    ui::on_click(b, std::move(fn));
    return b;
}

// Caption, big text, author / meaning, then  <  star  >  today
void build_pane(lv_obj_t* c, QuotesUi* u, Pane& pn) {
    auto& p = theme::p();
    pn.at = today(pn);
    lv_obj_t* card = ui::card(c);
    lv_obj_set_style_pad_all(card, 18, 0);
    lv_obj_set_style_pad_row(card, 8, 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_GESTURE_BUBBLE);  // swipes browse, they don't go back
    pn.caption = ui::label(card, "", p.accent, FONT_SMALL);
    lv_obj_set_style_text_letter_space(pn.caption, 1, 0);
    pn.text = ui::label(card, "", p.text, pn.word ? FONT_HEADLINE : FONT_TITLE_S);
    lv_obj_set_width(pn.text, lv_pct(100));
    lv_label_set_long_mode(pn.text, LV_LABEL_LONG_WRAP);
    pn.sub = ui::label(card, "", p.text_dim, FONT_BODY);
    lv_obj_set_width(pn.sub, lv_pct(100));
    lv_label_set_long_mode(pn.sub, LV_LABEL_LONG_WRAP);
    if (!pn.word) lv_obj_set_style_text_align(pn.sub, LV_TEXT_ALIGN_RIGHT, 0);
    Pane* pp = &pn;
    ui::on_event(card, LV_EVENT_SHORT_CLICKED, [pp](lv_event_t*) { step(*pp, 1); });
    ui::on_event(card, LV_EVENT_GESTURE, [pp](lv_event_t*) {
        lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_active());
        if (d == LV_DIR_LEFT) step(*pp, 1);
        else if (d == LV_DIR_RIGHT) step(*pp, -1);
    });

    lv_obj_t* bar = ui::box(c);
    lv_obj_set_size(bar, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 14, 0);
    lv_obj_set_style_pad_ver(bar, 4, 0);
    lv_obj_t* prev = round_button(bar, ICON_CHEVRON_RIGHT, [pp] { step(*pp, -1); });
    lv_obj_t* left = lv_obj_get_child(prev, 0);  // no left chevron glyph: turn the right one
    lv_obj_set_style_transform_pivot_x(left, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(left, lv_pct(50), 0);
    lv_obj_set_style_transform_rotation(left, 1800, 0);
    lv_obj_t* star = round_button(bar, ICON_STAR, [u, pp] {
        const auto& it = items(*pp)[pp->at];
        quotes::set_fav(it, !quotes::fav(it));
        paint(*pp);
        fill_favs(u);
    });
    pn.star = lv_obj_get_child(star, 0);
    round_button(bar, ICON_CHEVRON_RIGHT, [pp] { step(*pp, 1); });
    round_button(bar, ICON_RESTART_ALT, [pp] {  // back to today's
        pp->at = today(*pp);
        paint(*pp);
    });
    paint(pn);
}

void fill_favs(QuotesUi* u) {
    auto& p = theme::p();
    lv_obj_t* card = u->favs;
    lv_obj_clean(card);
    auto list = quotes::favs();
    if (list.empty()) {
        lv_obj_t* l = ui::label(card, "Tap " ICON_STAR " on a quote or word to keep it here.", p.text_dim, FONT_BODY);
        lv_obj_set_style_pad_all(l, 14, 0);
        return;
    }
    for (const auto& line : list) {
        lv_obj_t* row = ui::box(card);
        lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(row, 12, 0);
        lv_obj_set_style_pad_column(row, 10, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t* t = ui::label(row, line.c_str(), p.text, FONT_BODY);
        lv_obj_set_flex_grow(t, 1);
        lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
        lv_obj_t* del = ui::label(row, ICON_DELETE, p.text_dim, FONT_ICON);
        lv_obj_add_flag(del, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(del, 12);
        ui::on_click(del, [u, line] {
            quotes::set_fav(quotes::Item{line, ""}, false);  // the line is the key
            lv_async_call([](void* d) {
                auto* q = (QuotesUi*)d;
                paint(q->quote);
                paint(q->word);
                fill_favs(q);
            }, u);
        });
    }
}

} // namespace

void quotes_app::build(lv_obj_t* c) {
    quotes::reload();  // the SD card files may have changed (web panel, Files)
    auto* u = new QuotesUi();
    build_pane(c, u, u->quote);
    build_pane(c, u, u->word);

    u->favs = ui::card(c, "Favourites");
    fill_favs(u);

    lv_obj_t* set = ui::card(c, "Settings");
    ui::row_switch(set, ICON_LOCK, "Show on the lock screen", quotes::on_lock(),
                   [](bool on) { quotes::set_on_lock(on); });
    std::string src = quotes::from_sd() ? std::to_string(quotes::all().size()) + " quotes from the SD card"
                                        : std::to_string(quotes::all().size()) + " built-in quotes";
    src += quotes::words_from_sd() ? ", " + std::to_string(quotes::words().size()) + " words from the SD card"
                                   : ", " + std::to_string(quotes::words().size()) + " built-in words";
    ui::row(set, ICON_SD_CARD, src.c_str(),
            "Your own lists: TonyOS/quotes.txt and TonyOS/words.txt on the SD card, one per line: "
            "text \xE2\x80\x94 author (or word \xE2\x80\x94 meaning). Edit them in the web panel.");
    ui::on_event(u->favs, LV_EVENT_DELETE, [u](lv_event_t*) { delete u; });
}

void quotes_app::clear() { quotes::clear(); }
