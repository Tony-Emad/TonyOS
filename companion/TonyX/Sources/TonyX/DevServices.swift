// Git status for registered repositories, and the runner for registered
// Playwright suites, build tasks and workflows.
import AppKit
import Foundation
import TonyXCore

final class GitService {
    struct Status: Equatable {
        var branch = ""
        var modified = 0
        var ahead: Int?
        var behind: Int?
        var lastCommit = ""
        var error = ""
    }
    private(set) var status: [String: Status] = [:]
    private let queue = DispatchQueue(label: "tonyx.git", qos: .utility)
    private var busy = false
    var onChange: (() -> Void)?

    func refresh(_ repos: [RepoSpec]) {
        guard !busy else { return }
        busy = true
        queue.async {
            var out: [String: Status] = [:]
            for r in repos { out[r.id] = Self.read(r.path) }
            DispatchQueue.main.async {
                self.busy = false
                if out != self.status {
                    self.status = out
                    self.onChange?()
                }
            }
        }
    }

    private static func git(_ path: String, _ args: [String]) -> String? {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/bin/git")
        p.arguments = ["--no-optional-locks", "-C", path] + args  // no index.lock fights with the editor
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = FileHandle.nullDevice
        do { try p.run() } catch { return nil }
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        return p.terminationStatus == 0 ? String(decoding: data, as: UTF8.self) : nil
    }

    private static func read(_ path: String) -> Status {
        var s = Status()
        guard let out = git(path, ["status", "--porcelain=v2", "--branch"]) else {
            s.error = "Not a git repository (or git isn't installed)"
            return s
        }
        for line in out.split(separator: "\n") {
            if line.hasPrefix("# branch.head ") {
                s.branch = String(line.dropFirst(14))
                if s.branch == "(detached)" { s.branch = "" }
            } else if line.hasPrefix("# branch.ab ") {
                let parts = line.dropFirst(12).split(separator: " ")
                if parts.count == 2 {
                    s.ahead = Int(parts[0].dropFirst())
                    s.behind = Int(parts[1].dropFirst())
                }
            } else if !line.hasPrefix("#") {
                s.modified += 1
            }
        }
        s.lastCommit = git(path, ["log", "-1", "--format=%h %s (%cr)"])?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return s
    }

    func records(_ repos: [RepoSpec]) -> [[String]] {
        repos.compactMap { r in
            guard let s = status[r.id] else { return nil }
            let last = s.error.isEmpty ? s.lastCommit : s.error
            return ["G", r.id, r.name, s.branch, String(s.modified), Records.num(s.ahead), Records.num(s.behind),
                    String(last.prefix(120)), s.modified == 0 && s.error.isEmpty ? "1" : "0"]
        }
    }

    static func open(_ repo: RepoSpec) -> Bool {
        let url = URL(fileURLWithPath: repo.path)
        if let id = repo.openWith, let app = NSWorkspace.shared.urlForApplication(withBundleIdentifier: id) {
            NSWorkspace.shared.open([url], withApplicationAt: app, configuration: NSWorkspace.OpenConfiguration())
            return true
        }
        return NSWorkspace.shared.open(url)
    }
}

/// Runs registered jobs (test suites, builds, workflows): one run per job at a time.
final class JobRunner: ObservableObject {
    enum Kind: String { case test, build, workflow }

    final class Run {
        var state = "idle"           // idle / running / ok / failed / stopped
        var proc: ManagedProcess?
        var startedAt: Date?
        var durationMs: Int?
        var summary = ""
        var passed: Int?, failed: Int?, skipped: Int?
        var history = ""             // newest last: s = ok, f = failed
        var stopRequested = false
        var output: [String] = []
    }

    @Published private(set) var runs: [String: Run] = [:]  // key: kind:id
    var onChange: (() -> Void)?

    private func key(_ kind: Kind, _ id: String) -> String { kind.rawValue + ":" + id }
    func run(_ kind: Kind, _ id: String) -> Run? { runs[key(kind, id)] }

    func start(_ kind: Kind, _ spec: JobSpec, done: @escaping (Bool, String) -> Void) {
        let k = key(kind, spec.id)
        let r = runs[k] ?? Run()
        runs[k] = r
        if r.state == "running" { return done(false, "Already running") }
        do {
            let p = try ManagedProcess(exec: spec.exec, args: spec.args, cwd: spec.cwd, env: ProcEnv.make(spec.env), maxLines: 4000)
            r.proc = p
            r.state = "running"
            r.startedAt = Date()
            r.summary = ""
            r.passed = nil; r.failed = nil; r.skipped = nil
            r.stopRequested = false
            Log.add(kind.rawValue, "\(spec.name) started")
            p.onExit = { [weak self] code in self?.finished(kind, spec, r, p, code) }
            DispatchQueue.main.asyncAfter(deadline: .now() + .seconds(spec.timeout)) { [weak r] in
                guard let r, r.proc === p, p.running else { return }
                r.summary = "Timed out after \(spec.timeout) s"
                p.stop()
            }
            changed()
            done(true, "")  // the result follows in DEV telemetry
        } catch {
            r.state = "failed"
            r.summary = error.localizedDescription
            changed()
            done(false, r.summary)
        }
    }

