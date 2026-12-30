#include "core/tonyx_proto.h"

#include <climits>
#include <cstdlib>
#include <cstring>

namespace tonyx_proto {

// ---------- Fragments ----------

std::vector<std::string> fragment(uint8_t type, uint16_t id, const std::string& payload, size_t max_fragment) {
    std::vector<std::string> out;
    if (max_fragment <= HEADER || payload.size() > MAX_MESSAGE) return out;
    size_t room = max_fragment - HEADER;
    size_t count = payload.empty() ? 1 : (payload.size() + room - 1) / room;
    if (count > (size_t)MAX_FRAGMENTS) return out;
    for (size_t i = 0; i < count; i++) {
        std::string f;
        f.reserve(max_fragment);
        f += (char)VERSION;
        f += (char)type;
        f += (char)(id & 0xFF);
        f += (char)(id >> 8);
        f += (char)i;
        f += (char)count;
        f.append(payload, i * room, room);
        out.push_back(std::move(f));
    }
    return out;
}

Reassembler::Result Reassembler::feed(const std::string& frag, uint32_t now_ms, Message& out) {
    for (auto it = parts_.begin(); it != parts_.end();)  // drop the late ones
        it = now_ms - it->second.started > REASSEMBLY_TIMEOUT_MS ? parts_.erase(it) : std::next(it);
    if (frag.size() < HEADER) return Result::Bad;
    const uint8_t* b = (const uint8_t*)frag.data();
    if (b[0] != VERSION) return Result::BadVersion;
    uint8_t type = b[1], index = b[4], count = b[5];
    uint16_t id = (uint16_t)(b[2] | b[3] << 8);
    if (count == 0 || count > MAX_FRAGMENTS || index >= count) return Result::Bad;
    if (count == 1) {
        out.type = type;
        out.id = id;
        out.payload = frag.substr(HEADER);
        return Result::Done;
    }
    uint32_t key = (uint32_t)type << 16 | id;
    auto it = parts_.find(key);
    if (it != parts_.end() && it->second.count != count) {  // an old message with the same id
        parts_.erase(it);
        it = parts_.end();
    }
    if (it == parts_.end()) {
        if (parts_.size() >= 4) parts_.erase(parts_.begin());  // bounded memory
        Partial p;
        p.type = type;
        p.count = count;
        p.started = now_ms;
        p.pieces.resize(count);
        p.have.assign(count, false);
        it = parts_.emplace(key, std::move(p)).first;
    }
    Partial& p = it->second;
    if (p.have[index]) return Result::Pending;  // duplicate fragment
    p.bytes += frag.size() - HEADER;
    if (p.bytes > MAX_MESSAGE) {
        parts_.erase(it);
        return Result::Bad;
    }
    p.pieces[index] = frag.substr(HEADER);
    p.have[index] = true;
    if (++p.got < p.count) return Result::Pending;
    out.type = type;
    out.id = id;
    out.payload.clear();
    out.payload.reserve(p.bytes);
    for (auto& s : p.pieces) out.payload += s;
    parts_.erase(it);
    return Result::Done;
}

// ---------- Records ----------

std::vector<Record> records(const std::string& payload) {
    std::vector<Record> out;
    size_t at = 0;
    while (at < payload.size()) {
        size_t nl = payload.find('\n', at);
        if (nl == std::string::npos) nl = payload.size();
        if (nl > at) {
            Record r;
            size_t f = at;
            while (true) {
                size_t tab = payload.find('\t', f);
                if (tab == std::string::npos || tab > nl) tab = nl;
                r.emplace_back(payload, f, tab - f);
                if (tab == nl) break;
                f = tab + 1;
            }
            if (!r.empty() && !r.back().empty() && r.back().back() == '\r') r.back().pop_back();
            out.push_back(std::move(r));
        }
        at = nl + 1;
    }
    return out;
}

std::string clean(const std::string& field) {
    std::string s = field;
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

std::string line(std::initializer_list<std::string> fields) {
    std::string out;
    bool first = true;
    for (const auto& f : fields) {
        if (!first) out += '\t';
        out += clean(f);
        first = false;
    }
    return out + "\n";
}

const std::string& field(const Record& r, size_t i) {
    static const std::string empty;
    return i < r.size() ? r[i] : empty;
}

long num(const Record& r, size_t i, long def) {
    const std::string& s = field(r, i);
    if (s.empty() || s == "-") return def;
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    return end == s.c_str() ? def : v;
}

double dec(const Record& r, size_t i, double def) {
    const std::string& s = field(r, i);
    if (s.empty() || s == "-") return def;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    return end == s.c_str() ? def : v;
}

// ---------- System frame ----------

namespace {
struct Reader {
    const uint8_t* p;
    size_t n, at = 0;
    bool ok = true;
    uint32_t get(int bytes) {
        if (at + bytes > n) {
            ok = false;
            return 0;
        }
        uint32_t v = 0;
        for (int i = 0; i < bytes; i++) v |= (uint32_t)p[at + i] << (8 * i);
        at += bytes;
        return v;
    }
};
} // namespace

bool parse_system(const std::string& payload, System& s) {
    Reader r{(const uint8_t*)payload.data(), payload.size()};
    if (r.get(1) != 1) return false;  // layout 1
    s = System();
    s.mac_time = r.get(4);
    uint32_t cpu = r.get(2);
    s.cpu_x10 = cpu == 0xFFFF ? -1 : (int)cpu;
    uint32_t n = r.get(1);
    if (n > 32) return false;
    for (uint32_t i = 0; i < n; i++) s.cores.push_back((uint8_t)r.get(1));
    s.mem_total_mb = r.get(4);
    s.mem_used_mb = r.get(4);
    s.mem_avail_mb = r.get(4);
    uint32_t pr = r.get(1);
    s.pressure = pr == 0xFF ? -1 : (int)pr;
    uint32_t bat = r.get(1);
    s.battery = bat == 0xFF ? -1 : (int)bat;
    uint32_t flags = r.get(1);
    s.charging = flags & 1;
    s.on_ac = flags & 2;
    s.battery_present = flags & 4;
    uint32_t mins = r.get(2);
    s.battery_min = mins == 0xFFFF ? -1 : (int)mins;
    s.disk_total_gb_x10 = r.get(4);
    s.disk_free_gb_x10 = r.get(4);
    s.net_down_bps = r.get(4);
    s.net_up_bps = r.get(4);
    s.uptime_s = r.get(4);
    auto temp = [](uint32_t v) { return v == 0x7FFF ? INT32_MIN : (int)(int16_t)v; };
    s.cpu_temp_x10 = temp(r.get(2));
    s.gpu_temp_x10 = temp(r.get(2));
    uint32_t gpu = r.get(2);
    s.gpu_x10 = gpu == 0xFFFF ? -1 : (int)gpu;
    return r.ok;
}

// ---------- SHA-256 / HMAC ----------

namespace {

constexpr uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void block(uint32_t h[8], const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

} // namespace

std::string sha256(const std::string& data) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    size_t full = data.size() / 64 * 64;
    for (size_t i = 0; i < full; i += 64) block(h, (const uint8_t*)data.data() + i);
    uint8_t tail[128] = {};
    size_t rest = data.size() - full;
    memcpy(tail, data.data() + full, rest);
    tail[rest] = 0x80;
    size_t len = rest + 1 + 8 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)data.size() * 8;
    for (int i = 0; i < 8; i++) tail[len - 1 - i] = (uint8_t)(bits >> (8 * i));
    block(h, tail);
    if (len == 128) block(h, tail + 64);
    std::string out(32, '\0');
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 4; j++) out[4 * i + j] = (char)(h[i] >> (24 - 8 * j));
    return out;
}

std::string hmac_sha256(const std::string& key, const std::string& data) {
    std::string k = key.size() > 64 ? sha256(key) : key;
    k.resize(64, '\0');
    std::string ipad(64, '\0'), opad(64, '\0');
    for (int i = 0; i < 64; i++) {
        ipad[i] = (char)(k[i] ^ 0x36);
        opad[i] = (char)(k[i] ^ 0x5c);
    }
    return sha256(opad + sha256(ipad + data));
}

bool equal_ct(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < a.size(); i++) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

std::string to_hex(const std::string& raw) {
    static const char* d = "0123456789abcdef";
    std::string out;
    out.reserve(raw.size() * 2);
    for (unsigned char c : raw) {
        out += d[c >> 4];
        out += d[c & 15];
    }
    return out;
}

bool from_hex(const std::string& hex, std::string& raw) {
    if (hex.size() % 2) return false;
    auto v = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    raw.clear();
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = v(hex[i]), lo = v(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        raw += (char)(hi << 4 | lo);
    }
    return true;
}

} // namespace tonyx_proto
