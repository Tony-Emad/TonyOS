#include "core/picture.h"
#include "config.h"
#include "core/media.h"
#include "hal/hal.h"
#include "lvgl.h"
// LVGL builds these as C: only their C functions exist
#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include "src/libs/lodepng/lodepng.h"
#include "src/libs/tjpgd/tjpgd.h"
}

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace {

constexpr int W = SCREEN_W, H = SCREEN_H;
constexpr size_t PNG_MAX_PIXELS = 1000000;  // 4 MB decoded (RGBA)
constexpr size_t JPEG_POOL = 8192;          // TJpgDec work area (fast decode needs more than 3 KB)
constexpr size_t FULL_MAX_PIXELS = 1000000;  // JPEGs up to this are decoded whole (3 MB)

const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// 8-bit color to RGB565 with a 4x4 ordered dither (no bands in skies and walls)
uint16_t to565(int r, int g, int b, int x, int y) {
    int t = BAYER[y & 3][x & 3];
    auto q = [t](int v, int levels) { return std::min(levels, (v * levels * 16 + t * 255) / (255 * 16)); };
    return (uint16_t)(q(r, 31) << 11 | q(g, 63) << 5 | q(b, 31));
}

// "Cover": the middle of the picture, scaled to fill tw x th (the screen by default)
struct Fit {
    double scale, ox, oy;  // source pixels per output pixel, crop offsets
    Fit(int w, int h, int tw = W, int th = H) {
        scale = std::min(w / (double)tw, h / (double)th);
        ox = (w - tw * scale) / 2;
        oy = (h - th * scale) / 2;
    }
};

// Area average from a decoded picture (`comp` bytes per pixel): every screen
// pixel is the mean of the source pixels it covers (one when enlarging)
std::string resample(const uint8_t* src, int w, int h, int comp, int tw = W, int th = H) {
    Fit f(w, h, tw, th);
    std::string out((size_t)tw * th * 2, '\0');
    uint16_t* px = (uint16_t*)out.data();
    for (int y = 0; y < th; y++) {
        int y0 = std::clamp((int)(f.oy + y * f.scale), 0, h - 1);
        int y1 = std::clamp((int)(f.oy + (y + 1) * f.scale), y0 + 1, h);
        for (int x = 0; x < tw; x++) {
            int x0 = std::clamp((int)(f.ox + x * f.scale), 0, w - 1);
            int x1 = std::clamp((int)(f.ox + (x + 1) * f.scale), x0 + 1, w);
            uint32_t s[3] = {0, 0, 0}, n = 0;
            for (int sy = y0; sy < y1; sy++) {
                const uint8_t* p = src + ((size_t)sy * w + x0) * comp;
                for (int sx = x0; sx < x1; sx++, p += comp, n++)
                    for (int k = 0; k < 3; k++) s[k] += p[k];
            }
            px[y * tw + x] = to565(s[0] / n, s[1] / n, s[2] / n, x, y);
        }
    }
    return out;
}

// ---- JPEG (TJpgDec, decoded block by block) ----

struct JpegJob {
    const std::string* file;
    size_t at = 0;
    // Small pictures: the whole thing in RGB888, then resample()
    std::vector<uint8_t> full;
    // Big pictures: each screen pixel adds up the source pixels that fall in
    // it (every `step`-th one, so the 16-bit sums can't overflow)
    std::vector<uint16_t> sums;
    std::vector<int16_t> map_x, map_y;  // source column / row -> screen x / y, -1 = cropped or skipped
    int w = 0, h = 0;
};

size_t jpeg_in(JDEC* jd, uint8_t* buf, size_t n) {
    auto* job = (JpegJob*)jd->device;
    n = std::min(n, job->file->size() - job->at);
    if (buf) memcpy(buf, job->file->data() + job->at, n);
    job->at += n;
    return n;
}

int jpeg_out(JDEC* jd, void* bitmap, JRECT* r) {
    auto* job = (JpegJob*)jd->device;
    const uint8_t* p = (const uint8_t*)bitmap;  // RGB888 rows of the block
    for (int y = r->top; y <= r->bottom; y++) {
        for (int x = r->left; x <= r->right; x++, p += 3) {
            if (!job->full.empty()) {
                memcpy(&job->full[((size_t)y * job->w + x) * 3], p, 3);
                continue;
            }
            int dx = job->map_x[x], dy = job->map_y[y];
            if (dx < 0 || dy < 0) continue;
            uint16_t* s = &job->sums[((size_t)dy * W + dx) * 3];
            s[0] += p[0];
            s[1] += p[1];
            s[2] += p[2];
        }
    }
    return 1;
}

// tw x th other than the screen: small pictures only (the big-picture path
// adds up straight into a screen-sized buffer)
bool decode_jpeg(const std::string& file, std::string& raw, std::string& error, int tw = W, int th = H) {
    JpegJob job;
    job.file = &file;
    std::unique_ptr<uint8_t[]> pool(new uint8_t[JPEG_POOL]);
    JDEC jd;
    JRESULT rc = jd_prepare(&jd, jpeg_in, pool.get(), JPEG_POOL, &job);
    if (rc != JDR_OK) {
        error = rc == JDR_FMT3 ? "Progressive JPEGs aren't supported. Save it as a normal (baseline) JPEG."
                               : "This JPEG can't be read.";
        return false;
    }
    job.w = jd.width;
    job.h = jd.height;
    Fit f(job.w, job.h);
    if ((size_t)job.w * job.h <= FULL_MAX_PIXELS) {
        job.full.resize((size_t)job.w * job.h * 3);
    } else if (tw != W || th != H) {
        error = "This picture is too big for a thumbnail.";
        return false;
    } else if (f.scale < 1) {
        error = "This picture is too long and narrow to fill the screen.";
        return false;
    } else {
        int step = (int)(f.scale / 16) + 1;  // at most 16x16 samples per screen pixel
        job.sums.assign((size_t)W * H * 3, 0);
        std::vector<int> count_x(W, 0), count_y(H, 0);
        auto map = [&](std::vector<int16_t>& m, std::vector<int>& count, int n, double off, int size) {
            m.assign(n, -1);
            for (int i = 0; i < n; i += step) {
                int d = (int)((i - off) / f.scale);
                if (i < off || d >= size) continue;
                m[i] = (int16_t)d;
                count[d]++;
            }
        };
        map(job.map_x, count_x, job.w, f.ox, W);
        map(job.map_y, count_y, job.h, f.oy, H);
        rc = jd_decomp(&jd, jpeg_out, 0);
        if (rc != JDR_OK) {
            error = "This JPEG can't be read.";
            return false;
        }
        raw.assign(media::IMAGE_BYTES, '\0');
        uint16_t* px = (uint16_t*)raw.data();
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                int n = std::max(1, count_x[x] * count_y[y]);
                const uint16_t* s = &job.sums[((size_t)y * W + x) * 3];
                px[y * W + x] = to565(s[0] / n, s[1] / n, s[2] / n, x, y);
            }
        }
        return true;
    }
    rc = jd_decomp(&jd, jpeg_out, 0);
    if (rc != JDR_OK) {
        error = "This JPEG can't be read.";
        return false;
    }
    raw = resample(job.full.data(), job.w, job.h, 3, tw, th);
    return true;
}

