#include "core/quotes.h"
#include "core/settings.h"
#include "hal/hal.h"

#include <ctime>
#include <numeric>

namespace {

constexpr const char* FAVS_KEY = "quote_favs";  // favourite lines, newest first
constexpr const char* LOCK_KEY = "quote_lock";  // 0/1 today's quote on the lock screen
constexpr size_t MAX_FILE = 64 * 1024;          // bigger files are ignored (memory)
constexpr size_t MAX_ITEMS = 1000;
constexpr size_t MAX_FAVS = 50;
const char* const DASH = "\xE2\x80\x94";  // —

// Built-in lists: "text|author" and "word|meaning", one per line
const char* const BUILTIN_QUOTES =
#include "core/quotes_data.inc"
    ;
const char* const BUILTIN_WORDS =
#include "core/words_data.inc"
    ;

std::vector<quotes::Item> list, word_list;
bool sd_quotes = false, sd_words = false;
bool loaded = false;

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r");
    return s.substr(a, b - a + 1);
}

// Splits "text — author" at the last " — ", " -- " or " - "
quotes::Item parse_line(const std::string& raw) {
    std::string s = trim(raw);
    for (const std::string& sep : {std::string(" ") + DASH + " ", std::string(" -- "), std::string(" - ")}) {
        size_t at = s.rfind(sep);
        if (at != std::string::npos && at > 0) return {trim(s.substr(0, at)), trim(s.substr(at + sep.size()))};
    }
    return {s, ""};
}

void parse(const std::string& text, char sep, std::vector<quotes::Item>& out) {
    out.clear();
    size_t at = 0;
    while (at < text.size() && out.size() < MAX_ITEMS) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(at, end - at));
        at = end + 1;
        if (line.empty() || line[0] == '#') continue;
        quotes::Item it;
        size_t bar = sep ? line.find(sep) : std::string::npos;
        if (bar != std::string::npos) it = {trim(line.substr(0, bar)), trim(line.substr(bar + 1))};
        else it = parse_line(line);
        if (!it.text.empty()) out.push_back(std::move(it));
    }
}

// Reads one SD file into `out`; falls back to the built-in list
bool load_one(const char* path, const char* builtin, std::vector<quotes::Item>& out) {
    std::string data;
    if (hal::sd_present() && hal::sd_exists(path) && hal::sd_read(path, data) && data.size() <= MAX_FILE) {
        parse(data, 0, out);
        if (!out.empty()) return true;
    }
    parse(builtin, '|', out);
    return false;
}

void ensure() {
    if (!loaded) quotes::reload();
}

// Days since 1970 in local time: the same pick all day, the next one tomorrow
long day_number() {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    t.tm_hour = 12;  // noon: no daylight saving edge
    t.tm_min = t.tm_sec = 0;
    return (long)(mktime(&t) / 86400);
}

std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at < s.size()) {
        size_t end = s.find('\n', at);
        if (end == std::string::npos) end = s.size();
        if (end > at) out.push_back(s.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

} // namespace

std::string quotes::Item::line() const { return author.empty() ? text : text + " " + DASH + " " + author; }

void quotes::reload() {
    loaded = true;
    sd_quotes = load_one(QUOTES_FILE, BUILTIN_QUOTES, list);
    sd_words = load_one(WORDS_FILE, BUILTIN_WORDS, word_list);
}

const std::vector<quotes::Item>& quotes::all() {
    ensure();
    return list;
}

const std::vector<quotes::Item>& quotes::words() {
    ensure();
    return word_list;
}

bool quotes::from_sd() {
    ensure();
    return sd_quotes;
}

bool quotes::words_from_sd() {
    ensure();
    return sd_words;
}

// Steps through the list with a stride so neighbours in the file don't come
// on back-to-back days (any stride coprime with the size visits every item)
static int pick(long day, size_t n, long salt) {
    if (n == 0) return 0;
    long stride = 7;
    while (n > 1 && std::gcd((long)n, stride) != 1) stride++;
    long i = ((day + salt) % (long)n) * stride % (long)n;
    return (int)(i < 0 ? i + n : i);
}

int quotes::today() { return pick(day_number(), all().size(), 0); }
int quotes::word_today() { return pick(day_number(), words().size(), 3); }

std::vector<std::string> quotes::favs() { return split_lines(settings::get(FAVS_KEY, "")); }

bool quotes::fav(const Item& item) {
    std::string l = item.line();
    for (const auto& f : favs())
        if (f == l) return true;
    return false;
}

void quotes::set_fav(const Item& item, bool on) {
    std::string l = item.line();
    std::vector<std::string> keep;
    if (on) keep.push_back(l);
    for (const auto& f : favs())
        if (f != l && keep.size() < MAX_FAVS) keep.push_back(f);
    std::string s;
    for (const auto& f : keep) s += (s.empty() ? "" : "\n") + f;
    settings::set(FAVS_KEY, s);
}

void quotes::clear() {
    settings::set(FAVS_KEY, "");
    settings::set_int(LOCK_KEY, 1);
}

bool quotes::on_lock() { return settings::get_int(LOCK_KEY, 1) != 0; }
void quotes::set_on_lock(bool on) { settings::set_int(LOCK_KEY, on ? 1 : 0); }
