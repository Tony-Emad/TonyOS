// Controlled process execution for projects, tests, builds and workflows:
// explicit executable + argument array (posix_spawn, no shell), its own
// process group (stop signals the group we created, never a port's owner),
// output captured into a redacted ring buffer.
import Darwin
import Foundation

final class ManagedProcess {
    let pid: pid_t
    private(set) var exitCode: Int32?
    private(set) var output: [String] = []   // last lines, redacted
    private let maxLines: Int
    private var partial = ""
    private var exitSource: DispatchSourceProcess?
    private var readSource: DispatchSourceRead?
    private let fd: Int32
    var onExit: ((Int32) -> Void)?
    var onLine: ((String) -> Void)?
    let startedAt = Date()

    /// Starts `exec` with `args` in `cwd`. Throws with the reason when it can't start.
    init(exec: String, args: [String], cwd: String, env: [String: String], maxLines: Int = 500) throws {
        self.maxLines = maxLines
        var pipeFds: [Int32] = [0, 0]
        guard pipe(&pipeFds) == 0 else { throw NSError(domain: "tonyx", code: 1, userInfo: [NSLocalizedDescriptionKey: "pipe failed"]) }
        var fa: posix_spawn_file_actions_t?
        posix_spawn_file_actions_init(&fa)
        defer { posix_spawn_file_actions_destroy(&fa) }
        posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0)
        posix_spawn_file_actions_adddup2(&fa, pipeFds[1], 1)
        posix_spawn_file_actions_adddup2(&fa, pipeFds[1], 2)
        posix_spawn_file_actions_addclose(&fa, pipeFds[0])
        posix_spawn_file_actions_addclose(&fa, pipeFds[1])
        posix_spawn_file_actions_addchdir_np(&fa, cwd)
        var attr: posix_spawnattr_t?
        posix_spawnattr_init(&attr)
        defer { posix_spawnattr_destroy(&attr) }
        // Own process group (pgid = pid): stopping signals exactly this tree
        posix_spawnattr_setflags(&attr, Int16(POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT))
        posix_spawnattr_setpgroup(&attr, 0)
        let argv = ([exec] + args).map { strdup($0) } + [nil]
        let envp = env.map { strdup("\($0.key)=\($0.value)") } + [nil]
        defer {
            argv.forEach { free($0) }
            envp.forEach { free($0) }
        }
        var child: pid_t = 0
        // CLOEXEC_DEFAULT closes everything else; keep 0-2 open via the actions above
        let rc = posix_spawn(&child, exec, &fa, &attr, argv, envp)
        close(pipeFds[1])
        guard rc == 0 else {
            close(pipeFds[0])
            throw NSError(domain: "tonyx", code: Int(rc), userInfo: [NSLocalizedDescriptionKey: "Couldn't start \(exec): \(String(cString: strerror(rc)))"])
        }
        pid = child
        fd = pipeFds[0]
        _ = fcntl(fd, F_SETFL, O_NONBLOCK)
        let rs = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
        rs.setEventHandler { [weak self] in self?.drain() }
        rs.setCancelHandler { [fd] in close(fd) }
        readSource = rs
        rs.resume()
        let es = DispatchSource.makeProcessSource(identifier: child, eventMask: .exit, queue: .main)
        es.setEventHandler { [weak self] in self?.reap() }
        exitSource = es
        es.resume()
    }

    var running: Bool { exitCode == nil }
    var tail: String { output.suffix(60).joined(separator: "\n") }

    private func drain() {
        var buf = [UInt8](repeating: 0, count: 16384)
        while true {
            let n = read(fd, &buf, buf.count)
            if n <= 0 {
                if n == 0 { readSource?.cancel() }
                break
            }
            partial += String(decoding: buf[0..<n], as: UTF8.self)
            while let nl = partial.firstIndex(of: "\n") {
                let line = String(partial[..<nl]).replacingOccurrences(of: "\r", with: "")
                partial = String(partial[partial.index(after: nl)...])
                add(line)
            }
            if partial.count > 4000 {  // a huge line without newline
                add(partial)
                partial = ""
            }
        }
    }

    private func add(_ raw: String) {
        // Drop terminal colors, then secrets
        let plain = raw.replacingOccurrences(of: "\u{1B}\\[[0-9;?]*[A-Za-z]", with: "", options: .regularExpression)
        let line = Redact.text(String(plain.prefix(400)))
        output.append(line)
        if output.count > maxLines { output.removeFirst(output.count - maxLines) }
        onLine?(line)
    }

    private func reap() {
        var status: Int32 = 0
        guard waitpid(pid, &status, WNOHANG) == pid else { return }
        drain()
        if !partial.isEmpty { add(partial); partial = "" }
        let code: Int32 = (status & 0x7F) == 0 ? (status >> 8) & 0xFF : 128 + (status & 0x7F)
        exitCode = code
        exitSource?.cancel()
        onExit?(code)
    }

    /// TERM to the whole group, KILL after `grace` seconds if it is still there
    func stop(grace: TimeInterval = 5) {
        guard running else { return }
        killpg(pid, SIGTERM)
        DispatchQueue.main.asyncAfter(deadline: .now() + grace) { [weak self] in
            guard let self, self.running else { return }
            killpg(self.pid, SIGKILL)
        }
    }
}

