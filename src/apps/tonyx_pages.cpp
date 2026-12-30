// TonyX list tabs: AI usage, Projects, Developer, the Home profile card
// and media controls. Each builder draws the current tonyx:: data into an
// empty container; tonyx_app.cpp rebuilds it when that data changes.
#include "apps/tonyx_ui.h"
#include "core/events.h"
#include "core/tonyx.h"
#include "core/settings.h"
#include "fonts/fonts.h"
#include "shell/os.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <memory>

using namespace tonyx_ui;

namespace {

lv_obj_t* spacer(lv_obj_t* parent) {
    lv_obj_t* f = ui::box(parent);
    lv_obj_set_size(f, 1, 1);  // LVGL's default object size would make the row ~100 px tall
    lv_obj_set_flex_grow(f, 1);
    return f;
}

// Sends a command; `label` names it in the result toast
void run(const std::string& action, const std::string& target, const std::string& label,
         const std::string& value = "") {
    tonyx::command(action, target, value, [label](const std::string& st, const std::string& err, const std::string&) {
        report(label, st, err);
    });
}

void run_confirmed(const std::string& action, const std::string& target, const std::string& label,
                   const std::string& question, const std::string& detail) {
    ui::confirm(question.c_str(), detail.c_str(), [action, target, label] { run(action, target, label); });
}

uint32_t state_color(const std::string& s) {
    if (s == "running" || s == "starting") return s == "running" ? GREEN : AMBER;
    if (s == "ok") return GREEN;
    if (s == "failed") return RED;
    return GRAY;
}

std::string state_text(const std::string& s) {
    if (s == "running") return "Running";
    if (s == "starting") return "Starting";
    if (s == "stopping") return "Stopping";
    if (s == "failed") return "Failed";
    if (s == "ok") return "Passed";
    if (s == "stopped") return "Stopped";
    if (s == "idle" || s.empty()) return "Idle";
    return s;
}

lv_obj_t* empty(lv_obj_t* parent, const char* icon, const char* title, const char* hint) {
    return ui::empty_state(parent, icon, title, hint);
}

} // namespace

// ---------- AI usage ----------
// One card per provider, laid out like the tools' own usage panels:
// "Session (5hr)  62%" / bar / "Resets at 5:40 PM" (Claude), "5-hour limit
// 100% left" and Credits (Codex), then tokens counted from the local logs.

namespace {

lv_obj_t* kv_row(lv_obj_t* parent, const std::string& k, const std::string& v, lv_color_t vc, const lv_font_t* font) {
    lv_obj_t* r = row(parent, 8);
    text(r, k, theme::p().text, font);
    spacer(r);
    text(r, v, vc, font);
    return r;
}

lv_obj_t* divider(lv_obj_t* parent) {
    lv_obj_t* d = ui::box(parent);
    lv_obj_set_size(d, lv_pct(100), 1);
    lv_obj_set_style_bg_color(d, theme::p().outline, 0);
    lv_obj_set_style_bg_opa(d, 140, 0);
    lv_obj_set_style_margin_ver(d, 4, 0);
    return d;
}

// Token cell: big number over a caption
void token_cell(lv_obj_t* grid, const char* name, long v, uint32_t color) {
    lv_obj_t* c = col(grid, 0);
    lv_obj_set_flex_grow(c, 0);
    lv_obj_set_width(c, lv_pct(31));
    text(c, tokens(v), lv_color_hex(color), FONT_TITLE_S);
    caption(c, name);
}

} // namespace

