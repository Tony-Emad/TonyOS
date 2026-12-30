// AI usage: one adapter per provider, normalized for TonyOS.
// Only supported, local, documented sources are used:
// - Claude Code: the status line JSON (`rate_limits.five_hour / seven_day /
//   spend_limit`, documented at code.claude.com/docs/en/statusline), passed to
//   us by the `--claude-statusline` relay mode of this app.
// - Codex: the `rate_limits` the Codex CLI writes into its own session logs
//   (~/.codex/sessions/**/rollout-*.jsonl, `token_count` events).
// No browser cookies, no private web endpoints, no passwords. A ChatGPT
// subscription limit is not OpenAI API billing, and is never shown as such.
import Foundation
import TonyXCore

struct UsageWindow: Equatable {
    var label: String
    var usedPct: Double?     // nil: unavailable
    var resetsAt: Date?
    var minutes: Int?
    var note = ""            // when there is no reset time: "New window starts with your next use"
    var estimated = false    // computed from local tokens, not reported by the tool
}

struct UsageReport: Equatable {
    enum Status: String { case ok, unavailable, auth, error, stale }
    var status: Status
    var account = ""
    var windows: [UsageWindow] = []
    var source: String
    var message = ""
    var syncedAt: Date?
    var estimate = ""         // locally measured activity, never quota
    var tokens: TokenSummary? // counted from the CLI's own logs
    // The current Claude Code session (status line relay)
    var sessionModel = ""
    var contextPct: Double?
    var contextTokens: Int?
    var contextSize: Int?
    var sessionCostUSD: Double?
    var showLeft = false          // Codex shows "% left", Claude "% used" (like their own apps)
    var extras: [(String, String)] = []  // more rows: ("Credits", "0 credits")

    static func == (a: UsageReport, b: UsageReport) -> Bool {
        a.status == b.status && a.account == b.account && a.windows == b.windows && a.source == b.source
            && a.message == b.message && a.syncedAt == b.syncedAt && a.estimate == b.estimate && a.tokens == b.tokens
            && a.sessionModel == b.sessionModel && a.contextPct == b.contextPct && a.contextTokens == b.contextTokens
            && a.contextSize == b.contextSize && a.sessionCostUSD == b.sessionCostUSD && a.showLeft == b.showLeft
            && a.extras.map { $0.0 + "=" + $0.1 } == b.extras.map { $0.0 + "=" + $0.1 }
    }
}

protocol AIUsageProvider: AnyObject {
    var id: String { get }
    var name: String { get }
    var refreshInterval: TimeInterval { get }
    var sourceDescription: String { get }
    func isAvailable() -> Bool        // the tool is installed here
    func fetch() -> UsageReport       // blocking: called off the main thread
}

/// "Resets at 5:40 PM" today, "Resets Thu, Nov 12 at 9:00 AM" later (the Mac's time zone and clock style)
func resetText(_ d: Date?) -> String {
    guard let d else { return "" }
    let f = DateFormatter()
    f.locale = Locale.current
    let time = DateFormatter.dateFormat(fromTemplate: "jmm", options: 0, locale: .current) ?? "h:mm a"
    if Calendar.current.isDateInToday(d) {
        f.dateFormat = time
        return "Resets at " + f.string(from: d)
    }
    f.dateFormat = "EEE, MMM d"
    let day = f.string(from: d)
    f.dateFormat = time
    return "Resets \(day) at \(f.string(from: d))"
}

/// Keeps the last good report so a failed read shows old data as stale, not nothing.
final class AIUsageCenter: ObservableObject {
    @Published private(set) var reports: [String: UsageReport] = [:]
    let providers: [AIUsageProvider] = [ClaudeCodeProvider(), CodexProvider()]
    private var lastFetch: [String: Date] = [:]
    private let queue = DispatchQueue(label: "tonyx.ai", qos: .utility)
    var onChange: (() -> Void)?

    func refresh(force: Bool = false) {
        for p in providers {
            if !force, let l = lastFetch[p.id], Date().timeIntervalSince(l) < p.refreshInterval { continue }
            lastFetch[p.id] = Date()
            queue.async { [weak self] in
                var r = p.isAvailable() ? p.fetch()
                    : UsageReport(status: .unavailable, source: p.sourceDescription, message: "\(p.name) isn't installed on this Mac")
                DispatchQueue.main.async {
                    guard let self else { return }
                    if r.status == .error, let old = self.reports[p.id], old.status == .ok {
                        var stale = old
                        stale.status = .stale
                        stale.message = r.message
                        r = stale
                    }
                    if self.reports[p.id] != r {
                        self.reports[p.id] = r
                        self.onChange?()
                    }
                }
            }
        }
    }