enum ProcEnv {
    /// GUI apps get a minimal PATH: add the usual tool folders so `node`, `python`... resolve for child tools
    static func make(_ extra: [String: String]) -> [String: String] {
        var env = ProcessInfo.processInfo.environment
        let path = ["/opt/homebrew/bin", "/opt/homebrew/sbin", "/usr/local/bin", Paths.home.path + "/.local/bin",
                    "/usr/bin", "/bin", "/usr/sbin", "/sbin"].joined(separator: ":")
        env["PATH"] = (env["PATH"].map { $0 + ":" } ?? "") + path
        env["FORCE_COLOR"] = "0"
        env["CI"] = env["CI"] ?? "1"
        for (k, v) in extra { env[k] = v }
        return env
    }
}

enum Net {
    /// True when something accepts TCP connections on 127.0.0.1:port (or ::1)
    static func listening(_ port: Int) -> Bool {
        for (family, addr) in [(AF_INET, "127.0.0.1"), (AF_INET6, "::1")] {
            let s = socket(family, SOCK_STREAM, 0)
            guard s >= 0 else { continue }
            defer { close(s) }
            var tv = timeval(tv_sec: 0, tv_usec: 300_000)
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
            var ok = false
            if family == AF_INET {
                var a = sockaddr_in()
                a.sin_family = sa_family_t(AF_INET)
                a.sin_port = in_port_t(UInt16(port).bigEndian)
                inet_pton(AF_INET, addr, &a.sin_addr)
                ok = withUnsafePointer(to: &a) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(s, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) } } == 0
            } else {
                var a = sockaddr_in6()
                a.sin6_family = sa_family_t(AF_INET6)
                a.sin6_port = in_port_t(UInt16(port).bigEndian)
                inet_pton(AF_INET6, addr, &a.sin6_addr)
                ok = withUnsafePointer(to: &a) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(s, $0, socklen_t(MemoryLayout<sockaddr_in6>.size)) } } == 0
            }
            if ok { return true }
        }
        return false
    }

    static func health(_ url: String, done: @escaping (Bool) -> Void) {
        guard let u = URL(string: url) else { return done(false) }
        var req = URLRequest(url: u, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 3)
        req.httpMethod = "GET"
        URLSession.shared.dataTask(with: req) { _, resp, _ in
            let code = (resp as? HTTPURLResponse)?.statusCode ?? 0
            DispatchQueue.main.async { done((200..<400).contains(code)) }
        }.resume()
    }
}

// MARK: - Projects

final class ProjectManager: ObservableObject {
    enum State: String { case stopped, starting, running, stopping, failed }

    final class Entry {
        var spec: ProjectSpec
        var state: State = .stopped
        var proc: ManagedProcess?
        var adoptedPid: pid_t?           // still running from an earlier Companion session
        var startedAt: Date?
        var exitCode: Int32?
        var lastError = ""
        var health = "na"                // ok / fail / na
        var restarts = 0
        var stopRequested = false
        var logs: [String] = []
        init(spec: ProjectSpec) { self.spec = spec }
    }

    @Published private(set) var entries: [Entry] = []
    private var config = AppConfig()
    private var timer: Timer?
    var onChange: (() -> Void)?

    init() {
        timer = Timer.scheduledTimer(withTimeInterval: 2, repeats: true) { [weak self] _ in self?.tick() }
    }

    func apply(_ cfg: AppConfig) {
        config = cfg
        var next: [Entry] = []
        for spec in cfg.projects {
            if let e = entries.first(where: { $0.spec.id == spec.id }) {
                e.spec = spec
                next.append(e)
            } else {
                next.append(Entry(spec: spec))
            }
        }
        // Removed from the config while running: stop what we started
        for e in entries where !next.contains(where: { $0 === e }) { e.proc?.stop() }
        entries = next
        adoptOrphans()
        changed()
    }

    func entry(_ id: String) -> Entry? { entries.first { $0.spec.id == id } }

