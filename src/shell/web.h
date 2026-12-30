#pragma once
// Web control panel and HTTP API (http://tonyos.local). The page itself is in
// web_page.h; requests come in through hal::web_start and are answered on the
// UI thread. Access: the panel password (Basic auth; with none set the panel
// is locked) or the API token ("Authorization: Bearer <token>") for scripts.
// Browser changes (POST) also need the "X-TonyOS: 1" header the page sends,
// and requests for other host names (DNS rebinding) or from other sites
// (Origin) are refused. 5 wrong passwords lock passwords out for 30 s.
//
//   GET  /api/status              device, Wi-Fi, memory, settings
//   POST /api/settings            {"brightness":60,"theme":1,...}
//   POST /api/notify              {"title":"Hi","body":"...","icon":"mail","app":"Phone"}
//   GET  /api/notifications       POST /api/notifications/clear, /dismiss?id=
//   POST /api/command             see shell/remote.h
//   GET  /api/logs                POST /api/restart
//   POST /api/update              firmware file (.bin or .bin.gz) as the body
//   POST /api/wallpaper           raw 480x480 RGB565; /api/wallpaper/remove
//   GET  /api/photos              POST /api/photos (raw), /api/photos/remove?name=
//   GET  /api/apps                POST /api/apps?name=&action=stop|uninstall|install|home|unhome
//   GET  /api/files?root=sd|flash&path=   GET /api/file?...  POST /api/file?... (upload)
//   POST /api/file/delete?root=&path=
// /ws (board only) pushes {"event":"..."} when something changes.

#include <string>

namespace web {

void start();          // once at boot
bool running();        // setting on and the server started
std::string url();     // "http://192.168.1.42" (":8080" in the simulator), "" offline
std::string token();
void new_token();
bool has_password();
void set_password(const std::string& pw);  // "" removes it

} // namespace web
