#pragma once
// Wi-Fi connection manager on top of hal::wifi_*: saved networks, connect,
// auto-reconnect, and following the Wi-Fi switch. Announces changes with
// events::Event::StatusIcons.

#include <functional>
#include <string>
#include <vector>

namespace network {

void start();  // once at boot: connect to the last network
void tick();   // every few seconds (os housekeeping)
// Battery: the shell turns the radio off while nothing uses it. Paused, the
// radio is off and nothing reconnects; unpaused, it reconnects right away.
void set_paused(bool paused);
bool paused();

void connect(const std::string& ssid, const std::string& password,
             std::function<void(bool ok)> done = nullptr);
void forget(const std::string& ssid);  // also disconnects from it
void reconnect(const std::string& ssid);  // saved network, saved password
bool is_saved(const std::string& ssid);
std::vector<std::string> saved();  // most recently used first
bool connecting();
bool online();  // Wi-Fi on and connected: worth trying the internet
const std::string& target();  // network being connected to

// Where secrets (tokens) and firmware may be sent / fetched: any https:// URL,
// or plain http:// only to this network (192.168.x, 10.x, 172.16-31.x,
// 127.x, localhost, *.local), where nobody on the internet can read it.
bool url_allowed(const std::string& url);

const char* signal_icon(int rssi);
const char* signal_name(int rssi);  // "Excellent", "Good", "Fair", "Weak"

} // namespace network