void tonyx_pages::build_ai(lv_obj_t* pg) {
    auto& p = theme::p();
    const auto& list = tonyx::ai();
    if (list.empty()) {
        empty(pg, ICON_SPEED, "No AI usage yet",
              "TonyX for Mac reports Claude Code and Codex once it is connected.");
        return;
    }
    long now = tonyx::mac_now();
    for (const auto& a : list) {
        lv_obj_t* card = panel(pg);
        lv_obj_set_style_pad_row(card, 6, 0);
        lv_obj_t* head = row(card, 8);
        text(head, a.name, p.text, FONT_TITLE);
        spacer(head);
        bool has_limits = false;
        for (const auto& w : a.windows) has_limits |= w.pct >= 0;
        uint32_t sc = a.status == "stale" ? AMBER : a.status == "error" ? RED : has_limits ? GREEN : a.tokens.known ? CYAN : GRAY;
        chip(head, a.status == "stale" ? "Old data" : a.status == "error" ? "Error" : has_limits ? "Live" : a.tokens.known ? "Tokens only" : "Unavailable", sc);
        if (!a.account.empty()) text(card, "Usage source: " + a.account, p.text_dim, FONT_SMALL);

        // Limits
        if (!a.windows.empty()) {
            divider(card);
            caption(card, "Usage");
        }
        for (const auto& w : a.windows) {
            lv_obj_t* r = row(card, 8);
            lv_obj_set_style_margin_top(r, 4, 0);
            text(r, w.label, p.text, FONT_LABEL);
            if (w.estimated) chip(r, "Estimate", GRAY);
            spacer(r);
            if (w.pct < 0) {
                text(r, w.estimated ? "Calibrate on the Mac" : "Quota unavailable", p.text_dim, FONT_SMALL);
                continue;
            }
            uint32_t c = level(w.pct);
            text(r, (w.estimated ? "~" : "") + (a.show_left ? fmt("%.0f%% left", 100 - w.pct) : fmt("%.0f%%", w.pct)),
                 w.pct >= 70 ? lv_color_hex(c) : p.text, FONT_LABEL);
            bool first = &w == &a.windows.front();
            uint32_t bc = a.id == "claude" ? (first ? CLAUDE : 0xA1A1AA) : GREEN;
            if (w.pct >= 85) bc = RED;
            lv_obj_t* b = hbar(card, bc, 8);
            lv_bar_set_value(b, 0, LV_ANIM_OFF);
            set_bar(b, a.show_left ? 100 - w.pct : w.pct, bc);  // grows in
            std::string rs = !w.reset_text.empty() ? w.reset_text : countdown(w.resets_at, now);
            std::string cd = w.resets_at > now ? countdown(w.resets_at, now) : "";
            if (!w.reset_text.empty() && w.resets_at > now) rs += "  -  in " + duration(w.resets_at - now);
            if (!rs.empty()) text(card, rs, p.text_dim, FONT_SMALL);
        }
        for (const auto& [k, v] : a.extras) kv_row(card, k, v, p.text, FONT_LABEL);

        // Tokens (counted on the Mac from the tool's own logs)
        if (a.tokens.known) {
            divider(card);
            lv_obj_t* th = row(card, 8);
            caption(th, "Tokens today");
            spacer(th);
            text(th, std::to_string(a.tokens.replies) + " replies", p.text_dim, FONT_SMALL);
            lv_obj_t* grid = row(card, 0);
            lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
            lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
            lv_obj_set_style_pad_row(grid, 8, 0);
            token_cell(grid, "Total", a.tokens.today(), VIOLET);
            token_cell(grid, "Input", a.tokens.input, CYAN);
            token_cell(grid, "Output", a.tokens.output, GREEN);
            token_cell(grid, "Cache write", a.tokens.cache_write, AMBER);
            token_cell(grid, "Cache read", a.tokens.cache_read, GRAY);
            token_cell(grid, "Last 5 hours", a.tokens.last5h, VIOLET);
            text(card, "Counted from local logs: activity, not your plan's quota.", p.text_dim, FONT_SMALL, true);
        }

        // Current session (Claude Code status line)
        if (!a.model.empty() || a.context_pct >= 0 || a.cost_cents >= 0) {
            divider(card);
            caption(card, "Current session");
            if (!a.model.empty()) kv_row(card, "Model", a.model, p.text, FONT_BODY);
            if (a.context_pct >= 0) {
                std::string v = fmt("%.0f%%", a.context_pct);
                if (a.context_tokens > 0 && a.context_size > 0) v += " (" + tokens(a.context_tokens) + " / " + tokens(a.context_size) + ")";
                kv_row(card, "Context", v, lv_color_hex(level(a.context_pct)), FONT_BODY);
                lv_obj_t* b = hbar(card, VIOLET, 6);
                set_bar(b, a.context_pct, level(a.context_pct));
            }
            if (a.cost_cents >= 0) kv_row(card, "Session cost (est.)", fmt("$%.2f", a.cost_cents / 100.0), p.text, FONT_BODY);
        }

        if (!a.message.empty()) text(card, a.message, lv_color_hex(a.status == "error" ? RED : AMBER), FONT_SMALL, true);
        if (!a.estimate.empty()) text(card, "Local estimate (not quota): " + a.estimate, lv_color_hex(VIOLET), FONT_SMALL, true);
        std::string foot = "Source: " + (a.source.empty() ? std::string("--") : a.source);
        if (a.synced_at > 0) foot += " - updated " + ago(now - a.synced_at);
        text(card, foot, p.text_dim, FONT_SMALL, true);
    }
    lv_obj_t* b = action(pg, "Refresh now", CYAN, [] { run("refresh", "ai", "AI refresh"); });
    lv_obj_set_width(b, lv_pct(100));
}

