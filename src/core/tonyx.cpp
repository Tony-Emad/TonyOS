#include "core/tonyx.h"

#include "config.h"
#include "core/events.h"
#include "core/logs.h"
#include "core/notify.h"
#include "core/settings.h"
#include "fonts/fonts.h"
#include "hal/hal.h"
#include "lvgl.h"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <map>
#include <set>

namespace pp = tonyx_proto;

namespace tonyx {
namespace {

constexpr const char* DEVICE_NAME = "TonyX";
constexpr const char* APP = "TonyX";
constexpr uint32_t COLOR = 0x22D3EE;
constexpr uint32_t ACK_TIMEOUT_MS = 3000;
constexpr uint32_t BACKGROUND_IV = 5000;
constexpr uint32_t PAIR_TIMEOUT_MS = 60000;

// ---------- State ----------

int running = -1;  // -1 = not decided yet
bool paused = false;  // battery: not advertising while nothing uses Bluetooth
Link state = Link::Off;
View view;
bool foreground = false;
uint32_t versions[P_COUNT] = {};
std::string note;

// Session (one connected Mac)
pp::Reassembler rx_telemetry, rx_response;
uint16_t next_msg_id = 1;
std::string mac_nonce, device_nonce, session_mac;  // raw bytes; the Mac's name
uint32_t cmd_seq = 0;
bool told_auth = false, told_version = false;
uint32_t pair_asked_ms = 0;  // a pairing prompt is up since then (0 = none)
uint32_t pair_block_until = 0;
uint32_t sent_iv = 0;

// Data
bool have_sys = false;
System sys;
uint32_t sys_ms = 0;
long clock_offset = 0;  // Mac time - our time
std::vector<float> hist_cpu, hist_ram;
std::vector<Proc> procs_cpu, procs_mem;
std::vector<AiProvider> providers;
std::vector<Project> project_list;
std::vector<Repo> repo_list;
std::vector<Job> suite_list, build_list, workflow_list;
std::vector<QuickApp> app_list;
Context ctx;

// Warnings already shown: provider|window|resets_at|threshold. Saved, so a
// restart doesn't show the same warnings again on the first sync.
std::set<std::string> warned;
bool warned_loaded = false;
long mac_now_s() { return (long)time(nullptr) + clock_offset; }

void load_warned() {
    if (warned_loaded) return;
    warned_loaded = true;
    std::string all = settings::get(settings::key::tonyx_warned, "");
    size_t at = 0;
    while (at < all.size()) {
        size_t end = all.find('\n', at);
        if (end == std::string::npos) end = all.size();
        if (end > at) warned.insert(all.substr(at, end - at));
        at = end + 1;
    }
}

// Windows that already reset can't warn again with the same key: dropped
void save_warned() {
    long now = mac_now_s();
    std::string all;
    for (auto it = warned.begin(); it != warned.end();) {
        size_t a = it->find('|'), b = a == std::string::npos ? a : it->find('|', a + 1);
        long resets = b == std::string::npos ? 0 : atol(it->c_str() + b + 1);
        if (resets > 0 && resets < now) {
            it = warned.erase(it);
            continue;
        }
        if (all.size() + it->size() + 1 > 1800) break;  // NVS string limit, with room
        all += *it + "\n";
        ++it;
    }
    settings::set(settings::key::tonyx_warned, all);
}
std::map<std::string, std::string> project_states;  // id -> last state, for failure notices

// Commands
struct Pending {
    uint32_t id;
    std::string action, target, value;
    Done done;
    uint32_t sent_ms, deadline_ms;
    int tries;
    bool accepted;
};
std::vector<Pending> pending;
uint32_t next_cmd_id = 1;
lv_timer_t* tick_timer = nullptr;

uint32_t now_ms() { return lv_tick_get(); }

void changed(Part p) {
    versions[p]++;
    events::post(events::Event::TonyX);
}

void set_state(Link s, const std::string& why = "") {
    if (s == state && why == note) return;
    state = s;
    note = why;
    changed(P_LINK);
}

std::string random_bytes(size_t n) {
    std::string out;
    while (out.size() < n) {
        uint32_t r = hal::random32();
        for (int i = 0; i < 4 && out.size() < n; i++) out += (char)(r >> (8 * i));
    }
    return out;
}

std::string key() {
    std::string raw;
    return pp::from_hex(settings::get(settings::key::tonyx_key, ""), raw) && raw.size() == 32 ? raw : "";
}

void update_status() {
    std::string s(4, '\0');
    s[0] = (char)pp::VERSION;
    s[1] = (char)(key().empty() ? 0 : 1);
    s[2] = (char)(state == Link::Ready ? 1 : 0);
    hal::ph_set_status(s);
}

// ---------- Sending ----------

bool send(uint8_t type, const std::string& payload) {
    if (!hal::ph_connected()) return false;
    auto frags = pp::fragment(type, next_msg_id++, payload, hal::ph_max_fragment());
    if (frags.empty()) return false;
    for (const auto& f : frags)
        if (!hal::ph_notify(f)) return false;
    return true;
}

void send_error(const std::string& code, const std::string& msg) {
    send(pp::ERROR, pp::line({"E", code, msg}));
}

uint32_t wanted_interval() {
    int iv = settings::get_int(settings::key::tonyx_iv, 1000);
    if (iv < 500 || iv > 10000) iv = 1000;
    return foreground ? (uint32_t)iv : std::max<uint32_t>(BACKGROUND_IV, iv);
}

void send_config() {
    uint32_t iv = wanted_interval();
    if (state != Link::Ready || iv == sent_iv) return;
    if (send(pp::CONFIG, pp::line({"I", std::to_string(iv)}))) sent_iv = iv;
}

// ---------- Commands ----------

void finish(size_t i, const std::string& status, const std::string& error, const std::string& data) {
    Pending p = std::move(pending[i]);
    pending.erase(pending.begin() + i);
    logs::add("tonyx", "%s %s: %s%s%s", p.action.c_str(), p.target.c_str(), status.c_str(),
              error.empty() ? "" : " - ", error.c_str());
    if (p.done) p.done(status, error, data);
}

uint32_t result_timeout(const std::string& action) {
    return action.compare(0, 5, "proj.") == 0 ? 90000 : 10000;
}

// CMD = seq (u32 LE) | body | first 16 bytes of HMAC(key, "PDC1" | mac nonce | seq | body)
bool send_command(Pending& p) {
    std::string k = key();
    if (k.empty() || state != Link::Ready) return false;
    std::string body = pp::line({"X", std::to_string(p.id), p.action, p.target, p.value});
    uint32_t seq = ++cmd_seq;
    std::string s(4, '\0');
    for (int i = 0; i < 4; i++) s[i] = (char)(seq >> (8 * i));
    std::string mac = pp::hmac_sha256(k, "PDC1" + mac_nonce + s + body).substr(0, 16);
    p.sent_ms = now_ms();
    p.tries++;
    return send(pp::CMD, s + body + mac);
}

void fail_all(const std::string& status, const std::string& error) {
    while (!pending.empty()) finish(0, status, error, "");
}

void tick(lv_timer_t*) {
    uint32_t t = now_ms();
    for (size_t i = 0; i < pending.size();) {
        Pending& p = pending[i];
        if (!p.accepted && t - p.sent_ms > ACK_TIMEOUT_MS) {
            // Same command id again: the Mac answers a repeat without running it twice
            if (p.tries < 2 && send_command(p)) {
                i++;
                continue;
            }
            finish(i, "timeout", "The Mac didn't answer", "");
            continue;
        }
        if (p.accepted && (int32_t)(t - p.deadline_ms) > 0) {
            finish(i, "timeout", "No result from the Mac in time", "");
            continue;
        }
        i++;
    }
    if (pair_asked_ms && t - pair_asked_ms > PAIR_TIMEOUT_MS) {
        pair_asked_ms = 0;
        send(pp::PAIR_DENY, pp::line({"D", "timeout"}));
    }
    if (state == Link::Ready && have_sys && stale()) {
        static uint32_t last_stale_emit = 0;  // pages repaint the "stale" badge and its age
        if (t - last_stale_emit > 2000) {
            last_stale_emit = t;
            changed(P_LINK);
        }
    }
}

// ---------- Incoming data ----------

void push_history(std::vector<float>& h, float v) {
    if ((int)h.size() >= HISTORY) h.erase(h.begin());
    h.push_back(v);
}

void on_sys(const std::string& payload) {
    System s;
    if (!pp::parse_system(payload, s)) return;
    sys = s;
    have_sys = true;
    sys_ms = now_ms();
    if (s.mac_time) clock_offset = (long)s.mac_time - (long)time(nullptr);
    push_history(hist_cpu, s.cpu_x10 >= 0 ? s.cpu_x10 / 10.0f : 0);
    push_history(hist_ram, s.mem_total_mb ? 100.0f * s.mem_used_mb / s.mem_total_mb : 0);
    changed(P_SYS);
}

void on_procs(const std::string& payload) {
    procs_cpu.clear();
    procs_mem.clear();
    for (const auto& r : pp::records(payload)) {
        if (r[0] != "C" && r[0] != "M") continue;
        Proc p{(int)pp::num(r, 1, 0), pp::field(r, 2), (float)(pp::num(r, 3, 0) / 10.0), pp::num(r, 4, 0)};
        (r[0] == "C" ? procs_cpu : procs_mem).push_back(p);
    }
    changed(P_PROCS);
}

int warn_level() { return settings::get_int(settings::key::tonyx_warn, 3); }

void check_warnings() {
    int level = warn_level();
    if (level <= 0) return;
    load_warned();
    bool added = false;
    static const int thresholds[] = {95, 85, 70};
    for (const auto& p : providers) {
        if (p.status != "ok") continue;
        for (const auto& w : p.windows) {
            if (w.pct < 0) continue;
            for (int i = 0; i < level && i < 3; i++) {
                int th = thresholds[i];
                if (w.pct < th) continue;
                std::string k = p.id + "|" + w.label + "|" + std::to_string(w.resets_at) + "|" + std::to_string(th);
                if (warned.count(k)) break;  // the highest one crossed was shown already
                // Mark this and the lower ones: one notice per window per level
                for (int j = i; j < 3; j++)
                    warned.insert(p.id + "|" + w.label + "|" + std::to_string(w.resets_at) + "|" + std::to_string(thresholds[j]));
                added = true;
                char body[96];
                snprintf(body, sizeof body, "%s window at %.0f%%.", w.label.c_str(), w.pct);
                notify::post(APP, ICON_WARNING, th >= 95 ? 0xFF453A : th >= 85 ? 0xFF9F0A : 0xFFB800,
                             p.name + " usage " + std::to_string(th) + "%", body);
                break;
            }
        }
    }
    if (warned.size() > 200) warned.clear();
    if (added) save_warned();
}

void on_ai(const std::string& payload) {
    std::vector<AiProvider> list;
    for (const auto& r : pp::records(payload)) {
        if (r[0] == "P") {
            AiProvider p;
            p.id = pp::field(r, 1);
            p.name = pp::field(r, 2);
            p.status = pp::field(r, 3);
            p.account = pp::field(r, 4);
            p.synced_at = pp::num(r, 5, 0);
            p.source = pp::field(r, 6);
            p.message = pp::field(r, 7);
            p.show_left = pp::field(r, 8) == "left";
            list.push_back(p);
        } else if (!list.empty()) {
            AiProvider* p = nullptr;
            for (auto& x : list)
                if (x.id == pp::field(r, 1)) p = &x;
            if (!p) continue;
            const std::string& t = r[0];
            if (t == "E") {
                p->estimate = pp::field(r, 2);
            } else if (t == "L") {
                AiWindow w;
                w.label = pp::field(r, 2);
                long pct = pp::num(r, 3, -1);
                w.pct = pct < 0 ? -1 : pct / 10.0f;
                w.resets_at = pp::num(r, 4, 0);
                w.minutes = (int)pp::num(r, 5, -1);
                w.reset_text = pp::field(r, 6);
                w.estimated = pp::field(r, 7) == "est";
                p->windows.push_back(w);
            } else if (t == "X") {
                p->extras.push_back({pp::field(r, 2), pp::field(r, 3)});
            } else if (t == "T") {
                AiTokens& k = p->tokens;
                k.known = true;
                k.input = pp::num(r, 2, 0);
                k.output = pp::num(r, 3, 0);
                k.cache_write = pp::num(r, 4, 0);
                k.cache_read = pp::num(r, 5, 0);
                k.replies = pp::num(r, 6, 0);
                k.last5h = pp::num(r, 7, 0);
                k.last_activity = pp::num(r, 8, 0);
            } else if (t == "S") {
                p->model = pp::field(r, 2);
                long c = pp::num(r, 3, -1);
                p->context_pct = c < 0 ? -1 : c / 10.0f;
                p->context_tokens = pp::num(r, 4, -1);
                p->context_size = pp::num(r, 5, -1);
                p->cost_cents = pp::num(r, 6, -1);
            }
        }
    }
    providers = std::move(list);
    check_warnings();
    changed(P_AI);
}

void on_projects(const std::string& payload) {
    std::vector<Project> list;
    for (const auto& r : pp::records(payload)) {
        if (r[0] != "P") continue;
        Project p;
        p.id = pp::field(r, 1);
        p.name = pp::field(r, 2);
        p.kind = pp::field(r, 3);
        p.state = pp::field(r, 4);
        p.port = (int)pp::num(r, 5, -1);
        p.uptime_s = pp::num(r, 6, -1);
        p.exit_code = pp::field(r, 7) == "-" || pp::field(r, 7).empty() ? LONG_MIN : pp::num(r, 7, 0);
        p.health = pp::field(r, 8);
        p.last_error = pp::field(r, 9);
        // A project that was running and failed: tell the user once
        auto it = project_states.find(p.id);
        if (it != project_states.end() && it->second != "failed" && p.state == "failed")
            notify::post(APP, ICON_WARNING, 0xFF453A, p.name + " stopped",
                         p.last_error.empty() ? "The project failed on the Mac." : p.last_error);
        project_states[p.id] = p.state;
        list.push_back(std::move(p));
    }
    project_list = std::move(list);
    changed(P_PROJECTS);
}

Job job(const pp::Record& r) {
    Job j;
    j.id = pp::field(r, 1);
    j.name = pp::field(r, 2);
    j.state = pp::field(r, 3);
    return j;
}

void on_dev(const std::string& payload) {
    repo_list.clear();
    suite_list.clear();
    build_list.clear();
    workflow_list.clear();
    app_list.clear();
    for (const auto& r : pp::records(payload)) {
        const std::string& t = r[0];
        if (t == "G") {
            Repo g;
            g.id = pp::field(r, 1);
            g.name = pp::field(r, 2);
            g.branch = pp::field(r, 3);
            g.modified = pp::num(r, 4, 0);
            g.ahead = pp::num(r, 5, -1);
            g.behind = pp::num(r, 6, -1);
            g.last_commit = pp::field(r, 7);
            g.clean = pp::field(r, 8) != "0";
            repo_list.push_back(g);
        } else if (t == "Q") {
            Job j = job(r);
            j.passed = pp::num(r, 4);
            j.failed = pp::num(r, 5);
            j.skipped = pp::num(r, 6);
            j.duration_ms = pp::num(r, 7);
            j.summary = pp::field(r, 8);
            suite_list.push_back(j);
        } else if (t == "B") {
            Job j = job(r);
            j.duration_ms = pp::num(r, 4);
            j.summary = pp::field(r, 5);
            j.history = pp::field(r, 6);
            build_list.push_back(j);
        } else if (t == "W") {
            Job j = job(r);
            j.confirm = pp::field(r, 4) == "1";
            workflow_list.push_back(j);
        } else if (t == "A") {
            app_list.push_back({pp::field(r, 1), pp::field(r, 2)});
        }
    }
    changed(P_DEV);
}

void on_ctx(const std::string& payload) {
    Context c;
    for (const auto& r : pp::records(payload)) {
        if (r[0] == "F") {
            c.bundle = pp::field(r, 1);
            c.app = pp::field(r, 2);
            c.profile = pp::field(r, 3);
        } else if (r[0] == "V") {
            c.volume = (int)pp::num(r, 1, -1);
            c.muted = pp::field(r, 2) == "1";
        } else if (r[0] == "K") {
            c.caps.push_back({pp::field(r, 1), pp::field(r, 2) == "1"});
        }
    }
    ctx = std::move(c);
    changed(P_CTX);
}

void on_ack(const std::string& payload) {
    size_t nl = payload.find('\n');
    auto head = pp::records(payload.substr(0, nl));
    if (head.empty() || head[0][0] != "K") return;
    uint32_t id = (uint32_t)pp::num(head[0], 1, 0);
    std::string status = pp::field(head[0], 2), error = pp::field(head[0], 3);
    std::string data = nl == std::string::npos ? "" : payload.substr(nl + 1);
    for (size_t i = 0; i < pending.size(); i++) {
        if (pending[i].id != id) continue;
        if (status == "accepted") {
            pending[i].accepted = true;
            pending[i].deadline_ms = now_ms() + result_timeout(pending[i].action);
        } else {
            finish(i, status, error, data);
        }
        return;
    }
}

// ---------- Handshake and pairing ----------

void on_hello(const pp::Record& r) {
    std::string nonce;
    if (pp::num(r, 1, 0) != pp::VERSION || !pp::from_hex(pp::field(r, 4), nonce) || nonce.size() != 16) {
        send_error("proto", "Protocol version 1 needed");
        return;
    }
    fail_all("offline", "The Mac reconnected");
    session_mac = pp::field(r, 3).substr(0, 48);
    mac_nonce = nonce;
    device_nonce = random_bytes(16);
    cmd_seq = 0;
    sent_iv = 0;
    told_auth = false;
    bool known = !key().empty() && pp::field(r, 5) == settings::get(settings::key::tonyx_kid, "");
    send(pp::WELCOME, pp::line({"W", std::to_string(pp::VERSION), OS_VERSION, known ? "1" : "0",
                                pp::to_hex(device_nonce), std::to_string(wanted_interval())}));
    set_state(known ? Link::Handshake : Link::Unpaired, known ? "" : "This Mac isn't paired yet");
    update_status();
    logs::add("tonyx", "hello from %s (app %s)%s", session_mac.c_str(), pp::field(r, 2).c_str(),
              known ? "" : ", not paired");
}

void on_auth(const pp::Record& r) {
    std::string k = key(), got;
    if (k.empty() || device_nonce.empty() || !pp::from_hex(pp::field(r, 1), got)) {
        send(pp::READY, pp::line({"R", "0", "not paired"}));
        set_state(Link::Unpaired, "This Mac isn't paired yet");
        return;
    }
    std::string want = pp::hmac_sha256(k, "PDA1" + device_nonce + mac_nonce);
    device_nonce.clear();  // one try per challenge: a replay needs a new HELLO
    if (!pp::equal_ct(got, want)) {
        send(pp::READY, pp::line({"R", "0", "bad key"}));
        set_state(Link::Unpaired, "The Mac's key doesn't match: pair it again");
        logs::add("tonyx", "auth failed from %s", session_mac.c_str());
        return;
    }
    send(pp::READY, pp::line({"R", "1", ""}));
    set_state(Link::Ready);
    update_status();
    send_config();
    logs::add("tonyx", "%s authorized", session_mac.c_str());
}

void on_pair_request(const pp::Record& r) {
    uint32_t t = now_ms();
    if (pair_asked_ms || (int32_t)(pair_block_until - t) > 0) return;  // one prompt at a time, no flooding
    if (!view.pair_request) {
        send(pp::PAIR_DENY, pp::line({"D", "no screen"}));
        return;
    }
    std::string name = pp::field(r, 1).substr(0, 48);
    if (name.empty()) name = session_mac;
    pair_asked_ms = t ? t : 1;
    auto answer = [name](bool yes) {
        if (!pair_asked_ms) return;  // timed out or disconnected meanwhile
        pair_asked_ms = 0;
        if (!yes || !hal::ph_connected()) {
            pair_block_until = now_ms() + 10000;
            send(pp::PAIR_DENY, pp::line({"D", "declined"}));
            return;
        }
        std::string k = random_bytes(32);
        std::string kid = pp::to_hex(pp::sha256(k).substr(0, 8));
        settings::set(settings::key::tonyx_key, pp::to_hex(k));
        settings::set(settings::key::tonyx_kid, kid);
        settings::set(settings::key::tonyx_mac, name);
        // The Mac's bonded Bluetooth identity: the same Mac pairs again without the prompt
        std::string peer = hal::ph_peer();
        if (!peer.empty()) settings::set(settings::key::tonyx_peer, peer);
        // Sent once, over the encrypted link; the Mac keeps it in its Keychain
        send(pp::PAIR_KEY, pp::line({"K", pp::to_hex(k), kid}));
        update_status();
        logs::add("tonyx", "paired with %s", name.c_str());
        changed(P_LINK);
    };
    // Allowed before (same bonded Bluetooth identity, which the passkey pairing
    // proved): it lost its key (new install, Keychain reset), give it a new one
    std::string peer = hal::ph_peer(), allowed = settings::get(settings::key::tonyx_peer, "");
    if (!peer.empty() && peer == allowed) {
        logs::add("tonyx", "%s was allowed before: paired again without asking", name.c_str());
        answer(true);
        notify::post(APP, ICON_CHECK_CIRCLE, COLOR, "Mac reconnected", name + " was paired again automatically.");
        return;
    }
    view.pair_request(name, [answer](bool yes) {
        answer(yes);
        if (yes) notify::post(APP, ICON_CHECK_CIRCLE, COLOR, "Mac paired", "It can now show its data here.");
    });
}

void on_message(hal::PhChannel ch, const pp::Message& m) {
    auto first = [&]() { auto r = pp::records(m.payload); return r.empty() ? pp::Record{""} : r[0]; };
    if (ch == hal::PhChannel::Response) {
        switch (m.type) {
        case pp::HELLO: return on_hello(first());
        case pp::AUTH: return on_auth(first());
        case pp::PAIR_REQ: return on_pair_request(first());
        case pp::ACK: if (state == Link::Ready) on_ack(m.payload); return;
        case pp::ERROR: logs::add("tonyx", "Mac error: %s", pp::clean(m.payload).c_str()); return;
        default: return;
        }
    }
    if (state != Link::Ready) {  // nothing is shown before the Mac proved its key
        if (!told_auth) send_error("auth", "Not authorized");
        told_auth = true;
        return;
    }
    // The Mac repeats unchanged lists now and then: pages only rebuild on a real change
    static std::map<uint8_t, std::string> last;
    if (m.type != pp::SYS) {
        std::string& prev = last[m.type];
        if (prev == m.payload && m.type != pp::AI) return;  // AI: countdowns / warnings recheck
        prev = m.payload;
    }
    switch (m.type) {
    case pp::SYS: return on_sys(m.payload);
    case pp::PROCS: return on_procs(m.payload);
    case pp::AI: return on_ai(m.payload);
    case pp::PROJECTS: return on_projects(m.payload);
    case pp::DEV: return on_dev(m.payload);
    case pp::CTX: return on_ctx(m.payload);
    default: return;
    }
}

void on_fragment(hal::PhChannel ch, const std::string& frag) {
    pp::Message m;
    auto& r = ch == hal::PhChannel::Telemetry ? rx_telemetry : rx_response;
    auto res = r.feed(frag, now_ms(), m);
    if (res == pp::Reassembler::Result::BadVersion && !told_version) {
        told_version = true;
        send_error("proto", "Protocol version 1 needed");
    }
    if (res == pp::Reassembler::Result::Done) on_message(ch, m);
}

void on_link(bool connected) {
    rx_telemetry.reset();
    rx_response.reset();
    if (connected) {
        told_version = false;
        set_state(Link::Handshake, "Waiting for the Mac");
        logs::add("tonyx", "Mac connected");
        return;
    }
    fail_all("offline", "The Mac disconnected");
    pair_asked_ms = 0;
    mac_nonce.clear();
    device_nonce.clear();
    if (running == 1) set_state(Link::Waiting);
    update_status();
    logs::add("tonyx", "Mac disconnected");
}

void follow_switch() {
    int want = settings::get_int(settings::key::tonyx, 0) && !paused ? 1 : 0;
    if (want == running) return;
    running = want;
    if (want) {
        hal::ph_start(DEVICE_NAME, on_fragment, on_link, [](uint32_t k) { if (view.code) view.code(k); });
        set_state(hal::ph_connected() ? Link::Handshake : Link::Waiting);
        update_status();
        logs::add("tonyx", "on, visible as %s", DEVICE_NAME);
    } else {
        hal::ph_stop();
        on_link(false);
        set_state(Link::Off);
        logs::add("tonyx", paused ? "paused to save battery" : "off");
    }
}

} // namespace

// ---------- Public ----------

void start() {
    if (!tick_timer) tick_timer = lv_timer_create(tick, 250, nullptr);
    follow_switch();
}

bool enabled() { return settings::get_int(settings::key::tonyx, 0) != 0; }  // the switch (also while paused)

void set_paused(bool p) {
    if (p == paused) return;
    paused = p;
    follow_switch();
}

void set_enabled(bool on) {
    settings::set_int(settings::key::tonyx, on ? 1 : 0);
    follow_switch();
}

Link link() { return state; }

bool stale() {
    if (state != Link::Ready || !have_sys) return state == Link::Ready;  // ready, nothing yet
    uint32_t limit = std::max<uint32_t>(sent_iv ? sent_iv : 1000, 1000) * 3 + 2000;
    return now_ms() - sys_ms > limit;
}

long last_update_age_s() { return have_sys ? (long)((now_ms() - sys_ms) / 1000) : -1; }

std::string mac_name() {
    if (!session_mac.empty() && state != Link::Waiting && state != Link::Off) return session_mac;
    return settings::get(settings::key::tonyx_mac, "");
}

bool paired() { return !key().empty(); }

void forget() {
    settings::set(settings::key::tonyx_key, "");
    settings::set(settings::key::tonyx_kid, "");
    settings::set(settings::key::tonyx_mac, "");
    settings::set(settings::key::tonyx_peer, "");  // the next pairing asks again
    warned.clear();
    settings::set(settings::key::tonyx_warned, "");
    if (hal::ph_connected()) hal::ph_disconnect();
    update_status();
    changed(P_LINK);
    logs::add("tonyx", "paired Mac forgotten");
}

std::string fw_note() { return note; }

void set_view(View v) { view = std::move(v); }

void set_foreground(bool on) {
    foreground = on;
    send_config();
}

bool has_system() { return have_sys; }
const System& system() { return sys; }
long mac_now() { return (long)time(nullptr) + clock_offset; }
const std::vector<float>& cpu_history() { return hist_cpu; }
const std::vector<float>& ram_history() { return hist_ram; }
const std::vector<Proc>& top_cpu() { return procs_cpu; }
const std::vector<Proc>& top_mem() { return procs_mem; }
const std::vector<AiProvider>& ai() { return providers; }
const std::vector<Project>& projects() { return project_list; }
const std::vector<Repo>& repos() { return repo_list; }
const std::vector<Job>& suites() { return suite_list; }
const std::vector<Job>& builds() { return build_list; }
const std::vector<Job>& workflows() { return workflow_list; }
const std::vector<QuickApp>& quick_apps() { return app_list; }
const Context& context() { return ctx; }

bool can(const std::string& capability) {
    for (const auto& [k, v] : ctx.caps)
        if (k == capability) return v;
    return false;
}

uint32_t version(Part part) { return versions[part]; }

bool busy(const std::string& action, const std::string& target) {
    for (const auto& p : pending)
        if (p.action == action && p.target == target) return true;
    return false;
}

void command(const std::string& action, const std::string& target, const std::string& value, Done done) {
    if (state != Link::Ready) {
        if (done) done("offline", "The Mac isn't connected", "");
        return;
    }
    if (busy(action, target)) {
        if (done) done("busy", "Already running", "");
        return;
    }
    if (pending.size() >= 8) {
        if (done) done("busy", "Too many commands waiting", "");
        return;
    }
    pending.push_back({next_cmd_id++, action, target, value, std::move(done), 0, 0, 0, false});
    if (!send_command(pending.back())) {
        // Couldn't go out now (buffers full): the tick resends it like a lost one
        pending.back().sent_ms = now_ms();
    }
}

} // namespace tonyx
