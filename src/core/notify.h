#pragma once
// Notification store. Services post here; the status bar, shade, lock screen
// and heads-up banner listen for events::Event::Notifications.

#include <cstdint>
#include <deque>
#include <functional>
#include <string>

namespace notify {

struct Item {
    uint32_t id;
    std::string app;
    std::string title;
    std::string body;
    const char* icon;  // ICON_*
    uint32_t color;    // app color
    long time;         // time() when posted
};

constexpr size_t MAX_ITEMS = 50;

// Newest first. Shows a heads-up banner unless Do Not Disturb is on.
// urgent: a system alert (memory low): shown even with Do Not Disturb on or the app's notifications off
void post(const char* app, const char* icon, uint32_t color, const std::string& title,
          const std::string& body, bool urgent = false);
// The shell shows new notifications as a heads-up banner (not while Do Not Disturb is on)
void on_post(std::function<void(const Item&)> banner);
void dismiss(uint32_t id);
void clear();
const std::deque<Item>& items();


} // namespace notify