// ---------- Projects ----------

namespace {

void build_logs(lv_obj_t* c, const std::string& id, const std::string& name) {
    auto& p = theme::p();
    lv_obj_t* box = panel(c);
    lv_obj_t* status = text(box, "Loading logs from the Mac...", p.text_dim, FONT_BODY, true);
    auto alive = std::make_shared<bool>(true);
    ui::on_event(box, LV_EVENT_DELETE, [alive](lv_event_t*) { *alive = false; });
    auto load = [box, status, alive, id]() {
        tonyx::command("proj.logs", id, "", [box, status, alive](const std::string& st, const std::string& err,
                                                                   const std::string& data) {
            if (!*alive) return;
            if (st != "ok") {
                lv_label_set_text(status, ("Couldn't load the logs: " + (err.empty() ? st : err)).c_str());
                return;
            }
            lv_obj_clean(box);
            if (data.empty()) {
                text(box, "No output yet.", theme::p().text_dim, FONT_BODY);
                return;
            }
            // One label per line keeps long logs cheap to lay out
            size_t at = 0;
            int lines = 0;
            while (at < data.size() && lines < 80) {
                size_t nl = data.find('\n', at);
                if (nl == std::string::npos) nl = data.size();
                std::string l = data.substr(at, nl - at);
                bool bad = l.find("rror") != std::string::npos || l.find("ERR") != std::string::npos;
                text(box, l.empty() ? " " : l, bad ? lv_color_hex(RED) : theme::p().text, FONT_SMALL, true);
                at = nl + 1;
                lines++;
            }
        });
    };
    load();
    lv_obj_t* b = action(c, "Reload", CYAN, load);
    lv_obj_set_width(b, lv_pct(100));
    (void)name;
}

} // namespace

void tonyx_pages::build_projects(lv_obj_t* pg) {
    auto& p = theme::p();
    const auto& list = tonyx::projects();
    if (list.empty()) {
        empty(pg, ICON_FOLDER, "No projects",
              "Register projects in TonyX for Mac (Settings > Projects). Commands are set up on the Mac only.");
        return;
    }
    for (const auto& x : list) {
        lv_obj_t* card = panel(pg);
        lv_obj_t* head = row(card, 8);
        dot(head, 10, state_color(x.state));
        lv_obj_t* n = text(head, x.name, p.text, FONT_TITLE_S);
        lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_width(n, 220, 0);
        if (!x.kind.empty()) chip(head, x.kind, VIOLET);
        spacer(head);
        chip(head, state_text(x.state), state_color(x.state));

        lv_obj_t* info = row(card, 16);
        auto fact = [&](const char* k, const std::string& v) {
            lv_obj_t* c2 = col(info, 0);
            lv_obj_set_flex_grow(c2, 0);
            lv_obj_set_width(c2, LV_SIZE_CONTENT);
            caption(c2, k);
            text(c2, v, p.text, FONT_LABEL);
        };
        fact("Port", x.port > 0 ? std::to_string(x.port) : "--");
        fact("Uptime", x.state == "running" ? duration(x.uptime_s) : "--");
        fact("Health", x.health.empty() || x.health == "na" ? "--" : x.health == "ok" ? "OK" : "Failing");
        if (x.exit_code != LONG_MIN && x.state != "running") fact("Exit", std::to_string(x.exit_code));

        if (!x.last_error.empty()) text(card, x.last_error, lv_color_hex(RED), FONT_SMALL, true);

        lv_obj_t* btns = row(card, 8);
        lv_obj_set_style_margin_top(btns, 4, 0);
        std::string id = x.id, name = x.name;
        bool running = x.state == "running" || x.state == "starting";
        bool waiting = tonyx::busy("proj.start", id) || tonyx::busy("proj.stop", id) || tonyx::busy("proj.restart", id);
        if (!running) {
            lv_obj_t* b = action(btns, waiting ? "Starting..." : "Start", GREEN,
                                 [id, name] { run("proj.start", id, name + " start"); }, true);
            enable(b, !waiting);
        } else {
            lv_obj_t* s = action(btns, "Stop", RED, [id, name] {
                run_confirmed("proj.stop", id, name + " stop", "Stop " + name + "?",
                              "TonyX for Mac stops the process it started (and its children). Other processes are never touched.");
            });
            lv_obj_t* r = action(btns, "Restart", AMBER, [id, name] {
                run_confirmed("proj.restart", id, name + " restart", "Restart " + name + "?", "It stops, then starts again.");
            });
            enable(s, !waiting);
            enable(r, !waiting);
        }
        spacer(btns);
        action(btns, "Logs", CYAN, [id, name] {
            std::string title = "Logs: " + name;
            os::push(title.c_str(), [id, name](lv_obj_t* c) { build_logs(c, id, name); });
        });
    }
}