    private func changed() {
        objectWillChange.send()
        saveState()
        onChange?()
    }

    // MARK: Actions (completion runs on the main thread)

    func start(_ id: String, done: @escaping (Bool, String) -> Void) {
        guard let e = entry(id) else { return done(false, "No such project") }
        if e.state == .running || e.state == .starting || e.adoptedPid != nil { return done(false, "Already running") }
        if e.state == .stopping { return done(false, "Still stopping") }
        // Never touch a process we didn't start: refuse when a port is taken
        if let busy = e.spec.ports.first(where: Net.listening) {
            e.state = .failed
            e.lastError = "Port \(busy) is already in use by another process"
            changed()
            return done(false, e.lastError)
        }
        launch(e)
        if e.state == .failed { return done(false, e.lastError) }
        // Report when it is up (or failed)
        waitStarted(e, done: done)
    }

    func stop(_ id: String, done: @escaping (Bool, String) -> Void) {
        guard let e = entry(id) else { return done(false, "No such project") }
        if let pid = e.adoptedPid {
            killpg(pid, SIGTERM)
            e.adoptedPid = nil
            e.state = .stopped
            changed()
            return done(true, "")
        }
        guard let p = e.proc, p.running else {
            e.state = .stopped
            changed()
            return done(true, "")
        }
        e.stopRequested = true
        e.state = .stopping
        changed()
        let finish = {
            p.stop(grace: 6)
            self.waitExit(p, timeout: 8) { ok in
                done(ok, ok ? "" : "It didn't stop in time")
            }
        }
        if let s = e.spec.stop {  // graceful stop command first, then the group signal
            do {
                let sp = try ManagedProcess(exec: s.exec, args: s.args, cwd: e.spec.cwd, env: env(for: e.spec), maxLines: 50)
                waitExit(sp, timeout: 15) { _ in finish() }
            } catch {
                finish()
            }
        } else {
            finish()
        }
    }