// ---- PNG (lodepng, decoded whole) ----

bool decode_png(const std::string& file, std::string& raw, std::string& error, int tw = W, int th = H) {
    unsigned w = 0, h = 0;
    LodePNGState state;
    lodepng_state_init(&state);
    unsigned rc = lodepng_inspect(&w, &h, &state, (const unsigned char*)file.data(), file.size());
    lodepng_state_cleanup(&state);
    if (rc) {
        error = "This PNG can't be read.";
        return false;
    }
    if ((size_t)w * h > PNG_MAX_PIXELS) {
        error = "This PNG is too big (" + std::to_string(w) + " x " + std::to_string(h) +
                "). PNGs up to 1 megapixel open here; save it as a JPEG for bigger ones.";
        return false;
    }
    // LVGL's lodepng hands back an lv_draw_buf_t holding RGBA bytes, not a plain array
    unsigned char* out = nullptr;
    rc = lodepng_decode32(&out, &w, &h, (const unsigned char*)file.data(), file.size());
    auto* buf = (lv_draw_buf_t*)out;
    if (rc || !buf) {
        if (buf) lv_draw_buf_destroy(buf);
        error = "This PNG can't be read.";
        return false;
    }
    // Packed rows, see-through parts over black (their own color values are often junk)
    std::vector<uint8_t> rgba((size_t)w * h * 4);
    for (unsigned y = 0; y < h; y++) {
        const uint8_t* row = buf->data + (size_t)y * buf->header.stride;
        uint8_t* dst = &rgba[(size_t)y * w * 4];
        for (unsigned x = 0; x < w; x++, row += 4, dst += 4) {
            for (int k = 0; k < 3; k++) dst[k] = (uint8_t)(row[k] * row[3] / 255);
            dst[3] = 255;
        }
    }
    lv_draw_buf_destroy(buf);
    raw = resample(rgba.data(), (int)w, (int)h, 4, tw, th);
    return true;
}