    /// What the user typed from Claude's Usage panel: teaches the estimate
    func calibrateClaude(session: Double?, sessionReset: Date?, weekly: Double?, weeklyReset: Date?) {
        guard let claude = providers.first(where: { $0.id == "claude" }) as? ClaudeCodeProvider else { return }
        queue.async { [weak self] in
            _ = claude.counter.summary()  // up to date first
            ClaudeEstimate.calibrate(entries: claude.counter.all, session: session, sessionReset: sessionReset,
                                     weekly: weekly, weeklyReset: weeklyReset, at: Date(), source: "you")
            DispatchQueue.main.async { self?.refresh(force: true) }
        }
    }

    /// AI records for TonyOS (docs/tonyx/PROTOCOL.md)
    func records() -> [[String]] {
        var out: [[String]] = []
        for p in providers {
            guard let r = reports[p.id] else { continue }
            out.append(["P", p.id, p.name, r.status.rawValue, r.account,
                        Records.num(r.syncedAt.map { Int($0.timeIntervalSince1970) }), r.source, r.message,
                        r.showLeft ? "left" : "used"])
            for (k, v) in r.extras { out.append(["X", p.id, k, v]) }
            for w in r.windows {
                out.append(["L", p.id, w.label, Records.num(w.usedPct.map { Int(($0 * 10).rounded()) }),
                            Records.num(w.resetsAt.map { Int($0.timeIntervalSince1970) }), Records.num(w.minutes),
                            w.resetsAt != nil ? resetText(w.resetsAt) : w.note, w.estimated ? "est" : ""])
            }
            if !r.estimate.isEmpty { out.append(["E", p.id, r.estimate]) }
            if let t = r.tokens {
                out.append(["T", p.id, String(t.today.input), String(t.today.output), String(t.today.cacheWrite),
                            String(t.today.cacheRead), String(t.today.replies), String(t.last5h.total),
                            Records.num(t.lastActivity.map { Int($0.timeIntervalSince1970) })])
            }
            let model = r.sessionModel.isEmpty ? (r.tokens?.model ?? "") : r.sessionModel
            if !model.isEmpty || r.contextPct != nil || r.sessionCostUSD != nil {
                out.append(["S", p.id, model, Records.num(r.contextPct.map { Int(($0 * 10).rounded()) }),
                            Records.num(r.contextTokens), Records.num(r.contextSize),
                            Records.num(r.sessionCostUSD.map { Int(($0 * 100).rounded()) })])
            }
        }
        return out
    }
}

func windowLabel(minutes: Int?) -> String {
    switch minutes {
    case 300: return "Session (5hr)"
    case 10080: return "Weekly (7 day)"
    case 1440: return "Daily"
    case let m? where m % 1440 == 0: return "\(m / 1440)-day"
    case let m? where m % 60 == 0: return "\(m / 60)-hour"
    case let m?: return "\(m) min"
    case nil: return "Limit"
    }
}

// MARK: - Claude Code

final class ClaudeCodeProvider: AIUsageProvider {
    let id = "claude"
    let name = "Claude Code"
    let refreshInterval: TimeInterval = 20
    let sourceDescription = "Claude Code status line"
    // 8 days: the weekly window
    let counter = TokenCounter(root: Paths.home.appendingPathComponent(".claude/projects"), format: .claude, keepDays: 8)
    private var lastCalibratedFrom: Double = 0

    func isAvailable() -> Bool {
        FileManager.default.fileExists(atPath: Paths.home.appendingPathComponent(".claude").path)
    }

