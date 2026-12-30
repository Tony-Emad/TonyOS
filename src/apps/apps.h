#pragma once

#include "shell/apps.h"

#include <functional>
#include <string>
#include <vector>

// Puts every app into the shell's catalog. Once at boot, before os::start().
void register_apps();

namespace clock_app { void build(lv_obj_t* content); }
namespace photos_app { void build(lv_obj_t* content); }  // photo frame (SD card)
namespace files_app {  // file manager: flash + SD card
void build(lv_obj_t* content);
void build_file(lv_obj_t* content, bool sd, const std::string& path);  // one file's page
}
namespace tonyx_app {  // TonyX: Mac monitor + remote (TonyX for Mac over Bluetooth LE)
void build(lv_obj_t* content);
void build_settings(lv_obj_t* content);
void clear();  // forget the paired Mac and the app's settings
}
namespace quotes_app {  // quote and motivation word of the day (core/quotes)
void build(lv_obj_t* content);
void clear();
}
namespace todo_app {
void build(lv_obj_t* content);
void clear();
}
namespace games {
void snake(lv_obj_t* content);
void g2048(lv_obj_t* content);
void tictactoe(lv_obj_t* content);
void breakout(lv_obj_t* content);  // 10 levels
void unblock(lv_obj_t* content);   // slide blocks to free the red one; 22 levels
void clear(const char* game);  // forget best scores / finished levels
}

namespace dev_tests {
void touch();   // full-screen overlays
void screen();
void build_logs(lv_obj_t* content);
}

namespace settings_app {
void build(lv_obj_t* content);
void build_about(lv_obj_t* content);
void build_storage(lv_obj_t* content);
void build_developer(lv_obj_t* content);
void build_updates(lv_obj_t* content);
void build_style(lv_obj_t* content);
void build_network(lv_obj_t* content);
void build_devices(lv_obj_t* content);
void build_web(lv_obj_t* content);  // Web panel: address, QR code, password, API token
void open_page(const std::string& page);  // "network" / "bluetooth": Settings opened at that page
}
