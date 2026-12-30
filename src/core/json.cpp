#include "core/json.h"

#include <cstdio>
#include <cstdlib>

namespace {

void skip_ws(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) i++;
}

void put_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += (char)cp;
    } else if (cp < 0x800) {
        out += (char)(0xC0 | cp >> 6);
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xE0 | cp >> 12);
        out += (char)(0x80 | (cp >> 6 & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

bool read_string(const std::string& s, size_t& i, std::string& out) {
    if (i >= s.size() || s[i] != '"') return false;
    for (i++; i < s.size(); i++) {
        char c = s[i];
        if (c == '"') {
            i++;
            return true;
        }
        if (c != '\\') {
            out += c;
            continue;
        }
        if (++i >= s.size()) return false;
        switch (s[i]) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': break;
        case 'b': case 'f': break;
        case 'u':
            if (i + 4 >= s.size()) return false;
            put_utf8(out, (unsigned)std::strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16));  // no surrogate pairs (emoji)
            i += 4;
            break;
        default: out += s[i];  // \" \\ \/
        }
    }
    return false;
}

// Skips an object or array, minding strings
bool skip_nested(const std::string& s, size_t& i) {
    int depth = 0;
    for (; i < s.size(); i++) {
        char c = s[i];
        if (c == '"') {
            std::string ignored;
            if (!read_string(s, i, ignored)) return false;
            i--;
        } else if (c == '{' || c == '[') {
            depth++;
        } else if (c == '}' || c == ']') {
            if (--depth == 0) {
                i++;
                return true;
            }
        }
    }
    return false;
}

} // namespace

bool json::parse(const std::string& s, std::map<std::string, std::string>& out) {
    size_t i = 0;
    skip_ws(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    i++;
    while (true) {
        skip_ws(s, i);
        if (i < s.size() && s[i] == '}') return true;
        std::string key, value;
        if (!read_string(s, i, key)) return false;
        skip_ws(s, i);
        if (i >= s.size() || s[i++] != ':') return false;
        skip_ws(s, i);
        if (i >= s.size()) return false;
        if (s[i] == '"') {
            if (!read_string(s, i, value)) return false;
            out[key] = value;
        } else if (s[i] == '{' || s[i] == '[') {
            if (!skip_nested(s, i)) return false;
        } else {
            size_t start = i;
            while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ' ' && s[i] != '\n') i++;
            out[key] = s.substr(start, i - start);
        }
        skip_ws(s, i);
        if (i < s.size() && s[i] == ',') {
            i++;
            continue;
        }
        return i < s.size() && s[i] == '}';
    }
}

std::string json::quote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
        } else out += (char)c;
    }
    return out + "\"";
}