    func fetch() -> UsageReport {
        var r = fetchLimits()
        let t = counter.summary()
        let entries = counter.all
        // A real reading from the status line teaches the estimator (once per reading)
        if let data = try? Data(contentsOf: Paths.claudeRelay),
           let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
           let at = json["captured_at"] as? Double, at != lastCalibratedFrom,
           let limits = json["rate_limits"] as? [String: Any] {
            lastCalibratedFrom = at
            func win(_ k: String) -> (Double?, Date?) {
                let w = limits[k] as? [String: Any]
                return (w?["used_percentage"] as? Double, (w?["resets_at"] as? Double).map { Date(timeIntervalSince1970: $0) })
            }
            let (sp, sr) = win("five_hour"), (wp, wr) = win("seven_day")
            ClaudeEstimate.calibrate(entries: entries, session: sp, sessionReset: sr, weekly: wp, weeklyReset: wr,
                                     at: Date(timeIntervalSince1970: at), source: "Claude Code status line")
        }
        // Real numbers when they are fresh (a terminal reply in the last 10 minutes,
        // or nothing used since); else the estimate
        let lastUse = t.lastActivity ?? .distantPast
        let fresh = r.syncedAt.map { Date().timeIntervalSince($0) < 600 || $0 >= lastUse } ?? false
        if !(fresh && !r.windows.isEmpty) && !entries.isEmpty {
            r.windows = ClaudeEstimate.windows(entries)
            let cal = ClaudeEstimate.calibration
            r.status = .ok
            r.source = cal.map { "Estimate from local tokens, calibrated by \($0.source) " + RelativeDateTimeFormatter().localizedString(for: $0.at, relativeTo: Date()) }
                ?? "Estimate from local tokens (not calibrated)"
            r.message = cal == nil ? "Calibrate in TonyX on the Mac for percentages" : ""
        }
        if t.today.replies > 0 || t.last5h.replies > 0 {
            r.tokens = t
            if r.status == .unavailable { r.status = .ok }  // tokens are known even without the limits
            if r.syncedAt == nil { r.syncedAt = t.lastActivity }
            if r.source == sourceDescription && r.windows.isEmpty { r.source = "Claude Code logs" }
        }
        return r
    }

    private func fetchLimits() -> UsageReport {
        var r = UsageReport(status: .unavailable, source: sourceDescription)
        guard let data = try? Data(contentsOf: Paths.claudeRelay),
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            r.message = ClaudeRelay.installed() ? "Limits need Claude Code in a terminal (the VS Code extension doesn't run status lines)"
                : "Limits: turn on the status line relay in TonyX for Mac > AI"
            return r
        }
        let captured = (json["captured_at"] as? Double).map { Date(timeIntervalSince1970: $0) }
        r.syncedAt = captured
        if let sess = json["session"] as? [String: Any] {
            r.sessionModel = sess["model"] as? String ?? ""
            r.contextPct = sess["context_pct"] as? Double
            r.contextTokens = (sess["context_tokens"] as? NSNumber)?.intValue
            r.contextSize = (sess["context_size"] as? NSNumber)?.intValue
            r.sessionCostUSD = sess["cost_usd"] as? Double
        }
        guard let limits = json["rate_limits"] as? [String: Any], !limits.isEmpty else {
            // Present only for claude.ai Pro / Max / Ultra (or a gateway spend limit), after the first reply
            r.message = "Claude Code reports no plan limits (API key use has none)"
            return r
        }
        r.account = limits["spend_limit"] != nil ? "Claude apps gateway" : "claude.ai subscription"
        let now = Date()
        let order: [(String, String, Int?)] = [("five_hour", "Session (5hr)", 300), ("seven_day", "Weekly (7 day)", 10080), ("spend_limit", "Spend limit", nil)]
        for (key, label, minutes) in order {
            guard let w = limits[key] as? [String: Any] else { continue }
            let resets = (w["resets_at"] as? Double).map { Date(timeIntervalSince1970: $0) }
            var pct = w["used_percentage"] as? Double
            // The window started over since Claude Code last reported: nothing used in the new one yet
            // (any use would have refreshed the status line)
            var resetAt = resets
            var note = ""
            if let r0 = resets, r0 < now, pct != nil {
                pct = 0
                if key == "five_hour" {
                    resetAt = nil  // a new 5-hour window opens with the next message
                    note = "Starts with your next use"
                } else {
                    var next = r0  // the weekly window keeps its weekday and time
                    while next < now { next = next.addingTimeInterval(7 * 86400) }
                    resetAt = next
                }
            }
            var lbl = label
            if key == "spend_limit", let used = w["used_usd"] as? Double, let lim = w["limit_usd"] as? Double {
                lbl = String(format: "Spend $%.0f of $%.0f", used, lim)
            }
            r.windows.append(UsageWindow(label: lbl, usedPct: pct, resetsAt: resetAt, minutes: minutes, note: note))
        }
        r.status = .ok
        if let c = captured, now.timeIntervalSince(c) > 6 * 3600 { r.status = .stale; r.message = "From Claude Code's last session" }
        return r
    }
}