bool ends_with(const std::string& s, const char* ext) {
    size_t n = strlen(ext);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[s.size() - n + i]) != ext[i]) return false;
    return true;
}

} // namespace

bool picture::is_picture(const std::string& name) {
    return ends_with(name, ".jpg") || ends_with(name, ".jpeg") || ends_with(name, ".png");
}

namespace {
void decode_to(std::string file, int tw, int th, std::function<void(bool, std::string, std::string)> done) {
    struct Result {
        std::string file, raw, error;
        bool ok = false;
    };
    auto r = std::make_shared<Result>();
    r->file = std::move(file);
    hal::background([r, tw, th] {
        const std::string& f = r->file;
        if (f.size() > 3 && (uint8_t)f[0] == 0xFF && (uint8_t)f[1] == 0xD8) r->ok = decode_jpeg(f, r->raw, r->error, tw, th);
        else if (f.size() > 8 && memcmp(f.data(), "\x89PNG", 4) == 0) r->ok = decode_png(f, r->raw, r->error, tw, th);
        else r->error = "Only JPEG and PNG pictures can be opened.";
        std::string().swap(r->file);  // free the file before the UI gets the picture
    }, [r, done] { done(r->ok, std::move(r->raw), r->error); });
}
} // namespace

void picture::decode(std::string file, std::function<void(bool, std::string, std::string)> done) {
    decode_to(std::move(file), W, H, std::move(done));
}

void picture::decode_thumb(std::string file, int w, int h, std::function<void(bool, std::string, std::string)> done) {
    if (w < 1 || h < 1 || w > W || h > H) return done(false, "", "Bad thumbnail size.");
    decode_to(std::move(file), w, h, std::move(done));
}

namespace {
// Area average that keeps the alpha: colors weighted by how opaque each source pixel is
std::string resample_rgba(const uint8_t* src, int w, int h, size_t stride, int size) {
    std::string out((size_t)size * size * 4, '\0');
    uint8_t* o = (uint8_t*)out.data();
    double sx = w / (double)size, sy = h / (double)size;
    for (int y = 0; y < size; y++) {
        int y0 = std::clamp((int)(y * sy), 0, h - 1), y1 = std::clamp((int)((y + 1) * sy), y0 + 1, h);
        for (int x = 0; x < size; x++) {
            int x0 = std::clamp((int)(x * sx), 0, w - 1), x1 = std::clamp((int)((x + 1) * sx), x0 + 1, w);
            uint32_t r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int yy = y0; yy < y1; yy++) {
                const uint8_t* p = src + (size_t)yy * stride + (size_t)x0 * 4;
                for (int xx = x0; xx < x1; xx++, p += 4, n++) {
                    r += p[0] * p[3];
                    g += p[1] * p[3];
                    b += p[2] * p[3];
                    a += p[3];
                }
            }
            uint8_t* d = o + ((size_t)y * size + x) * 4;
            if (a) {
                d[0] = (uint8_t)(b / a);
                d[1] = (uint8_t)(g / a);
                d[2] = (uint8_t)(r / a);
            }
            d[3] = (uint8_t)(a / n);
        }
    }
    return out;
}
} // namespace

void picture::decode_icon(std::string png, int size, std::function<void(bool, std::string)> done) {
    struct Result {
        std::string png, raw;
        bool ok = false;
    };
    auto r = std::make_shared<Result>();
    r->png = std::move(png);
    hal::background([r, size] {
        const std::string& f = r->png;
        unsigned w = 0, h = 0;
        unsigned char* out = nullptr;
        if (size < 1 || size > 128 || f.size() < 8 || memcmp(f.data(), "\x89PNG", 4) != 0) return;
        if (lodepng_decode32(&out, &w, &h, (const unsigned char*)f.data(), f.size()) || !out) return;
        auto* buf = (lv_draw_buf_t*)out;  // LVGL's lodepng: an lv_draw_buf_t of RGBA bytes
        if (w && h && (size_t)w * h <= 512 * 512) {
            r->raw = resample_rgba(buf->data, (int)w, (int)h, buf->header.stride, size);
            r->ok = true;
        }
        lv_draw_buf_destroy(buf);
    }, [r, done] { done(r->ok, std::move(r->raw)); });
}
