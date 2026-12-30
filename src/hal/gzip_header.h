#pragma once
// Finds the raw deflate data and the unpacked size in a .gz file (RFC 1952).
// Shared by the simulator and ESP32 gunzip().

#include <cstddef>
#include <cstdint>
#include <string>

namespace gz {

inline bool parse(const std::string& s, size_t& data_at, size_t& data_len, uint32_t& out_size) {
    if (s.size() < 18 || (uint8_t)s[0] != 0x1F || (uint8_t)s[1] != 0x8B || s[2] != 8) return false;
    uint8_t flags = (uint8_t)s[3];
    size_t at = 10;
    if (flags & 4) at += 2 + ((uint8_t)s[at] | (uint8_t)s[at + 1] << 8);  // extra field
    if (flags & 8) at = s.find('\0', at) + 1;                             // file name
    if (flags & 16) at = s.find('\0', at) + 1;                            // comment
    if (flags & 2) at += 2;                                                // header CRC
    if (at == 0 || at + 8 > s.size()) return false;
    size_t end = s.size() - 8;  // CRC32 + size trailer
    out_size = (uint8_t)s[end + 4] | (uint8_t)s[end + 5] << 8 | (uint8_t)s[end + 6] << 16 |
               (uint32_t)(uint8_t)s[end + 7] << 24;
    data_at = at;
    data_len = end - at;
    return true;
}

// Size of the header at the start of a .gz (streamed reads: only the first
// bytes are known). False if it isn't a .gz or `n` bytes don't hold the whole header.
inline bool header_size(const uint8_t* s, size_t n, size_t& at) {
    if (n < 10 || s[0] != 0x1F || s[1] != 0x8B || s[2] != 8) return false;
    uint8_t flags = s[3];
    at = 10;
    if (flags & 4) {  // extra field
        if (at + 2 > n) return false;
        at += 2 + (s[at] | s[at + 1] << 8);
    }
    for (int f : {8, 16}) {  // file name, comment: zero-terminated
        if (!(flags & f)) continue;
        while (at < n && s[at]) at++;
        if (at >= n) return false;
        at++;
    }
    if (flags & 2) at += 2;  // header CRC
    return at <= n;
}

inline bool is_gzip(const std::string& s) { return s.size() > 2 && (uint8_t)s[0] == 0x1F && (uint8_t)s[1] == 0x8B; }

} // namespace gz
