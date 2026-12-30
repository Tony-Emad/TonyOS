// To-Do: a simple task list saved on the device.
#include "apps/apps.h"
#include "shell/os.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "core/settings.h"
#include "hal/hal.h"

#include <string>
#include <vector>

namespace {

constexpr const char* KEY = "todo";  // one task per line: "0|text" or "1|text" (done)
constexpr size_t MAX_TASKS = 40;
constexpr size_t MAX_LEN = 80;

struct Task {
    std::string text;
    bool done;
};

std::vector<Task> load() {
    std::vector<Task> out;
    std::string s = settings::get(KEY, "");
    size_t at = 0;
    while (at < s.size()) {
        size_t end = s.find('\n', at);
        if (end == std::string::npos) end = s.size();
        if (end - at > 2 && s[at + 1] == '|') out.push_back({s.substr(at + 2, end - at - 2), s[at] == '1'});
        at = end + 1;
    }
    return out;
}

void store(const std::vector<Task>& list) {
    std::string s;
    for (const auto& t : list) s += (s.empty() ? "" : "\n") + std::string(t.done ? "1|" : "0|") + t.text;
    settings::set(KEY, s);
}

lv_obj_t* add_message = nullptr;

void add_page(lv_obj_t* c) {
    lv_obj_set_style_pad_bottom(c, ui::KEYBOARD_H + 12, 0);
    lv_obj_t* field = ui::text_field(c, "What needs doing?");
    lv_textarea_set_max_length(field, MAX_LEN);
    add_message = ui::label(c, "", theme::p().text_dim, FONT_BODY);
    ui::on_event(add_message, LV_EVENT_DELETE, [](lv_event_t*) { add_message = nullptr; });
    ui::keyboard(lv_obj_get_screen(c), field, [field] {
        std::string text = lv_textarea_get_text(field);
        for (char& ch : text) if (ch == '\n' || ch == '|') ch = ' ';
        if (text.find_first_not_of(' ') == std::string::npos) return;
        auto list = load();
        if (list.size() >= MAX_TASKS) {
            lv_label_set_text(add_message, "The list is full. Delete some tasks first.");
            return;
        }
        list.insert(list.begin(), {text, false});
        store(list);
        os::back();
    }, true);
}

} // namespace

void todo_app::clear() { settings::set(KEY, ""); }

void todo_app::build(lv_obj_t* c) {
    auto& p = theme::p();
    auto list = load();
    int open = 0;
    for (const auto& t : list) open += !t.done;

    auto open_add = [] { os::push("New task", add_page); };
    if (list.empty()) {
        ui::empty_state(c, ICON_CHECKLIST, "Nothing to do", "Add a task and tick it off when it's done.");
        ui::button(c, ICON_ADD "  Add task", p.accent, open_add);
        return;
    }

    // Secondary once there are tasks: the list is the page's content
    ui::tonal_button(c, ICON_ADD "  Add task", open_add);
    std::string sum = std::to_string(open) + " to do, " + std::to_string(list.size() - open) + " done";
    lv_obj_t* cap = ui::label(c, ui::upper(sum).c_str(), p.text_dim, FONT_SMALL);
    lv_obj_set_style_text_letter_space(cap, 1, 0);
    lv_obj_set_style_pad_left(cap, 16, 0);
    lv_obj_set_style_pad_top(cap, 10, 0);

    lv_obj_t* card = ui::card(c);
    for (size_t i = 0; i < list.size(); i++) {
        const Task& t = list[i];
        lv_obj_t* row = ui::box(card);
        lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(row, 8, 0);
        lv_obj_set_style_pad_column(row, 12, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        // Tap the circle (or the text) to tick it off
        lv_obj_t* check = ui::icon_tile(row, t.done ? ICON_CHECK : "", 36, t.done ? p.accent : p.surface3,
                                          p.on_accent, FONT_ICON_S);
        lv_obj_t* text = ui::label(row, t.text.c_str(), t.done ? p.text_dim : p.text, FONT_BODY);
        lv_obj_set_flex_grow(text, 1);
        lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
        if (t.done) lv_obj_set_style_text_decor(text, LV_TEXT_DECOR_STRIKETHROUGH, 0);
        for (lv_obj_t* o : {check, text}) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
            ui::on_click(o, [i] {
                auto l = load();
                if (i >= l.size()) return;
                l[i].done = !l[i].done;
                store(l);
                lv_async_call([](void*) { os::refresh(); }, nullptr);
            });
        }
        lv_obj_t* del = ui::label(row, ICON_DELETE, p.text_dim, FONT_ICON);
        lv_obj_add_flag(del, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(del, 12);
        ui::on_click(del, [i] {
            auto l = load();
            if (i >= l.size()) return;
            l.erase(l.begin() + i);
            store(l);
            lv_async_call([](void*) { os::refresh(); }, nullptr);
        });
    }
    if (open < (int)list.size()) {
        lv_obj_t* b = ui::text_button(c, "Clear completed", [] {
            auto l = load();
            std::vector<Task> keep;
            for (const auto& t : l) if (!t.done) keep.push_back(t);
            store(keep);
            lv_async_call([](void*) { os::refresh(); }, nullptr);
        });
        lv_obj_set_style_margin_top(b, 4, 0);
    }
}
