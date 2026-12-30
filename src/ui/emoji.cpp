#include "ui/emoji.h"
#include "core/network.h"
#include "core/picture.h"
#include "hal/hal.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace {

// jdecked/twemoji: the maintained Twemoji, one PNG per code point (72 px)
constexpr const char* BASE_URL = "https://cdn.jsdelivr.net/gh/jdecked/twemoji@15.1.0/assets/72x72/";
constexpr size_t MAX_EMOJI = 120;  // pictures kept (about 1.6 KB each at 20 px)

struct Emoji {
    std::string px;  // ARGB8888, see-through until loaded
    lv_image_dsc_t dsc{};
    bool failed = false;  // no such picture: drawn as nothing from then on
};

struct Size {
    int px, offset_y;
};

std::map<std::pair<uint32_t, int>, std::unique_ptr<Emoji>> cache;  // (code point, px)
std::deque<std::pair<uint32_t, int>> queue;
bool busy = false;

bool is_emoji(uint32_t c) {
    return c >= 0x1F000 ? c < 0x1FB00 && !(c >= 0x1F3FB && c <= 0x1F3FF)  // skin tones: dropped
                        : (c >= 0x2190 && c <= 0x2BFF) || c == 0x3030 || c == 0x303D || c == 0x3297 || c == 0x3299;
}

void redraw() {
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
}

void next() {
    if (busy || queue.empty()) return;
    if (!network::online()) return queue.clear();
    busy = true;
    auto key = queue.front();
    queue.pop_front();
    char name[16];
    snprintf(name, sizeof name, "%x.png", (unsigned)key.first);
    hal::http_get(std::string(BASE_URL) + name, [key](int status, std::string body) {
        auto done = [] {
            busy = false;
            next();
        };
        auto it = cache.find(key);
        if (it == cache.end()) return done();
        if (status != 200) {
            it->second->failed = true;
            return done();
        }
        picture::decode_icon(std::move(body), key.second, [key, done](bool ok, std::string raw) {
            auto it = cache.find(key);
            if (it != cache.end()) {
                Emoji& e = *it->second;
                if (ok && raw.size() == e.px.size()) {
                    lv_image_cache_drop(&e.dsc);
                    memcpy(&e.px[0], raw.data(), raw.size());  // same buffer: the glyphs keep pointing at it
                    redraw();
                } else {
                    e.failed = true;
                }
            }
            done();
        });
    });
}

const void* picture_for(const lv_font_t*, uint32_t c, uint32_t, int32_t* offset_y, void* user) {
    if (!is_emoji(c)) return nullptr;
    const Size& s = *(const Size*)user;
    auto key = std::make_pair(c, s.px);
    auto it = cache.find(key);
    if (it == cache.end()) {
        if (cache.size() >= MAX_EMOJI) return nullptr;
        auto e = std::make_unique<Emoji>();
        e->px.assign((size_t)s.px * s.px * 4, '\0');
        e->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        e->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
        e->dsc.header.w = s.px;
        e->dsc.header.h = s.px;
        e->dsc.header.stride = s.px * 4;
        e->dsc.data_size = e->px.size();
        e->dsc.data = (const uint8_t*)e->px.data();
        it = cache.emplace(key, std::move(e)).first;
        queue.push_back(key);
        lv_async_call([](void*) { next(); }, nullptr);  // not while LVGL lays out the label
    }
    if (it->second->failed) return nullptr;
    *offset_y = s.offset_y;
    return &it->second->dsc;
}

} // namespace

const lv_font_t* emoji::font(const lv_font_t* base) {
    static std::map<const lv_font_t*, lv_font_t*> made;
    auto it = made.find(base);
    if (it != made.end()) return it->second;
    // Emoji a little smaller than the line, centered in it
    int lh = base->line_height, bl = base->base_line;
    auto* size = new Size;
    size->px = lh * 4 / 5;
    size->offset_y = (lh - size->px) / 2 - bl;
    lv_font_t* img = lv_imgfont_create((uint16_t)lh, picture_for, size);
    if (!img) return base;
    // base -> emoji -> base's own fallbacks (Arabic, icons)
    img->fallback = base->fallback;
    auto* copy = new lv_font_t(*base);
    copy->fallback = img;
    made[base] = copy;
    return copy;
}
