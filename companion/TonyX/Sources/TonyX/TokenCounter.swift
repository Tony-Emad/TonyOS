// Locally measured token use, read from the logs the CLIs write themselves:
// - Claude Code: ~/.claude/projects/<project>/<session>.jsonl (and subagent logs),
//   one `assistant` line per API reply with `message.usage`.
// - Codex: ~/.codex/sessions/YYYY/MM/DD/rollout-*.jsonl, `token_count` events
//   with `info.last_token_usage`.
// Shown as activity ("tokens today"), never as quota. Files are read
// incrementally (only new bytes) and only those changed in the last 26 h.
import Foundation

struct TokenStats: Equatable {
    var input = 0, output = 0, cacheWrite = 0, cacheRead = 0, replies = 0
    var total: Int { input + output + cacheWrite }  // cache reads are cheap re-reads: shown apart
    static func + (a: TokenStats, b: TokenStats) -> TokenStats {
        TokenStats(input: a.input + b.input, output: a.output + b.output, cacheWrite: a.cacheWrite + b.cacheWrite,
                   cacheRead: a.cacheRead + b.cacheRead, replies: a.replies + b.replies)
    }
}

struct TokenSummary: Equatable {
    var today = TokenStats()
    var last5h = TokenStats()
    var model = ""          // the latest model seen
    var lastActivity: Date?
}

final class TokenCounter {
    enum Format { case claude, codex }
    struct Entry {
        let at: Date
        let stats: TokenStats
        let model: String
    }
    private let root: URL
    private let format: Format
    private let keep: TimeInterval   // how far back entries are kept
    private(set) var all: [Entry] = []  // oldest first after summary()
    private var offsets: [String: UInt64] = [:]
    private var entries: [Entry] = []
    private var seen = Set<String>()     // Claude: message ids (a reply can be logged on several lines)
    private var model = ""
    private let iso: ISO8601DateFormatter = {
        let f = ISO8601DateFormatter()
        f.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return f
    }()

    init(root: URL, format: Format, keepDays: Double = 26.0 / 24) {
        self.root = root
        self.format = format
        self.keep = keepDays * 86400
    }

    /// Reads what was added since the last call; blocking (call off the main thread)
    func summary() -> TokenSummary {
        let cutoff = Date().addingTimeInterval(-keep)
        for file in recentFiles(since: cutoff) { read(file) }
        entries.removeAll { $0.at < cutoff }
        entries.sort { $0.at < $1.at }
        all = entries
        if seen.count > 50_000 { seen.removeAll() }
        let midnight = Calendar.current.startOfDay(for: Date())
        let fiveHours = Date().addingTimeInterval(-5 * 3600)
        var s = TokenSummary()
        for e in entries {
            if e.at >= midnight { s.today = s.today + e.stats }
            if e.at >= fiveHours { s.last5h = s.last5h + e.stats }
            if s.lastActivity == nil || e.at > s.lastActivity! { s.lastActivity = e.at }
        }
        s.model = model
        return s
    }

    private func recentFiles(since: Date) -> [URL] {
        let fm = FileManager.default
        guard let it = fm.enumerator(at: root, includingPropertiesForKeys: [.contentModificationDateKey, .isRegularFileKey],
                                     options: [.skipsHiddenFiles]) else { return [] }
        var out: [URL] = []
        for case let u as URL in it {
            // Codex: skip whole day folders older than the window
            if format == .codex, u.hasDirectoryPath, u.pathComponents.count >= root.pathComponents.count + 3,
               let d = try? u.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate, d < since {
                it.skipDescendants()
                continue
            }
            guard u.pathExtension == "jsonl",
                  let d = try? u.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate, d >= since else { continue }
            out.append(u)
        }
        return out
    }

    private func read(_ file: URL) {
        guard let h = try? FileHandle(forReadingFrom: file) else { return }
        defer { try? h.close() }
        let size = (try? h.seekToEnd()) ?? 0
        var start = offsets[file.path] ?? 0
        if start > size { start = 0 }  // rewritten
        if start == size { return }
        try? h.seek(toOffset: start)
        guard let data = try? h.read(upToCount: Int(min(size - start, 64 * 1024 * 1024))) else { return }
        // Only whole lines; a line still being written is read next time
        guard let lastNL = data.lastIndex(of: 0x0A) else { return }
        offsets[file.path] = start + UInt64(lastNL - data.startIndex + 1)
        let chunk = data[data.startIndex...lastNL]
        for line in chunk.split(separator: 0x0A) {
            switch format {
            case .claude: claudeLine(Data(line))
            case .codex: codexLine(Data(line))
            }
        }
    }

    private func int(_ d: [String: Any], _ k: String) -> Int { (d[k] as? NSNumber)?.intValue ?? 0 }

    private func claudeLine(_ line: Data) {
        // Cheap filter before parsing JSON
        guard line.range(of: Data("\"usage\"".utf8)) != nil,
              let obj = try? JSONSerialization.jsonObject(with: line) as? [String: Any],
              obj["type"] as? String == "assistant",
              let msg = obj["message"] as? [String: Any], let u = msg["usage"] as? [String: Any],
              let ts = (obj["timestamp"] as? String).flatMap({ iso.date(from: $0) }) else { return }
        let id = (msg["id"] as? String ?? "") + "|" + (obj["requestId"] as? String ?? "")
        if id != "|" { guard seen.insert(id).inserted else { return } }
        if let m = msg["model"] as? String, !m.hasPrefix("<") { model = m }
        let s = TokenStats(input: int(u, "input_tokens"), output: int(u, "output_tokens"),
                           cacheWrite: int(u, "cache_creation_input_tokens"), cacheRead: int(u, "cache_read_input_tokens"), replies: 1)
        entries.append(Entry(at: ts, stats: s, model: model))
    }

    private func codexLine(_ line: Data) {
        if line.range(of: Data("\"turn_context\"".utf8)) != nil,
           let obj = try? JSONSerialization.jsonObject(with: line) as? [String: Any],
           let p = obj["payload"] as? [String: Any], let m = p["model"] as? String {
            model = m
            return
        }
        guard line.range(of: Data("\"last_token_usage\"".utf8)) != nil,
              let obj = try? JSONSerialization.jsonObject(with: line) as? [String: Any],
              let p = obj["payload"] as? [String: Any], let info = p["info"] as? [String: Any],
              let u = info["last_token_usage"] as? [String: Any],
              let ts = (obj["timestamp"] as? String).flatMap({ iso.date(from: $0) }) else { return }
        let cached = int(u, "cached_input_tokens")
        let s = TokenStats(input: max(0, int(u, "input_tokens") - cached), output: int(u, "output_tokens"),
                           cacheWrite: 0, cacheRead: cached, replies: 1)
        entries.append(Entry(at: ts, stats: s, model: model))
    }
}
