#pragma once
// Uploaded pictures: the photo wallpaper and the Photos app. Images are raw
// 480x480 RGB565 (LVGL's own pixel format, 460800 bytes): the web panel's
// browser crops and converts them, so the board needs no JPEG/PNG decoder.

#include "lvgl.h"
#include "config.h"

#include <string>
#include <vector>

namespace media {

constexpr size_t IMAGE_BYTES = SCREEN_W * SCREEN_H * 2;
constexpr const char* WALLPAPER_FILE = "wallpaper.raw";   // internal flash
constexpr const char* PHOTO_DIR = "TonyOS/photos";        // SD card

// An image in RAM (PSRAM on the board) that LVGL can draw
struct Image {
    std::string pixels;
    lv_image_dsc_t dsc{};
    bool load(const std::string& raw);  // false unless it's IMAGE_BYTES long
};

bool set_wallpaper(const std::string& raw);  // saves it and selects it
bool has_wallpaper();
const lv_image_dsc_t* wallpaper();  // nullptr if none (loaded once, kept in RAM)
void remove_wallpaper();
void release_wallpaper();  // free the photo from RAM; read from flash again when shown

std::vector<std::string> photos();  // file names in PHOTO_DIR
bool add_photo(const std::string& raw, std::string& name);  // picks a name
bool load_photo(const std::string& name, Image& out);
bool remove_photo(const std::string& name);

} // namespace media
