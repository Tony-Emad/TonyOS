// Files: browse the internal storage and the SD card, view text files and
// pictures (JPEG, PNG and the raw 480x480 images from the web panel), set a
// picture as the wallpaper or add it to Photos, delete files.
#include "apps/apps.h"
#include "config.h"
#include "core/bluetooth.h"
#include "core/media.h"
#include "shell/os.h"
#include "core/picture.h"
#include "ui/theme.h"
#include "ui/ui.h"
#include "hal/hal.h"

#include <cstring>
#include <memory>
#include <string>

namespace {

constexpr size_t TEXT_MAX = 16 * 1024;  // longer text files show only their start

struct Place {
    bool sd;
    std::string path;  // "" = root, "TonyOS/photos"
};

std::string join(const std::string& dir, const std::string& name) { return dir.empty() ? name : dir + "/" + name; }

std::string size_text(uint64_t n) {
    char buf[24];
    if (n >= 1024ull * 1024 * 1024) lv_snprintf(buf, sizeof(buf), "%.1f GB", n / 1073741824.0);
    else if (n >= 1024 * 1024) lv_snprintf(buf, sizeof(buf), "%.1f MB", n / 1048576.0);
    else if (n >= 1024) lv_snprintf(buf, sizeof(buf), "%u KB", (unsigned)(n / 1024));
    else lv_snprintf(buf, sizeof(buf), "%u B", (unsigned)n);
    return buf;
}

bool ends_with(const std::string& s, const char* ext) {
    size_t n = strlen(ext);
    return s.size() >= n && s.compare(s.size() - n, n, ext) == 0;
}

bool is_text(const std::string& name) {
    for (const char* e : {".txt", ".log", ".json", ".csv", ".md", ".ini", ".cfg", ".conf", ".yaml", ".xml", ".html"})
        if (ends_with(name, e)) return true;
    return false;
}

const char* file_icon(const hal::FileEntry& f) {
    if (f.dir) return ICON_FOLDER;
    if (f.size == media::IMAGE_BYTES || ends_with(f.name, ".raw") || picture::is_picture(f.name)) return ICON_PHOTO_LIBRARY;
    if (ends_with(f.name, ".bin") || ends_with(f.name, ".gz")) return ICON_SYSTEM_UPDATE;
    if (is_text(f.name)) return ICON_TEXT_FIELDS;
    return ICON_STORAGE;
}

bool read(const Place& at, std::string& out) {
    return at.sd ? hal::sd_read(at.path.c_str(), out) : hal::data_read(at.path.c_str(), out);
}

bool remove(const Place& at) { return at.sd ? hal::sd_remove(at.path.c_str()) : hal::data_remove(at.path.c_str()); }

void folder_page(lv_obj_t* c, const Place& at);

// A 480x480 picture shown 3/4 size, with Set as wallpaper / Add to Photos
void show_picture(lv_obj_t* slot, const std::string& raw, bool in_photos) {
    auto& p = theme::p();
    auto img = std::make_shared<media::Image>();
    if (!img->load(raw)) return;
    lv_obj_t* view = lv_image_create(slot);
    lv_image_set_src(view, &img->dsc);
    lv_image_set_scale(view, 256 * 3 / 4);  // 360 px
    lv_obj_set_size(view, SCREEN_W * 3 / 4, SCREEN_H * 3 / 4);
    lv_image_set_inner_align(view, LV_IMAGE_ALIGN_CENTER);
    lv_obj_set_style_radius(view, 16, 0);
    lv_obj_set_style_clip_corner(view, true, 0);
    ui::on_event(view, LV_EVENT_DELETE, [img](lv_event_t*) { lv_image_cache_drop(&img->dsc); });

    lv_obj_t* wall = ui::button(slot, ICON_WALLPAPER "  Set as wallpaper", p.accent, [img] {
        if (media::set_wallpaper(img->pixels))
            ui::confirm("Wallpaper set", "It's on the home and lock screens now.", [] {});
        else
            ui::confirm("Couldn't set the wallpaper", "Internal storage may be full.", [] {});
    });
    lv_obj_set_width(wall, lv_pct(100));
    if (in_photos) return;
    lv_obj_t* add = ui::button(slot, ICON_PHOTO_LIBRARY "  Add to Photos", p.accent, [img] {
        std::string name;
        if (media::add_photo(img->pixels, name))
            ui::confirm("Added to Photos", ("Saved as " + std::string(media::PHOTO_DIR) + "/" + name + ".").c_str(), [] {});
        else
            ui::confirm("Couldn't add it", "Photos are kept on the SD card: insert one.", [] {});
    });
    lv_obj_set_width(add, lv_pct(100));
}

void file_page(lv_obj_t* c, const Place& at, uint64_t size) {
    auto& p = theme::p();
    std::string name = at.path.substr(at.path.rfind('/') == std::string::npos ? 0 : at.path.rfind('/') + 1);
    lv_obj_t* card = ui::card(c);
    ui::row_value(card, ICON_STORAGE, "Size", size_text(size).c_str());
    ui::row_value(card, at.sd ? ICON_SD_CARD : ICON_MEMORY, "Location", at.sd ? "SD card" : "Internal storage");

    bool in_photos = at.sd && at.path.rfind(std::string(media::PHOTO_DIR) + "/", 0) == 0;
    if (size == media::IMAGE_BYTES || picture::is_picture(name)) {
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t* slot = ui::box(c);
        lv_obj_set_size(slot, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(slot, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(slot, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(slot, 8, 0);
        std::string raw;
        if (size == media::IMAGE_BYTES) {
            if (read(at, raw)) show_picture(slot, raw, false);  // web panel pictures can go to Photos too
        } else if (size > picture::MAX_FILE) {
            ui::label(slot, "This picture is too big to open here (6 MB at most).", p.text_dim, FONT_BODY);
        } else if (read(at, raw)) {
            // JPEG / PNG: decoded in the background, the page stays usable
            lv_obj_t* wait = ui::label(slot, "Opening...", p.text_dim, FONT_BODY);
            auto alive = std::make_shared<bool>(true);
            ui::on_event(slot, LV_EVENT_DELETE, [alive](lv_event_t*) { *alive = false; });
            picture::decode(std::move(raw), [alive, slot, wait, in_photos](bool ok, std::string pic, std::string error) {
                if (!*alive) return;
                if (!ok) {
                    lv_label_set_text(wait, error.c_str());
                    lv_obj_set_width(wait, lv_pct(100));
                    lv_label_set_long_mode(wait, LV_LABEL_LONG_WRAP);
                    return;
                }
                lv_obj_delete(wait);
                show_picture(slot, pic, in_photos);
            });
        }
    } else if (is_text(name) || size < 4096) {
        std::string text;
        if (read(at, text)) {
            bool cut = text.size() > TEXT_MAX;
            if (cut) text.resize(TEXT_MAX);
            for (char& ch : text) if ((unsigned char)ch < 0x20 && ch != '\n' && ch != '\t') ch = '.';  // binary bits
            if (cut) text += "\n\n(only the first 16 KB are shown)";
            lv_obj_t* box = ui::card(c, "Contents");
            lv_obj_set_style_pad_all(box, 14, 0);
            lv_obj_t* l = ui::label(box, text.c_str(), p.text, FONT_SMALL);
            lv_obj_set_width(l, lv_pct(100));
            lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        }
    } else {
        ui::label(c, "This kind of file can't be opened here. Download it from the web panel.", p.text_dim, FONT_BODY);
    }

    // To the device that has the TonyOS remote page open over Bluetooth
    lv_obj_t* send = ui::button(c, ICON_BLUETOOTH "  Send via Bluetooth", p.accent, [at, name] {
        if (!bluetooth::connected()) {
            ui::confirm("No device connected", "Open the TonyOS remote page on your phone or computer and connect "
                        "over Bluetooth first (Settings > Connected devices).", [] {});
            return;
        }
        std::string data;
        if (!read(at, data)) {
            ui::confirm("Couldn't read the file", "The SD card may have been removed.", [] {});
            return;
        }
        if (data.size() > 2 * 1024 * 1024) {
            ui::confirm("File too big", "Bluetooth can send files up to 2 MB. Use the web panel for bigger files.", [] {});
            return;
        }
        bluetooth::send_file(name, std::move(data));
    });
    lv_obj_set_style_margin_top(send, 8, 0);

    lv_obj_t* del = ui::button(c, ICON_DELETE "  Delete", p.accent, [at, name] {
        ui::confirm(("Delete " + name + "?").c_str(), "It can't be brought back.", [at] {
            if (!remove(at)) {
                ui::confirm("Couldn't delete", "The file may be in use or the card is read-only.", [] {});
                return;
            }
            os::back();
        });
    });
    lv_obj_set_style_margin_top(del, 8, 0);
}

void folder_page(lv_obj_t* c, const Place& at) {
    auto& p = theme::p();
    if (at.sd && !hal::sd_present()) {
        ui::label(c, "Insert an SD card.", p.text_dim, FONT_BODY);
        return;
    }
    auto list = at.sd ? hal::sd_list(at.path.c_str()) : hal::data_list(at.path.c_str());
    std::string where = std::string(at.sd ? "SD card" : "Internal storage") + (at.path.empty() ? "" : " / " + at.path);
    lv_obj_t* l = ui::label(c, where.c_str(), p.text_dim, FONT_SMALL);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_t* card = ui::card(c);
    if (list.empty()) {
        ui::row(card, ICON_FOLDER, "Empty folder");
        if (!at.path.empty()) {
            ui::row_nav(card, ICON_DELETE, "Delete this folder", [at] {
                if (remove(at)) os::back();
            });
        }
        return;
    }
    for (const auto& f : list) {
        Place next{at.sd, join(at.path, f.name)};
        uint64_t size = f.size;
        std::string sum = f.dir ? "Folder" : size_text(f.size);
        if (f.dir) {
            ui::row_nav(card, file_icon(f), f.name.c_str(), [next, name = f.name] {
                os::push(name.c_str(), [next](lv_obj_t* c) { folder_page(c, next); });
            }, sum.c_str());
        } else {
            ui::row_nav(card, file_icon(f), f.name.c_str(), [next, size, name = f.name] {
                os::push(name.c_str(), [next, size](lv_obj_t* c) { file_page(c, next, size); });
            }, sum.c_str());
        }
    }
}

} // namespace

void files_app::build_file(lv_obj_t* c, bool sd, const std::string& path) {
    size_t slash = path.rfind('/');
    std::string dir = slash == std::string::npos ? "" : path.substr(0, slash);
    std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    for (const auto& f : sd ? hal::sd_list(dir.c_str()) : hal::data_list(dir.c_str()))
        if (f.name == name) return file_page(c, {sd, path}, f.size);
}

void files_app::build(lv_obj_t* c) {
    lv_obj_t* card = ui::card(c, "Storage");
    hal::StorageInfo fl = hal::flash_info(), sd = hal::sd_info();
    std::string fsum = size_text(fl.used) + " of " + size_text(fl.total) + " used";
    ui::row_nav(card, ICON_MEMORY, "Internal storage", [] {
        os::push("Internal storage", [](lv_obj_t* c) { folder_page(c, {false, ""}); });
    }, fsum.c_str());
    std::string ssum = sd.present ? size_text(sd.used) + " of " + size_text(sd.total) + " used" : "Not inserted";
    ui::row_nav(card, ICON_SD_CARD, "SD card", [] {
        os::push("SD card", [](lv_obj_t* c) { folder_page(c, {true, ""}); });
    }, ssum.c_str());

    card = ui::card(c, "Shortcuts");
    ui::row_nav(card, ICON_PHOTO_LIBRARY, "Photos", [] {
        os::push("Photos folder", [](lv_obj_t* c) { folder_page(c, {true, media::PHOTO_DIR}); });
    }, media::PHOTO_DIR);
    ui::row_nav(card, ICON_SETTINGS_BACKUP_RESTORE, "Backups", [] {
        os::push("Backups", [](lv_obj_t* c) { folder_page(c, {true, "TonyOS/backups"}); });
    }, "TonyOS/backups");
    ui::row_nav(card, ICON_SYSTEM_UPDATE, "Updates", [] {
        os::push("Updates folder", [](lv_obj_t* c) { folder_page(c, {true, "TonyOS/update"}); });
    }, "TonyOS/update");
    lv_obj_t* hint = ui::label(c, "Upload and download files from the web panel, or over Bluetooth with the TonyOS remote page.",
                               theme::p().text_dim, FONT_SMALL);
    lv_obj_set_width(hint, lv_pct(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_hor(hint, 16, 0);
    lv_obj_set_style_pad_top(hint, 8, 0);
}