    func stop(_ kind: Kind, _ id: String) -> Bool {
        guard let r = run(kind, id), let p = r.proc, p.running else { return false }
        r.stopRequested = true
        p.stop()
        return true
    }

    func stopAll() { runs.values.forEach { $0.proc?.stop(grace: 2) } }

    private func changed() {
        objectWillChange.send()
        onChange?()
    }

    private func finished(_ kind: Kind, _ spec: JobSpec, _ r: Run, _ p: ManagedProcess, _ code: Int32) {
        guard r.proc === p else { return }
        r.durationMs = r.startedAt.map { Int(Date().timeIntervalSince($0) * 1000) }
        r.output = p.output
        let ok = code == 0
        r.state = r.stopRequested ? "stopped" : ok ? "ok" : "failed"
        if kind == .test { parseTests(r, p.output) }
        if !ok && r.summary.isEmpty && kind != .test {
            r.summary = Self.lastError(p.output) ?? "Exit code \(code)"
        }
        if !r.stopRequested {
            r.history = String((r.history + (ok ? "s" : "f")).suffix(8))
        }
        Log.add(kind.rawValue, "\(spec.name): \(r.state) (\(code))")
        changed()
    }

    static func lastError(_ lines: [String]) -> String? {
        lines.last { $0.range(of: #"(?i)\berror\b|failed|fatal"#, options: .regularExpression) != nil }
            .map { String($0.trimmingCharacters(in: .whitespaces).prefix(200)) }
    }

    /// Playwright `--reporter=json` stats when present; else the list reporter's summary lines
    private func parseTests(_ r: Run, _ lines: [String]) {
        let all = lines.joined(separator: "\n")
        if let start = all.firstIndex(of: "{"), let end = all.lastIndex(of: "}"),
           let obj = try? JSONSerialization.jsonObject(with: Data(all[start...end].utf8)) as? [String: Any],
           let stats = obj["stats"] as? [String: Any] {
            r.passed = (stats["expected"] as? Int ?? 0) + (stats["flaky"] as? Int ?? 0)
            r.failed = stats["unexpected"] as? Int ?? 0
            r.skipped = stats["skipped"] as? Int ?? 0
            var failures: [String] = []
            func walk(_ suite: [String: Any]) {
                for spec in suite["specs"] as? [[String: Any]] ?? [] where (spec["ok"] as? Bool) == false {
                    failures.append(spec["title"] as? String ?? "?")
                }
                for s in suite["suites"] as? [[String: Any]] ?? [] { walk(s) }
            }
            for s in obj["suites"] as? [[String: Any]] ?? [] { walk(s) }
            if !failures.isEmpty {
                r.summary = "Failed: " + failures.prefix(3).joined(separator: "; ") + (failures.count > 3 ? " (+\(failures.count - 3) more)" : "")
            }
            return
        }
        func count(_ word: String) -> Int? {
            guard let m = all.range(of: #"(\d+) \#(word)"#, options: [.regularExpression, .backwards]) else { return nil }
            return Int(all[m].split(separator: " ")[0])
        }
        r.passed = count("passed")
        r.failed = count("failed") ?? (r.passed != nil ? 0 : nil)
        r.skipped = count("skipped") ?? (r.passed != nil ? 0 : nil)
        if (r.failed ?? 0) > 0 || r.state == "failed" {
            let failing = lines.filter { $0.contains("✘") || $0.range(of: #"^\s+\d+\) "#, options: .regularExpression) != nil }
            r.summary = failing.prefix(3).map { $0.trimmingCharacters(in: .whitespaces) }.joined(separator: "; ")
            if r.summary.isEmpty { r.summary = Self.lastError(lines) ?? "" }
        }
    }

    func records(_ cfg: AppConfig) -> [[String]] {
        var out: [[String]] = []
        for s in cfg.testSuites {
            let r = run(.test, s.id)
            out.append(["Q", s.id, s.name, r?.state ?? "idle", Records.num(r?.passed), Records.num(r?.failed),
                        Records.num(r?.skipped), Records.num(r?.durationMs), r?.summary ?? ""])
        }
        for b in cfg.builds {
            let r = run(.build, b.id)
            out.append(["B", b.id, b.name, r?.state ?? "idle", Records.num(r?.durationMs), r?.summary ?? "", r?.history ?? ""])
        }
        for w in cfg.workflows {
            out.append(["W", w.id, w.name, run(.workflow, w.id)?.state ?? "idle", w.confirm ? "1" : "0"])
        }
        return out
    }
}
