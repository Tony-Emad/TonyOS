#pragma once
// Photos from the SD card or internal storage: JPEG and PNG files turned into
// TonyOS' own 480x480 RGB565 pictures (media::IMAGE_BYTES), which the photo
// wallpaper and the Photos app show. The picture is cropped to fill the
// square (like a phone wallpaper), scaled with an area average and dithered to
// 16-bit. Decoding runs in the background (hal::background).
// JPEG: any size, baseline only (no progressive); PNG: up to 1 megapixel.

#include <functional>
#include <string>

namespace picture {

bool is_picture(const std::string& file_name);  // .jpg / .jpeg / .png
constexpr size_t MAX_FILE = 6 * 1024 * 1024;

// `done(ok, raw, error)` on the UI thread; `raw` is media::IMAGE_BYTES long
void decode(std::string file, std::function<void(bool ok, std::string raw, std::string error)> done);

// Same, cropped and scaled to w x h (at most the screen) for small pictures in
// lists: `raw` is w * h * 2 bytes of RGB565. Pictures up to 1 megapixel.
void decode_thumb(std::string file, int w, int h, std::function<void(bool ok, std::string raw, std::string error)> done);

// A small PNG with see-through parts (an emoji) scaled to size x size:
// `raw` is size * size * 4 bytes of LVGL ARGB8888 (B, G, R, A per pixel)
void decode_icon(std::string png, int size, std::function<void(bool ok, std::string raw)> done);

} // namespace picture
