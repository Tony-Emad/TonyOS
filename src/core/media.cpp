#include "core/media.h"
#include "core/settings.h"
#include "hal/hal.h"

#include <cstdio>

namespace {

media::Image wall;
bool wall_loaded = false;  // tried to load (it may not exist)

std::string photo_path(const std::string& name) { return std::string(media::PHOTO_DIR) + "/" + name; }

bool good_name(const std::string& n) {
    return !n.empty() && n.find('/') == std::string::npos && n.find("..") == std::string::npos;
}

} // namespace

bool media::Image::load(const std::string& raw) {
    if (raw.size() != IMAGE_BYTES) return false;
    if (dsc.data) lv_image_cache_drop(&dsc);  // same address, new pixels
    pixels = raw;
    dsc = {};
    dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    dsc.header.w = SCREEN_W;
    dsc.header.h = SCREEN_H;
    dsc.header.stride = SCREEN_W * 2;
    dsc.data_size = IMAGE_BYTES;
    dsc.data = (const uint8_t*)pixels.data();
    return true;
}

bool media::set_wallpaper(const std::string& raw) {
    if (raw.size() != IMAGE_BYTES || !hal::data_write(WALLPAPER_FILE, raw)) return false;
    wall.load(raw);
    wall_loaded = true;
    settings::set_int(settings::key::wallpaper, settings::WALLPAPER_PHOTO);
    return true;
}

bool media::has_wallpaper() { return wallpaper() != nullptr; }

const lv_image_dsc_t* media::wallpaper() {
    if (!wall_loaded) {
        wall_loaded = true;
        std::string raw;
        if (hal::data_read(WALLPAPER_FILE, raw)) wall.load(raw);
    }
    return wall.dsc.data ? &wall.dsc : nullptr;
}

void media::remove_wallpaper() {
    hal::data_remove(WALLPAPER_FILE);
    if (wall.dsc.data) lv_image_cache_drop(&wall.dsc);
    wall = Image{};
    wall_loaded = true;
    if (settings::wallpaper() == settings::WALLPAPER_PHOTO) settings::set_int(settings::key::wallpaper, 0);
}

void media::release_wallpaper() {
    if (!wall.dsc.data) return;
    lv_image_cache_drop(&wall.dsc);
    wall = Image{};
    wall_loaded = false;
}

std::vector<std::string> media::photos() {
    std::vector<std::string> out;
    for (const auto& f : hal::sd_list(PHOTO_DIR))
        if (!f.dir && f.size == IMAGE_BYTES) out.push_back(f.name);
    return out;
}

bool media::add_photo(const std::string& raw, std::string& name) {
    if (raw.size() != IMAGE_BYTES || !hal::sd_present()) return false;
    // photo-0001.raw, photo-0002.raw, ... after the highest one there
    int next = 1;
    for (const auto& n : photos()) {
        int v = 0;
        if (sscanf(n.c_str(), "photo-%d.raw", &v) == 1 && v >= next) next = v + 1;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "photo-%04d.raw", next);
    name = buf;
    return hal::sd_write(photo_path(name).c_str(), raw);
}

bool media::load_photo(const std::string& name, Image& out) {
    std::string raw;
    return good_name(name) && hal::sd_read(photo_path(name).c_str(), raw) && out.load(raw);
}

bool media::remove_photo(const std::string& name) { return good_name(name) && hal::sd_remove(photo_path(name).c_str()); }