// ---------- Developer ----------

void tonyx_pages::build_media(lv_obj_t* parent) {
    auto& p = theme::p();
    const auto& ctx = tonyx::context();
    lv_obj_t* card = panel(parent);
    lv_obj_t* head = row(card);
    caption(head, "Media");
    spacer(head);
    if (!tonyx::can("media")) {
        text(card, "Needs Accessibility permission for TonyX for Mac on the Mac (System Settings > Privacy).",
             p.text_dim, FONT_SMALL, true);
        return;
    }
    lv_obj_t* r = row(card, 14);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* prev = icon_button(r, ICON_SKIP_NEXT, 0, [] { run("media.prev", "", "Previous"); }, 52);
    lv_obj_t* icon = lv_obj_get_child(prev, 0);
    lv_obj_set_style_transform_scale_x(icon, -256, 0);  // the next-track glyph, mirrored
    lv_obj_update_layout(icon);
    lv_obj_set_style_transform_pivot_x(icon, lv_obj_get_width(icon) / 2, 0);
    icon_button(r, ICON_PLAY_ARROW, CYAN, [] { run("media.toggle", "", "Play / pause"); }, 64);
    icon_button(r, ICON_SKIP_NEXT, 0, [] { run("media.next", "", "Next"); }, 52);
    if (ctx.volume >= 0) {
        lv_obj_t* vr = row(card, 10);
        icon_button(vr, ctx.muted ? ICON_NOTIFICATIONS_OFF : ICON_MUSIC_NOTE, ctx.muted ? RED : 0,
                    [] { run("media.mute", "", "Mute"); }, 40);
        lv_obj_t* s = lv_slider_create(vr);
        lv_obj_set_height(s, 8);
        lv_obj_set_flex_grow(s, 1);
        lv_obj_set_style_margin_hor(s, 10, 0);
        lv_slider_set_range(s, 0, 100);
        lv_slider_set_value(s, ctx.volume, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s, p.surface3, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s, lv_color_hex(CYAN), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(s, lv_color_hex(CYAN), LV_PART_KNOB);
        ui::on_event(s, LV_EVENT_RELEASED, [s](lv_event_t*) {
            run("media.volume", "", "Volume", std::to_string(lv_slider_get_value(s)));
        });
        text(vr, std::to_string(ctx.volume) + "%", p.text_dim, FONT_SMALL);
    }
}

void tonyx_pages::build_profile(lv_obj_t* parent) {
    if (!settings::get_int(settings::key::tonyx_profiles, 1) || tonyx::link() != tonyx::Link::Ready) return;
    auto& p = theme::p();
    const auto& ctx = tonyx::context();
    if (ctx.app.empty()) return;
    lv_obj_t* card = panel(parent);
    lv_obj_t* head = row(card, 8);
    caption(head, "On the Mac");
    spacer(head);
    const std::string& pr = ctx.profile;
    std::string pname = pr == "dev" ? "Developer" : pr == "browser" ? "Browser" : pr == "terminal" ? "Terminal"
                        : pr == "media" ? "Media" : "";
    if (!pname.empty()) chip(head, pname, VIOLET);
    text(card, ctx.app, p.text, FONT_TITLE_S);

    lv_obj_t* r = row(card, 8);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(r, 8, 0);
    if (pr == "browser") {
        if (!tonyx::can("keys")) {
            text(card, "Shortcuts need Accessibility permission for TonyX for Mac.", p.text_dim, FONT_SMALL, true);
            return;
        }
        action(r, "Back", CYAN, [] { run("nav.back", "", "Back"); });
        action(r, "Forward", CYAN, [] { run("nav.forward", "", "Forward"); });
        action(r, "Reload", CYAN, [] { run("nav.reload", "", "Reload"); });
        action(r, "New tab", CYAN, [] { run("nav.newtab", "", "New tab"); });
    } else if (pr == "media") {
        lv_obj_delete(r);
        lv_obj_delete(card);
        build_media(parent);
    } else if (pr == "dev") {
        int n = 0;
        for (const auto& b : tonyx::builds()) {
            if (n++ >= 2) break;
            std::string id = b.id, name = b.name;
            action(r, ("Build: " + name).c_str(), AMBER, [id, name] { run("build.run", id, name); });
        }
        for (const auto& q : tonyx::suites()) {
            if (n++ >= 3) break;
            std::string id = q.id, name = q.name;
            action(r, ("Test: " + name).c_str(), VIOLET, [id, name] { run("qa.run", id, name); });
        }
        if (!n) text(card, "Register builds and test suites in TonyX for Mac for shortcuts here.", p.text_dim, FONT_SMALL, true);
    } else if (pr == "terminal") {
        int n = 0;
        for (const auto& w : tonyx::workflows()) {
            if (n++ >= 4) break;
            std::string id = w.id, name = w.name;
            bool confirm = w.confirm;
            action(r, name.c_str(), CYAN, [id, name, confirm] {
                if (confirm) run_confirmed("wf.run", id, name, "Run " + name + "?", "It runs on the Mac as set up there.");
                else run("wf.run", id, name);
            });
        }
        if (!n) text(card, "Register workflows in TonyX for Mac for shortcuts here.", p.text_dim, FONT_SMALL, true);
    } else {
        lv_obj_delete(r);
    }
}

namespace {

void job_card(lv_obj_t* parent, const tonyx::Job& j, const char* run_action, const char* stop_action, bool tests) {
    auto& p = theme::p();
    lv_obj_t* card = panel(parent);
    lv_obj_t* head = row(card, 8);
    dot(head, 10, state_color(j.state));
    lv_obj_t* n = text(head, j.name, p.text, FONT_LABEL);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(n, 200, 0);
    spacer(head);
    chip(head, state_text(j.state), state_color(j.state));
    std::string facts;
    if (tests && j.passed >= 0)
        facts = std::to_string(j.passed) + " passed, " + std::to_string(j.failed) + " failed, " + std::to_string(j.skipped) + " skipped";
    if (j.duration_ms >= 0) facts += (facts.empty() ? "" : " - ") + fmt("%.1f s", j.duration_ms / 1000.0);
    if (!facts.empty()) text(card, facts, p.text_dim, FONT_SMALL);
    if (!j.history.empty()) {
        lv_obj_t* h = row(card, 4);
        caption(h, "History");
        for (char c : j.history) dot(h, 8, c == 's' ? GREEN : RED);
    }
    if (!j.summary.empty()) text(card, j.summary, j.state == "failed" ? lv_color_hex(RED) : p.text_dim, FONT_SMALL, true);
    lv_obj_t* btns = row(card, 8);
    std::string id = j.id, name = j.name;
    std::string ra = run_action, sa = stop_action ? stop_action : "";
    if (j.state == "running") {
        if (!sa.empty()) action(btns, "Stop", RED, [sa, id, name] { run(sa, id, name + " stop"); });
        else text(btns, "Running...", lv_color_hex(AMBER), FONT_SMALL);
    } else {
        bool confirm = j.confirm;
        lv_obj_t* b = action(btns, "Run", GREEN, [ra, id, name, confirm] {
            if (confirm) run_confirmed(ra, id, name, "Run " + name + "?", "It runs on the Mac as set up there.");
            else run(ra, id, name);
        }, true);
        enable(b, !tonyx::busy(ra, id));
    }
}

} // namespace

void tonyx_pages::build_dev(lv_obj_t* pg) {
    auto& p = theme::p();
    bool ready = tonyx::link() == tonyx::Link::Ready;
    build_profile(pg);  // shortcuts for the Mac's front app

    // Quick actions
    lv_obj_t* qa = panel(pg);
    caption(qa, "Quick actions");
    lv_obj_t* r = row(qa, 8);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(r, 8, 0);
    if (tonyx::can("lock")) {
        action(r, "Lock Mac", AMBER, [] {
            run_confirmed("mac.lock", "", "Lock", "Lock the Mac?", "It goes to the login screen.");
        });
    }
    if (tonyx::can("screenshot")) action(r, "Screenshot", CYAN, [] { run("mac.screenshot", "", "Screenshot"); });
    for (const auto& a : tonyx::quick_apps()) {
        std::string id = a.id, name = a.name;
        action(r, ("Open " + name).c_str(), VIOLET, [id, name] { run("app.open", id, "Open " + name); });
    }
    if (!lv_obj_get_child_count(r))
        text(qa, ready ? "Nothing allowed yet: set up quick actions and permissions in TonyX for Mac."
                       : "Not connected.", p.text_dim, FONT_SMALL, true);
    if (ready && !tonyx::can("notifications"))
        text(qa, "Mac notifications: unavailable (macOS has no supported way for other apps to read them).",
             p.text_dim, FONT_SMALL, true);

    build_media(pg);

    // Git
    if (!tonyx::repos().empty()) {
        lv_obj_t* cap = caption(pg, "Git");
        lv_obj_set_style_margin_top(cap, 6, 0);
    }
    for (const auto& g : tonyx::repos()) {
        lv_obj_t* card = panel(pg);
        lv_obj_t* head = row(card, 8);
        text(head, g.name, p.text, FONT_LABEL);
        spacer(head);
        chip(head, g.branch.empty() ? "detached" : g.branch, CYAN);
        std::string st = g.clean ? "Clean" : std::to_string(g.modified) + " changed";
        if (g.ahead > 0) st += " - " + std::to_string(g.ahead) + " ahead";
        if (g.behind > 0) st += " - " + std::to_string(g.behind) + " behind";
        if (g.ahead < 0 && g.behind < 0) st += " - no upstream";
        text(card, st, lv_color_hex(g.clean ? GREEN : AMBER), FONT_SMALL);
        if (!g.last_commit.empty()) {
            lv_obj_t* lc = text(card, g.last_commit, p.text_dim, FONT_SMALL, true);
            lv_label_set_long_mode(lc, LV_LABEL_LONG_DOT);
        }
        std::string id = g.id, name = g.name;
        action(card, "Open on Mac", CYAN, [id, name] { run("git.open", id, "Open " + name); });
    }

    if (!tonyx::suites().empty()) {
        lv_obj_t* cap = caption(pg, "Tests");
        lv_obj_set_style_margin_top(cap, 6, 0);
    }
    for (const auto& q : tonyx::suites()) job_card(pg, q, "qa.run", "qa.stop", true);

    if (!tonyx::builds().empty()) {
        lv_obj_t* cap = caption(pg, "Builds");
        lv_obj_set_style_margin_top(cap, 6, 0);
    }
    for (const auto& b : tonyx::builds()) job_card(pg, b, "build.run", "build.stop", false);

    if (!tonyx::workflows().empty()) {
        lv_obj_t* cap = caption(pg, "Workflows");
        lv_obj_set_style_margin_top(cap, 6, 0);
    }
    for (const auto& w : tonyx::workflows()) job_card(pg, w, "wf.run", nullptr, false);

    if (ready && tonyx::repos().empty() && tonyx::suites().empty() && tonyx::builds().empty() &&
        tonyx::workflows().empty())
        text(pg, "Add repositories, Playwright suites, builds and workflows in TonyX for Mac's config to see them here.",
             p.text_dim, FONT_SMALL, true);
}
