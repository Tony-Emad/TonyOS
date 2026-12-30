#pragma once
// Remote control commands, shared by the web API (POST /api/command) and the
// Bluetooth remote. A command is a flat JSON object with a "cmd" field:
//   {"cmd":"notify","title":"Hi","body":"...","icon":"mail","app":"Phone"}
//   {"cmd":"brightness","value":60}   {"cmd":"theme","value":"dark"}
//   {"cmd":"dnd","value":true}        {"cmd":"set","key":"timeout","value":60}
//   {"cmd":"home"} {"cmd":"back"} {"cmd":"lock"} {"cmd":"open","app":"Clock"}
//   {"cmd":"wifi","ssid":"Home","password":"secret123"}   {"cmd":"status"}
//   {"cmd":"flashing","via":"usb"|"wifi"} full-screen notice before tools/flash.sh flashes the board
//   {"cmd":"perf"} runs the performance test (result in the logs + a notification)
// The reply is JSON: {"ok":true,...} or {"ok":false,"error":"..."}.

#include <map>
#include <string>

namespace remote {

std::string run(const std::map<std::string, std::string>& cmd);
std::string run_json(const std::string& text);

// Settings the remote may change, applied right away. False for unknown keys
// or values out of range.
bool apply_setting(const std::string& key, int value);
std::string settings_json();  // {"brightness":80,...} the same keys

std::string status_json();    // device, Wi-Fi, memory, settings

const char* icon_named(const std::string& name);  // "mail" -> ICON_MAIL, default ICON_NOTIFICATIONS

} // namespace remote
