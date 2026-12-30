#include "core/events.h"

#include <atomic>
#include <map>

namespace {

struct Listener {
    events::Event event;
    std::function<void()> fn;
};

std::map<int, Listener> listeners;
int next_token = 1;
std::atomic<uint32_t> pending{0};  // one bit per Event, set by post()
lv_timer_t* timer = nullptr;

uint32_t bit(events::Event e) { return 1u << (int)e; }

void drain(lv_timer_t*) {
    uint32_t bits = pending.exchange(0);
    for (int i = 0; bits && i < (int)events::Event::Count; i++) {
        if (bits & (1u << i)) events::emit((events::Event)i);
    }
}

} // namespace

void events::start() {
    if (!timer) timer = lv_timer_create(drain, 50, nullptr);
}

int events::subscribe(Event e, std::function<void()> fn) {
    listeners[next_token] = {e, std::move(fn)};
    return next_token++;
}

void events::unsubscribe(int token) { listeners.erase(token); }

void events::bind(lv_obj_t* obj, Event e, std::function<void()> fn) {
    int token = subscribe(e, std::move(fn));
    lv_obj_add_event_cb(obj, [](lv_event_t* e) { unsubscribe((int)(intptr_t)lv_event_get_user_data(e)); },
                        LV_EVENT_DELETE, (void*)(intptr_t)token);
}

void events::emit(Event e) {
    // Copy: a listener may subscribe or unsubscribe while we iterate
    auto copy = listeners;
    for (auto& [token, l] : copy) {
        if (l.event == e) l.fn();
    }
}

void events::post(Event e) { pending.fetch_or(bit(e)); }
