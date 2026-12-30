#pragma once
// Inflates a .gz that arrives in chunks (web upload): each chunk is pushed in,
// the unpacked bytes go to `write` as soon as they're ready. The decompressor
// state (~11 KB) and the 32 KB window live in PSRAM: only the CPU reads them,
// and internal RAM is the scarce one.

#include "hal/gzip_header.h"
#include "esp_heap_caps.h"
#include "miniz.h"  // ROM inflate

#include <cstdint>
#include <string>

class GzPush {
public:
    ~GzPush() {
        heap_caps_free(d_);
        heap_caps_free(dict_);
    }

    // First chunk: skips the .gz header. False (with `err`) if it isn't a
    // whole .gz header or memory ran out; `used` = header bytes.
    bool start(const uint8_t* p, size_t n, size_t& used, std::string& err) {
        if (!gz::header_size(p, n, used)) return err = "the compressed file is damaged", false;
        d_ = (tinfl_decompressor*)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        dict_ = (uint8_t*)heap_caps_malloc(TINFL_LZ_DICT_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!d_ || !dict_) return err = "not enough memory to unpack the update", false;
        tinfl_init(d_);
        return true;
    }

    // Unpacks all of `p`. `write(const uint8_t*, size_t)` returns false to stop.
    // Bytes after the end of the deflate data (the .gz trailer) are ignored.
    template <class Write>
    bool feed(const uint8_t* p, size_t n, Write&& write, std::string& err) {
        size_t at = 0;
        while (!done_) {
            size_t in_len = n - at, out_len = TINFL_LZ_DICT_SIZE - dict_at_;
            tinfl_status st = tinfl_decompress(d_, p + at, &in_len, dict_, dict_ + dict_at_, &out_len,
                                               TINFL_FLAG_HAS_MORE_INPUT);
            at += in_len;
            if (out_len && !write(dict_ + dict_at_, out_len)) return false;
            dict_at_ = (dict_at_ + out_len) & (TINFL_LZ_DICT_SIZE - 1);
            if (st == TINFL_STATUS_DONE) done_ = true;
            else if (st < 0) return err = "the compressed file is damaged", false;
            else if (st == TINFL_STATUS_NEEDS_MORE_INPUT && at >= n) break;  // wait for the next chunk
        }
        return true;
    }

    bool done() const { return done_; }

private:
    tinfl_decompressor* d_ = nullptr;
    uint8_t* dict_ = nullptr;
    size_t dict_at_ = 0;
    bool done_ = false;
};
