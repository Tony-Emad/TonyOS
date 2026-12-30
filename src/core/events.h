#pragma once
// Event bus. Services announce that something changed; screens listen and
// redraw. emit() runs listeners right away and must be called on the UI
// thread. post() is safe from any thread (Wi-Fi / Bluetooth tasks on the
// ESP32): listeners run on the UI thread a moment later.

#include "lvgl.h"

#include <functional>

namespace events {

enum class Event {
    Notifications,  // notify:: list changed
    StatusIcons,    // Wi-Fi / Bluetooth / Do Not Disturb state changed
    TonyX,        // TonyX: link state or Mac data changed (tonyx::)
    Count
};

void start();  // once at boot: delivers post()ed events

// Returns a token for unsubscribe()
int subscribe(Event e, std::function<void()> fn);
void unsubscribe(int token);
// Listen until `obj` is deleted
void bind(lv_obj_t* obj, Event e, std::function<void()> fn);

void emit(Event e);
void post(Event e);

} // namespace events