/// The status line relay: Claude Code runs `TonyX --claude-statusline`
/// with its session JSON on stdin. Only `rate_limits` and the time are kept;
/// nothing else from the session is written anywhere.
enum ClaudeRelay {
    static var command: String {
        let exe = Bundle.main.executableURL?.path ?? CommandLine.arguments[0]
        return "'\(exe)' --claude-statusline"
    }

    static var settingsURL: URL { Paths.home.appendingPathComponent(".claude/settings.json") }

    static func installed() -> Bool {
        guard let s = try? String(contentsOf: settingsURL) else { return false }
        return s.contains("--claude-statusline")
    }

    enum InstallResult { case done, alreadyHasStatusLine(String), failed(String) }

    /// Adds the relay as Claude Code's status line, only when none is set
    static func install() -> InstallResult {
        var json: [String: Any] = [:]
        if let d = try? Data(contentsOf: settingsURL) {
            guard let obj = (try? JSONSerialization.jsonObject(with: d)) as? [String: Any] else {
                return .failed("~/.claude/settings.json isn't valid JSON; not changed")
            }
            json = obj
        }
        if let sl = json["statusLine"] as? [String: Any], let cmd = sl["command"] as? String {
            return cmd.contains("--claude-statusline") ? .done : .alreadyHasStatusLine(cmd)
        }
        json["statusLine"] = ["type": "command", "command": command]
        do {
            try FileManager.default.createDirectory(at: settingsURL.deletingLastPathComponent(), withIntermediateDirectories: true)
            let out = try JSONSerialization.data(withJSONObject: json, options: [.prettyPrinted, .sortedKeys])
            try out.write(to: settingsURL, options: .atomic)
            return .done
        } catch {
            return .failed(error.localizedDescription)
        }
    }

    /// Relay mode: read stdin, save the limits, print a short status line
    static func run() -> Never {
        let input = FileHandle.standardInput.readDataToEndOfFile()
        let json = (try? JSONSerialization.jsonObject(with: input)) as? [String: Any] ?? [:]
        var keep: [String: Any] = ["captured_at": Date().timeIntervalSince1970]
        var parts: [String] = []
        var session: [String: Any] = [:]
        if let model = (json["model"] as? [String: Any])?["display_name"] as? String {
            parts.append(model)
            session["model"] = model
        }
        if let cw = json["context_window"] as? [String: Any] {
            session["context_pct"] = cw["used_percentage"]
            let used = ((cw["total_input_tokens"] as? NSNumber)?.intValue ?? 0) + ((cw["total_output_tokens"] as? NSNumber)?.intValue ?? 0)
            if used > 0 { session["context_tokens"] = used }
            session["context_size"] = cw["context_window_size"]
        }
        if let cost = (json["cost"] as? [String: Any])?["total_cost_usd"] { session["cost_usd"] = cost }
        keep["session"] = session.filter { !($0.value is NSNull) }
        if let limits = json["rate_limits"] as? [String: Any] {
            keep["rate_limits"] = limits
            for (k, l) in [("five_hour", "5h"), ("seven_day", "7d")] {
                if let p = (limits[k] as? [String: Any])?["used_percentage"] as? Double { parts.append(String(format: "%@ %.0f%%", l, p)) }
            }
        }
        if let out = try? JSONSerialization.data(withJSONObject: keep) {
            try? out.write(to: Paths.claudeRelay, options: .atomic)
        }
        print(parts.joined(separator: " · "))
        exit(0)
    }
}

// MARK: - Codex

final class CodexProvider: AIUsageProvider {
    let id = "codex"
    let name = "Codex"
    let refreshInterval: TimeInterval = 30
    let sourceDescription = "Codex CLI session log"
    private var sessions: URL { Paths.home.appendingPathComponent(".codex/sessions") }
    private lazy var counter = TokenCounter(root: sessions, format: .codex)

    func isAvailable() -> Bool { FileManager.default.fileExists(atPath: sessions.path) }

    func fetch() -> UsageReport {
        var r = fetchLimits()
        let t = counter.summary()
        if t.today.replies > 0 || t.last5h.replies > 0 { r.tokens = t }
        return r
    }