    func restart(_ id: String, done: @escaping (Bool, String) -> Void) {
        stop(id) { [weak self] ok, err in
            guard ok else { return done(false, err) }
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) { self?.start(id, done: done) }
        }
    }

    func logs(_ id: String) -> String {
        guard let e = entry(id) else { return "" }
        return (e.proc?.output ?? e.logs).suffix(60).joined(separator: "\n")
    }

    func stopAll() {
        for e in entries { e.proc?.stop(grace: 2) }
    }

    // MARK: Internals

    private func env(for spec: ProjectSpec) -> [String: String] {
        var extra = spec.envProfile.flatMap { config.envProfiles[$0] } ?? [:]
        for (k, v) in spec.env { extra[k] = v }
        return ProcEnv.make(extra)
    }

    private func launch(_ e: Entry) {
        e.stopRequested = false
        e.exitCode = nil
        e.lastError = ""
        e.health = "na"
        do {
            let p = try ManagedProcess(exec: e.spec.start.exec, args: e.spec.start.args, cwd: e.spec.cwd, env: env(for: e.spec))
            e.proc = p
            e.startedAt = Date()
            e.state = .starting
            Log.add("project", "\(e.spec.name) started (pid \(p.pid))")
            p.onExit = { [weak self, weak e] code in
                guard let self, let e, e.proc === p else { return }
                self.exited(e, code)
            }
        } catch {
            e.state = .failed
            e.lastError = error.localizedDescription
        }
        changed()
    }

    private func exited(_ e: Entry, _ code: Int32) {
        e.exitCode = code
        e.logs = e.proc?.output ?? []
        if e.stopRequested {
            e.state = .stopped
            Log.add("project", "\(e.spec.name) stopped")
        } else {
            e.state = .failed
            let lastLine = e.logs.last(where: { !$0.trimmingCharacters(in: .whitespaces).isEmpty }) ?? ""
            e.lastError = "Exited with code \(code)" + (lastLine.isEmpty ? "" : ": \(lastLine.prefix(160))")
            Log.add("project", "\(e.spec.name) exited \(code)")
            if e.spec.restart == "on-failure", e.restarts < e.spec.maxRestarts {
                e.restarts += 1
                let delay = Double(min(30, 2 << e.restarts))
                DispatchQueue.main.asyncAfter(deadline: .now() + delay) { [weak self] in
                    guard let self, e.state == .failed else { return }
                    Log.add("project", "\(e.spec.name) restart \(e.restarts)/\(e.spec.maxRestarts)")
                    self.launch(e)
                }
            }
        }
        changed()
    }

    /// Running = health URL answers, else an expected port listens, else alive after 3 s
    private func up(_ e: Entry, _ result: @escaping (Bool) -> Void) {
        if let h = e.spec.healthURL { return Net.health(h, done: result) }
        if !e.spec.ports.isEmpty { return result(e.spec.ports.allSatisfy(Net.listening)) }
        result(Date().timeIntervalSince(e.startedAt ?? Date()) >= 3)
    }

    private func waitStarted(_ e: Entry, done: @escaping (Bool, String) -> Void) {
        let deadline = Date().addingTimeInterval(TimeInterval(max(5, e.spec.startupTimeout)))
        let proc = e.proc
        func check() {
            guard e.proc === proc else { return done(false, "Replaced by another start") }
            if e.state == .failed || e.state == .stopped { return done(false, e.lastError.isEmpty ? "It stopped" : e.lastError) }
            up(e) { ok in
                if ok {
                    e.state = .running
                    e.health = e.spec.healthURL == nil ? "na" : "ok"
                    e.restarts = 0
                    self.changed()
                    return done(true, "")
                }
                if Date() > deadline {
                    e.lastError = "Not ready after \(e.spec.startupTimeout) s"
                    e.stopRequested = false
                    e.proc?.stop()  // a half-started project is stopped; its state stays failed
                    e.state = .failed
                    self.changed()
                    return done(false, e.lastError)
                }
                DispatchQueue.main.asyncAfter(deadline: .now() + 1, execute: check)
            }
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 1, execute: check)
    }

    private func waitExit(_ p: ManagedProcess, timeout: TimeInterval, done: @escaping (Bool) -> Void) {
        let deadline = Date().addingTimeInterval(timeout)
        func check() {
            if !p.running { return done(true) }
            if Date() > deadline { return done(false) }
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.25, execute: check)
        }
        check()
    }

    private var healthTick = 0
    private func tick() {
        healthTick += 1
        for e in entries {
            if let pid = e.adoptedPid, kill(pid, 0) != 0 {
                e.adoptedPid = nil
                e.state = .stopped
                changed()
            }
            guard e.state == .running, healthTick % 5 == 0, let h = e.spec.healthURL else { continue }
            Net.health(h) { ok in
                let v = ok ? "ok" : "fail"
                if e.health != v {
                    e.health = v
                    self.changed()
                }
            }
        }
    }

    // MARK: Stale processes from an earlier session

    private struct Saved: Codable {
        let id: String
        let pid: Int32
        let exec: String
    }

    private func saveState() {
        let list = entries.compactMap { e -> Saved? in
            if let p = e.proc, p.running { return Saved(id: e.spec.id, pid: p.pid, exec: e.spec.start.exec) }
            if let pid = e.adoptedPid { return Saved(id: e.spec.id, pid: pid, exec: e.spec.start.exec) }
            return nil
        }
        if let d = try? JSONEncoder().encode(list) { try? d.write(to: Paths.processState, options: .atomic) }
    }

    /// A process group we started before a crash is shown as running and can be
    /// stopped, but only if the pid still runs the same executable (pids get reused).
    private func adoptOrphans() {
        guard let d = try? Data(contentsOf: Paths.processState),
              let list = try? JSONDecoder().decode([Saved].self, from: d) else { return }
        for s in list {
            guard let e = entry(s.id), e.proc == nil, e.adoptedPid == nil, kill(s.pid, 0) == 0, getpgid(s.pid) == s.pid else { continue }
            var buf = [CChar](repeating: 0, count: 4 * Int(MAXPATHLEN))
            guard proc_pidpath(s.pid, &buf, UInt32(buf.count)) > 0 else { continue }
            let path = String(cString: buf)
            let want = (s.exec as NSString).resolvingSymlinksInPath
            guard path == want || path == s.exec || (path as NSString).lastPathComponent == (want as NSString).lastPathComponent else { continue }
            e.adoptedPid = s.pid
            e.state = .running
            e.lastError = "Still running from an earlier Companion session (no logs)"
            Log.add("project", "\(e.spec.name): adopted pid \(s.pid) from an earlier session")
        }
    }

    // MARK: TonyOS records

    func records() -> [[String]] {
        entries.map { e in
            let uptime = e.state == .running ? e.startedAt.map { Int(Date().timeIntervalSince($0)) } : nil
            let port = e.spec.ports.first
            return ["P", e.spec.id, e.spec.name, e.spec.kind, e.state.rawValue, Records.num(port),
                    Records.num(uptime.map { $0 / 10 * 10 }),  // 10 s steps: fewer resends
                    Records.num(e.exitCode), e.health, e.lastError]
        }
    }
}

import TonyXCore
