#pragma once
// Screen tour (USB serial "tour"): opens every installed app and every Settings
// page, waits, scrolls each page down and up, and logs per screen: open time,
// frames drawn while nothing moves, whole-page rebuilds (os::refresh), scroll
// FPS and slow frames. For finding lag and "the page reloads by itself".

#include <string>

namespace tour {
void run(const std::string& only = "");  // only: "Clock,TonyX" (names), empty = all
bool running();
void on_refresh(const std::string& page);  // os::refresh() calls this
}