    private func fetchLimits() -> UsageReport {
        var r = UsageReport(status: .unavailable, source: sourceDescription)
        guard let file = newestLog() else {
            r.message = "No Codex sessions yet"
            return r
        }
        guard let (event, limits) = lastRateLimits(in: file) else {
            r.message = "Codex hasn't reported limits yet"
            return r
        }
        r.syncedAt = event
        r.showLeft = true
        if let plan = limits["plan_type"] as? String, !plan.isEmpty { r.account = "Your \(plan.capitalized) plan" }
        if let c = limits["credits"] as? [String: Any] {
            if (c["unlimited"] as? Bool) == true { r.extras.append(("Credits", "Unlimited")) }
            else if let b = c["balance"] as? String ?? (c["balance"] as? NSNumber)?.stringValue {
                let n = Double(b) ?? 0
                r.extras.append(("Credits", n == n.rounded() ? "\(Int(n)) credits" : String(format: "%.2f credits", n)))
            }
        }
        let now = Date()
        for key in ["primary", "secondary"] {
            guard let w = limits[key] as? [String: Any] else { continue }
            let minutes = w["window_minutes"] as? Int
            let resets = (w["resets_at"] as? Double).map { Date(timeIntervalSince1970: $0) }
            var pct = w["used_percent"] as? Double
            var resetAt = resets
            var note = ""
            // Reset since Codex last ran: nothing used in the new window (Codex would have logged it),
            // and the new one starts with the next use
            if let r0 = resets, r0 < now, pct != nil {
                pct = 0
                resetAt = nil
                note = "Starts with your next use"
            }
            let label = minutes == 300 ? "5-hour limit" : minutes == 10080 ? "Weekly limit" : windowLabel(minutes: minutes)
            r.windows.append(UsageWindow(label: label, usedPct: pct, resetsAt: resetAt, minutes: minutes, note: note))
        }
        if r.windows.isEmpty {
            r.message = "Codex reported no limit windows"
            return r
        }
        r.status = .ok
        if let reached = limits["rate_limit_reached_type"] as? String, !reached.isEmpty { r.message = "Limit reached: \(reached)" }
        return r
    }

    /// The most recently written rollout file (newest day folders first)
    private func newestLog() -> URL? {
        let fm = FileManager.default
        func sortedDirs(_ u: URL) -> [URL] {
            ((try? fm.contentsOfDirectory(at: u, includingPropertiesForKeys: nil)) ?? [])
                .filter { $0.hasDirectoryPath }.sorted { $0.lastPathComponent > $1.lastPathComponent }
        }
        var candidates: [URL] = []
        outer: for y in sortedDirs(sessions) {
            for m in sortedDirs(y) {
                for d in sortedDirs(m) {
                    let files = ((try? fm.contentsOfDirectory(at: d, includingPropertiesForKeys: [.contentModificationDateKey])) ?? [])
                        .filter { $0.pathExtension == "jsonl" }
                    candidates += files
                    if candidates.count >= 20 { break outer }
                }
            }
        }
        return candidates.max { a, b in
            let da = (try? a.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
            let db = (try? b.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate) ?? .distantPast
            return da < db
        }
    }

    /// The last `token_count` event with rate limits, from the file's tail
    private func lastRateLimits(in file: URL) -> (Date?, [String: Any])? {
        guard let h = try? FileHandle(forReadingFrom: file) else { return nil }
        defer { try? h.close() }
        let size = (try? h.seekToEnd()) ?? 0
        let start = size > 512_000 ? size - 512_000 : 0
        try? h.seek(toOffset: start)
        guard let data = try? h.readToEnd() else { return nil }
        let lines = String(decoding: data, as: UTF8.self).split(separator: "\n").reversed()
        let iso = ISO8601DateFormatter()
        iso.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        for line in lines where line.contains("\"rate_limits\"") {
            guard let obj = try? JSONSerialization.jsonObject(with: Data(line.utf8)) as? [String: Any] else { continue }
            let payload = obj["payload"] as? [String: Any] ?? obj
            guard let limits = payload["rate_limits"] as? [String: Any] else { continue }
            let ts = (obj["timestamp"] as? String).flatMap { iso.date(from: $0) ?? ISO8601DateFormatter().date(from: $0) }
            return (ts, limits)
        }
        return nil
    }
}
