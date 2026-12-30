#include "core/notify.h"
#include "core/events.h"
#include "core/settings.h"
#include "fonts/fonts.h"

#include <ctime>
#include <map>

namespace {

std::deque<notify::Item> list;
uint32_t next_id = 1;
std::function<void(const notify::Item&)> banner;

void changed() { events::emit(events::Event::Notifications); }

notify::Item make(const char* app, const char* icon, uint32_t color, const std::string& title,
                  const std::string& body, long t) {
    return {next_id++, app, title, body, icon, color, t};
}

} // namespace

void notify::post(const char* app, const char* icon, uint32_t color, const std::string& title,
                  const std::string& body, bool urgent) {
    if (!urgent && settings::in_list(settings::key::apps_mute, app)) return;  // Settings > Apps > Notifications off
    list.push_front(make(app, icon, color, title, body, (long)time(nullptr)));
    if (list.size() > MAX_ITEMS) list.pop_back();
    changed();
    if (banner && (urgent || !settings::dnd())) banner(list.front());
}

void notify::on_post(std::function<void(const Item&)> fn) { banner = std::move(fn); }

void notify::dismiss(uint32_t id) {
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (it->id == id) {
            list.erase(it);
            changed();
            return;
        }
    }
}

void notify::clear() {
    list.clear();
    changed();
}

const std::deque<notify::Item>& notify::items() { return list; }
