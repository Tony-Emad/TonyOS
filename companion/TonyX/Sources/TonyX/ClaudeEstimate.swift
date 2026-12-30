// Claude's 5-hour and weekly limits between real readings.
// Real readings come from Claude Code's status line (a terminal session) or from
// the user typing what the Usage panel shows ("Calibrate"). From a reading we
// learn the plan's capacity in weighted tokens and the reset times; between
// readings the % follows the tokens counted in this Mac's Claude Code logs.
// Always shown as an estimate ("≈"): use on other devices isn't in these logs,
// and Anthropic weighs models and caching in ways we only approximate.
import Foundation

struct ClaudeCalibration: Codable {
    var cap5h: Double?        // weighted tokens that make 100 % of a session window
    var capWeek: Double?
    var sessionReset: Date?   // a known end of a 5-hour window
    var weeklyReset: Date?    // a known weekly reset (repeats every 7 days)
    var at: Date
    var source: String        // "status line" / "you"
}

enum ClaudeEstimate {
    private static let key = "tonyx.claude.calibration"

    static var calibration: ClaudeCalibration? {
        get {
            guard let d = UserDefaults.standard.data(forKey: key) else { return nil }
            return try? JSONDecoder().decode(ClaudeCalibration.self, from: d)
        }
        set {
            if let v = newValue, let d = try? JSONEncoder().encode(v) { UserDefaults.standard.set(d, forKey: key) }
            else { UserDefaults.standard.removeObject(forKey: key) }
        }
    }

    /// Roughly how much a reply uses of the limits: output and model size count
    /// most, cache reads little (like API prices, which the limits follow)
    static func units(_ e: TokenCounter.Entry) -> Double {
        let m = e.model.lowercased()
        let factor = m.contains("opus") ? 5.0 / 3 : m.contains("haiku") ? 1.0 / 3 : 1
        let s = e.stats
        return factor * (Double(s.input) + 5 * Double(s.output) + 1.25 * Double(s.cacheWrite) + 0.1 * Double(s.cacheRead))
    }

    static func sum(_ entries: [TokenCounter.Entry], from: Date, to: Date = .distantFuture) -> Double {
        entries.filter { $0.at >= from && $0.at <= to }.reduce(0) { $0 + units($1) }
    }

    /// The current 5-hour window's start: from a known reset when there is one,
    /// else the first reply after the previous window ended. nil: no window open.
    static func sessionStart(_ entries: [TokenCounter.Entry], now: Date, cal: ClaudeCalibration?) -> Date? {
        var start: Date? = nil
        var from = Date.distantPast
        if let r = cal?.sessionReset {
            if r > now { return r.addingTimeInterval(-5 * 3600) }
            start = r.addingTimeInterval(-5 * 3600)
            from = r
        }
        for e in entries where e.at >= from {
            if start == nil || e.at >= start!.addingTimeInterval(5 * 3600) { start = e.at }
        }
        guard let s = start, s.addingTimeInterval(5 * 3600) > now else { return nil }
        return s
    }

    static func nextWeekly(_ cal: ClaudeCalibration?, now: Date) -> Date? {
        guard var r = cal?.weeklyReset else { return nil }
        while r <= now { r = r.addingTimeInterval(7 * 86400) }
        return r
    }

    /// Learns capacity and resets from a real reading
    static func calibrate(entries: [TokenCounter.Entry], session: Double?, sessionReset: Date?,
                          weekly: Double?, weeklyReset: Date?, at: Date, source: String) {
        var c = calibration ?? ClaudeCalibration(at: at, source: source)
        c.at = at
        c.source = source
        if let r = sessionReset { c.sessionReset = r }
        if let r = weeklyReset { c.weeklyReset = r }
        // Small percentages carry too little signal for a capacity
        if let p = session, p >= 3, let r = sessionReset ?? c.sessionReset {
            let used = sum(entries, from: r.addingTimeInterval(-5 * 3600), to: at)
            if used > 0 { c.cap5h = used / (p / 100) }
        }
        if let p = weekly, p >= 2, let r = weeklyReset ?? nextWeekly(c, now: at) {
            let used = sum(entries, from: r.addingTimeInterval(-7 * 86400), to: at)
            if used > 0 { c.capWeek = used / (p / 100) }
        }
        calibration = c
    }

    /// Estimated windows (marked `estimated`)
    static func windows(_ entries: [TokenCounter.Entry], now: Date = Date()) -> [UsageWindow] {
        let cal = calibration
        var out: [UsageWindow] = []
        var s = UsageWindow(label: "Session (5hr)", usedPct: nil, resetsAt: nil, minutes: 300)
        s.estimated = true
        if let start = sessionStart(entries, now: now, cal: cal) {
            s.resetsAt = start.addingTimeInterval(5 * 3600)
            let used = sum(entries, from: start)
            if let cap = cal?.cap5h, cap > 0 { s.usedPct = min(100, used / cap * 100) }
            else { s.note = "Calibrate for a %: \(Int(used / 1000))K weighted tokens so far" }
        } else {
            s.usedPct = cal?.cap5h != nil ? 0 : nil
            s.note = "Starts with your next use"
        }
        out.append(s)
        var w = UsageWindow(label: "Weekly (7 day)", usedPct: nil, resetsAt: nextWeekly(cal, now: now), minutes: 10080)
        w.estimated = true
        let from = w.resetsAt?.addingTimeInterval(-7 * 86400) ?? now.addingTimeInterval(-7 * 86400)
        let used = sum(entries, from: from)
        if let cap = cal?.capWeek, cap > 0 { w.usedPct = min(100, used / cap * 100) }
        if w.resetsAt == nil { w.note = "Calibrate once for the weekly reset time" }
        else if w.usedPct == nil { w.note = "Calibrate for a %" }
        out.append(w)
        return out
    }
}
