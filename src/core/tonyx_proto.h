#pragma once
// TonyX wire format (docs/tonyx/PROTOCOL.md): fragments, message
// reassembly, records, the binary system frame, HMAC-SHA256. Pure C++: no
// LVGL, no HAL, so it is the same on the board and in the simulator.

#include <climits>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

namespace tonyx_proto {

constexpr uint8_t VERSION = 1;
constexpr size_t HEADER = 6;
constexpr size_t MAX_MESSAGE = 8 * 1024;
constexpr int MAX_FRAGMENTS = 64;
constexpr uint32_t REASSEMBLY_TIMEOUT_MS = 2000;

enum Type : uint8_t {
    HELLO = 0x01, WELCOME = 0x02, AUTH = 0x03, READY = 0x04,
    SYS = 0x10, PROCS = 0x11, AI = 0x12, PROJECTS = 0x13, DEV = 0x14, CTX = 0x15,
    ACK = 0x20,
    PAIR_REQ = 0x30, PAIR_KEY = 0x31, PAIR_DENY = 0x32,
    CMD = 0x40, CONFIG = 0x41,
    ERROR = 0x7F,
};

struct Message {
    uint8_t type = 0;
    uint16_t id = 0;
    std::string payload;
};

// Splits a message into fragments of at most `max_fragment` bytes (header included).
// Empty when it can't fit in MAX_FRAGMENTS.
std::vector<std::string> fragment(uint8_t type, uint16_t id, const std::string& payload, size_t max_fragment);

// Joins fragments back into messages. One per sender and channel.
class Reassembler {
public:
    enum class Result { Pending, Done, Bad, BadVersion };
    // `now_ms` is any millisecond clock; parts older than REASSEMBLY_TIMEOUT_MS are dropped
    Result feed(const std::string& frag, uint32_t now_ms, Message& out);
    void reset() { parts_.clear(); }

private:
    struct Partial {
        uint8_t type;
        uint8_t count;
        uint8_t got = 0;
        uint32_t started;
        size_t bytes = 0;
        std::vector<std::string> pieces;
        std::vector<bool> have;
    };
    std::map<uint32_t, Partial> parts_;  // key: type << 16 | id
};

// ---- Records: lines of tab-separated fields, the first is the tag ----
using Record = std::vector<std::string>;
std::vector<Record> records(const std::string& payload);
std::string clean(const std::string& field);  // tabs / newlines -> spaces
std::string line(std::initializer_list<std::string> fields);  // "a\tb\tc\n", fields cleaned
// Numbers in records; "-" or empty -> `def`
long num(const Record& r, size_t i, long def = -1);
double dec(const Record& r, size_t i, double def = -1);
const std::string& field(const Record& r, size_t i);  // "" when missing

// ---- Binary system frame (SYS) ----
struct System {
    uint32_t mac_time = 0;
    int cpu_x10 = -1;                 // -1 unavailable
    std::vector<uint8_t> cores;       // per-core %
    uint32_t mem_total_mb = 0, mem_used_mb = 0, mem_avail_mb = 0;
    int pressure = -1;                // 0 normal, 1 warning, 2 critical, -1 unknown
    int battery = -1;                 // %, -1 no battery
    bool charging = false, on_ac = false, battery_present = false;
    int battery_min = -1;             // to empty / full
    uint32_t disk_total_gb_x10 = 0, disk_free_gb_x10 = 0;
    uint32_t net_down_bps = 0, net_up_bps = 0;
    uint32_t uptime_s = 0;
    int cpu_temp_x10 = INT32_MIN, gpu_temp_x10 = INT32_MIN;  // INT32_MIN unavailable
    int gpu_x10 = -1;
};
bool parse_system(const std::string& payload, System& out);

// ---- Crypto ----
std::string sha256(const std::string& data);                           // 32 raw bytes
std::string hmac_sha256(const std::string& key, const std::string& data);  // 32 raw bytes
bool equal_ct(const std::string& a, const std::string& b);             // constant-time compare
std::string to_hex(const std::string& raw);
bool from_hex(const std::string& hex, std::string& raw);

} // namespace tonyx_proto
