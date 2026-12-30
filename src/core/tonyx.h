#pragma once
// TonyX service: the link to a Mac running TonyX for Mac
// (docs/tonyx/ARCHITECTURE.md, PROTOCOL.md). Owns the handshake, the app
// pairing key, the latest telemetry and its history, and the commands sent to
// the Mac. Runs on the UI thread; emits events::Event::TonyX when anything
// changes. Draws nothing: the shell gives it a view for the pairing prompt.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/tonyx_proto.h"

namespace tonyx {

void start();  // once at boot (follows settings::key::tonyx)
bool enabled();
void set_enabled(bool on);
// Battery: the shell stops advertising for the Mac while nothing uses
// Bluetooth (TonyX stays enabled; unpaused, the Mac reconnects by itself)
void set_paused(bool paused);

enum class Link {
    Off,         // TonyX is switched off
    Waiting,     // advertising, no Mac
    Handshake,   // a Mac is connected, proving its key
    Unpaired,    // connected, but this Mac has no key (pair it)
    Ready,       // authorized: telemetry flowing
};
Link link();
bool stale();              // Ready, but no system update for a while
long last_update_age_s();  // since the last system update, -1 = never
std::string mac_name();    // the connected Mac (or the paired one)
bool paired();             // a Mac key is saved
void forget();             // forget the paired Mac (drops its link)
std::string fw_note();     // why the link isn't ready, for the UI ("" when fine)

// The shell's pairing prompt: `answer(true)` lets the Mac pair
struct View {
    std::function<void(uint32_t passkey)> code;  // the BLE passkey screen (0 = hide)
    std::function<void(const std::string& mac, std::function<void(bool)> answer)> pair_request;
};
void set_view(View view);

// The app is on screen: 1 s updates instead of 5 s
void set_foreground(bool on);

// ---- Data from the Mac (valid while has_system(); kept after a disconnect) ----
using System = tonyx_proto::System;
bool has_system();
const System& system();
long mac_now();  // the Mac's clock (unix s): countdowns work before NTP
constexpr int HISTORY = 120;
const std::vector<float>& cpu_history();  // %, oldest first
const std::vector<float>& ram_history();

struct Proc {
    int pid;
    std::string name;
    float cpu;    // %
    long mem_mb;
};
const std::vector<Proc>& top_cpu();
const std::vector<Proc>& top_mem();

struct AiWindow {
    std::string label;   // "Session (5hr)", "Weekly limit"
    float pct = -1;      // used %, -1 unavailable
    long resets_at = 0;  // unix s, 0 unknown
    int minutes = -1;
    std::string reset_text;  // "Resets at 5:40 PM", in the Mac's time zone ("" unknown)
    bool estimated = false;  // computed on the Mac from local tokens, not reported by the tool
};
struct AiTokens {  // counted from the tool's own logs: activity, not quota
    bool known = false;
    long input = 0, output = 0, cache_write = 0, cache_read = 0, replies = 0;  // today
    long last5h = 0;      // input + output + cache writes in the last 5 hours
    long last_activity = 0;
    long today() const { return input + output + cache_write; }
};
struct AiProvider {
    std::string id, name, status, account, source, message, estimate;
    long synced_at = 0;
    bool show_left = false;  // "% left" (Codex) instead of "% used" (Claude)
    std::vector<AiWindow> windows;
    std::vector<std::pair<std::string, std::string>> extras;  // ("Credits", "0 credits")
    AiTokens tokens;
    // The current session (Claude Code status line)
    std::string model;
    float context_pct = -1;
    long context_tokens = -1, context_size = -1;
    long cost_cents = -1;
};
const std::vector<AiProvider>& ai();

struct Project {
    std::string id, name, kind, state, health, last_error;
    int port = -1;
    long uptime_s = -1;
    long exit_code = LONG_MIN;
};
const std::vector<Project>& projects();

struct Repo {
    std::string id, name, branch, last_commit;
    long modified = 0, ahead = -1, behind = -1;
    bool clean = true;
};
struct Job {  // a test suite, build task or workflow
    std::string id, name, state, summary, history;
    long passed = -1, failed = -1, skipped = -1, duration_ms = -1;
    bool confirm = false;
};
struct QuickApp {
    std::string id, name;
};
const std::vector<Repo>& repos();
const std::vector<Job>& suites();
const std::vector<Job>& builds();
const std::vector<Job>& workflows();
const std::vector<QuickApp>& quick_apps();

struct Context {
    std::string bundle, app, profile;  // profile: dev / browser / terminal / media / ""
    int volume = -1;                   // -1 unknown
    bool muted = false;
    std::vector<std::pair<std::string, bool>> caps;  // what the Mac can do ("media", "lock"...)
};
const Context& context();
bool can(const std::string& capability);  // unknown counts as no

// Bumped when a part changes, so pages rebuild only what changed
enum Part { P_LINK, P_SYS, P_PROCS, P_AI, P_PROJECTS, P_DEV, P_CTX, P_COUNT };
uint32_t version(Part part);

// ---- Commands to the Mac ----
// `done(status, error, data)` on the UI thread; status: "ok", "error",
// "denied", "unknown", "timeout", "offline". Commands to the same action and
// target don't overlap: a second one while the first runs is refused ("busy").
using Done = std::function<void(const std::string& status, const std::string& error, const std::string& data)>;
void command(const std::string& action, const std::string& target, const std::string& value, Done done);
bool busy(const std::string& action, const std::string& target);

} // namespace tonyx
