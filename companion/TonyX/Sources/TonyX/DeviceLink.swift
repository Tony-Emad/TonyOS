// The TonyX session with TonyOS: HELLO / WELCOME / AUTH / READY,
// pairing, verified commands with deduplication, and the telemetry schedule.
import AppKit
import Foundation
import TonyXCore

final class DeviceLink: ObservableObject {
    enum State: Equatable {
        case off, searching, handshake, needsPairing(String), pairing, ready
    }

    @Published private(set) var state: State = .off
    @Published private(set) var transportText = "Off"
    @Published private(set) var deviceFirmware = ""
    @Published private(set) var lastCommand = ""
    @Published var useSimulator: Bool {
        didSet {
            UserDefaults.standard.set(useSimulator, forKey: "tonyx.sim")
            if oldValue != useSimulator { switchTransport() }
        }
    }

    private var transport: LinkTransport
    private let rxResponse = Reassembler()
    private var nextId: UInt16 = 1
    private var macNonce = Data()
    private var verifier: CommandVerifier?
    private var interval: TimeInterval = 1
    private var timer: Timer?
    private var tickCount = 0
    private var lastSent: [MsgType: (Data, Date)] = [:]
    // Command ids already handled this session -> their final ACK (repeats get it again)
    private var handled: [String: Data] = [:]
    private var handledOrder: [String] = []
    private var inFlight = Set<String>()
    private var askedToPair = false  // once per connection: TonyOS still has to allow it

    // Data sources (set by AppModel)
    var router: CommandRouter!
    var telemetry: TelemetrySource!

    init() {
        let sim = UserDefaults.standard.bool(forKey: "tonyx.sim")
        useSimulator = sim
        transport = sim ? SimTransport() : BLETransport()
        wire()
    }

    var paired: Bool { Keychain.load() != nil }
    var deviceLabel: String { transport.deviceLabel }

    func start() {
        state = .searching
        transport.start()
    }

    func stop() {
        transport.stop()
        state = .off
    }

    private func switchTransport() {
        transport.stop()
        transport = useSimulator ? SimTransport() : BLETransport()
        wire()
        start()
    }

    private func wire() {
        transport.onState = { [weak self] s in self?.transportText = s }
        transport.onFragment = { [weak self] f in self?.onFragment(f) }
        transport.onReady = { [weak self] up in up ? self?.hello() : self?.lost() }
    }

    /// Forget the TonyOS key (pair again) and the remembered board
    func forget() {
        Keychain.delete()
        transport.forget()
        Log.add("link", "forgot the paired TonyOS")
        if state != .off { state = .needsPairing("Not paired") }
    }

    func pair() {
        guard case .needsPairing = state else { return }
        state = .pairing
        send(.pairReq, ["Q", Host.current().localizedName ?? "Mac"], on: .response)
        Log.add("link", "asked TonyOS to pair")
    }

    // MARK: Session

    private func hello() {
        macNonce = TonyXCrypto.random(16)
        verifier = nil
        handled.removeAll()
        handledOrder.removeAll()
        inFlight.removeAll()
        rxResponse.reset()
        lastSent.removeAll()
        state = .handshake
        let app = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "dev"
        let name = Host.current().localizedName ?? "Mac"
        send(.hello, ["H", "1", app, name, TonyXCrypto.hex(macNonce), Keychain.load()?.keyId ?? "-"], on: .response)
    }

    private func needsPairing(_ why: String) {
        state = .needsPairing(why)
        if !askedToPair {
            askedToPair = true
            pair()
        }
    }

    private func lost() {
        askedToPair = false
        timer?.invalidate()
        timer = nil
        verifier = nil
        if state != .off { state = .searching }
    }

    private func send(_ type: MsgType, _ fields: [String], on ch: Channel) {
        send(type, Records.encode([fields]), on: ch)
    }

    private func send(_ type: MsgType, _ payload: Data, on ch: Channel) {
        let frags = Frame.fragment(type: type.rawValue, id: nextId, payload: payload, maxFragment: transport.maxFragment)
        nextId &+= 1
        if frags.isEmpty { return Log.add("link", "message \(type) too big (\(payload.count) bytes)") }
        transport.send(frags, on: ch)
    }

    private func onFragment(_ f: Data) {
        switch rxResponse.feed(f, nowMs: monotonicMs()) {
        case .done(let m): handle(m)
        case .badVersion: Log.add("link", "TonyOS speaks another protocol version")
        default: break
        }
    }

    private func handle(_ m: Message) {
        guard let type = MsgType(rawValue: m.type) else { return }
        let rec = Records.parse(m.payload).first ?? []
        func f(_ i: Int) -> String { i < rec.count ? rec[i] : "" }
        switch type {
        case .welcome:
            deviceFirmware = f(2)
            if let iv = Int(f(5)), iv >= 500 { interval = Double(iv) / 1000 }
            guard let k = Keychain.load(), f(3) == "1", let key = TonyXCrypto.unhex(k.key),
                  let dn = TonyXCrypto.unhex(f(4)), dn.count == 16 else {
                needsPairing(paired ? "TonyOS doesn't know this Mac's key" : "Not paired")
                return
            }
            let proof = TonyXCrypto.authProof(key: key, deviceNonce: dn, macNonce: macNonce)
            send(.auth, ["A", TonyXCrypto.hex(proof)], on: .response)
        case .ready:
            if f(1) == "1", let k = Keychain.load(), let key = TonyXCrypto.unhex(k.key) {
                verifier = CommandVerifier(key: key, macNonce: macNonce)
                state = .ready
                Log.add("link", "ready (TonyOS \(deviceFirmware))")
                startTelemetry()
            } else {
                needsPairing(f(2) == "bad key" ? "TonyOS rejected the saved key" : "Not paired")
            }
        case .pairKey:
            guard case .pairing = state, let key = TonyXCrypto.unhex(f(1)), key.count == 32, f(2).count == 16 else { return }
            Keychain.save(.init(key: f(1), keyId: f(2), device: transport.deviceLabel))
            Log.add("link", "paired (key \(f(2).prefix(4))…)")
            hello()
        case .pairDeny:
            state = .needsPairing(f(1) == "timeout" ? "No answer on TonyOS" : "Declined on TonyOS")
        case .config:
            if let iv = Int(f(1)), iv >= 500, iv <= 10000 {
                interval = Double(iv) / 1000
                if state == .ready { startTelemetry() }
            }
        case .cmd:
            command(m.payload)
        case .error:
            Log.add("link", "TonyOS error: \(f(1)) \(f(2))")
        default:
            break
        }
    }

    // MARK: Commands

    private func ack(_ id: String, _ status: String, _ error: String = "", data: String = "") -> Data {
        var p = Records.line(["K", id, status, error])
        if !data.isEmpty { p += data }
        return Data(p.utf8)
    }

    private func command(_ payload: Data) {
        guard let v = verifier else { return }
        switch v.verify(payload) {
        case .failure(let e):
            Log.add("security", "rejected a command from TonyOS: \(e)")
            send(.error, ["E", "auth", "command rejected (\(e))"], on: .response)
        case .success(let c):
            if let done = handled[c.id] {  // a retry: answer again, don't run again
                send(.ack, done, on: .response)
                return
            }
            if inFlight.contains(c.id) {
                send(.ack, ack(c.id, "accepted"), on: .response)
                return
            }
            inFlight.insert(c.id)
            send(.ack, ack(c.id, "accepted"), on: .response)
            lastCommand = "\(c.action) \(c.target)"
            Log.add("command", "\(c.action) \(c.target)")
            router.run(c.action, target: c.target, value: c.value) { [weak self] status, error, data in
                guard let self else { return }
                let final = self.ack(c.id, status, error, data: data)
                self.inFlight.remove(c.id)
                self.handled[c.id] = final
                self.handledOrder.append(c.id)
                if self.handledOrder.count > 64 { self.handled[self.handledOrder.removeFirst()] = nil }
                if self.state == .ready { self.send(.ack, final, on: .response) }
                self.pushNow()  // the new state shows right away
            }
        }
    }

    // MARK: Telemetry

    private func startTelemetry() {
        timer?.invalidate()
        tickCount = 0
        let t = Timer(timeInterval: interval, repeats: true) { [weak self] _ in self?.tick() }
        t.tolerance = interval * 0.1
        RunLoop.main.add(t, forMode: .common)
        timer = t
        tick()
    }

    func pushNow() {
        guard state == .ready else { return }
        for (type, data) in telemetry.lists() { sendIfChanged(type, data, heartbeat: 0) }
    }

    private func tick() {
        guard state == .ready else { return }
        tickCount += 1
        send(.sys, telemetry.system(), on: .telemetry)
        let lists = telemetry.lists()
        for (type, data) in lists {
            // Repeat unchanged lists now and then; the board keeps the last ones
            let hb: TimeInterval = type == .procs ? 3 : type == .ai ? 60 : 20
            if type == .procs && tickCount % max(1, Int(3 / interval)) != 0 { continue }
            sendIfChanged(type, data, heartbeat: hb)
        }
    }

    private func sendIfChanged(_ type: MsgType, _ data: Data, heartbeat: TimeInterval) {
        if let (prev, at) = lastSent[type], prev == data, heartbeat == 0 || Date().timeIntervalSince(at) < heartbeat { return }
        lastSent[type] = (data, Date())
        send(type, data, on: .telemetry)
    }
}

/// What the link sends: implemented by AppModel
protocol TelemetrySource: AnyObject {
    func system() -> Data
    func lists() -> [(MsgType, Data)]
}

/// Maps TonyOS actions to registered targets. Unknown actions and IDs are refused;
/// nothing from TonyOS is ever used as a path, executable or argument.
final class CommandRouter {
    typealias Done = (_ status: String, _ error: String, _ data: String) -> Void
    unowned let model: AppModel

    init(model: AppModel) { self.model = model }

    func run(_ action: String, target: String, value: String, done: @escaping Done) {
        let cfg = model.config.config
        let perm = cfg.permissions
        let result: (Bool, String) -> Void = { ok, err in done(ok ? "ok" : "error", err, "") }
        func denied() { done("denied", "Turned off in TonyX for Mac", "") }
        func unknown() { done("unknown", "Not set up on the Mac", "") }
        if model.paused { return done("denied", "TonyX for Mac is paused", "") }

        switch action {
        case "proj.start", "proj.stop", "proj.restart", "proj.logs":
            guard perm.projects || action == "proj.logs" else { return denied() }
            guard model.projects.entry(target) != nil else { return unknown() }
            switch action {
            case "proj.start": model.projects.start(target, done: result)
            case "proj.stop": model.projects.stop(target, done: result)
            case "proj.restart": model.projects.restart(target, done: result)
            default: done("ok", "", model.projects.logs(target))
            }
        case "git.open":
            guard let r = cfg.repos.first(where: { $0.id == target }) else { return unknown() }
            result(GitService.open(r), "Couldn't open it")
        case "qa.run", "qa.stop":
            guard perm.tests else { return denied() }
            guard let s = cfg.testSuites.first(where: { $0.id == target }) else { return unknown() }
            if action == "qa.run" { model.jobs.start(.test, s, done: result) } else { result(model.jobs.stop(.test, target), "Not running") }
        case "build.run", "build.stop":
            guard perm.builds else { return denied() }
            guard let b = cfg.builds.first(where: { $0.id == target }) else { return unknown() }
            if action == "build.run" { model.jobs.start(.build, b, done: result) } else { result(model.jobs.stop(.build, target), "Not running") }
        case "wf.run":
            guard perm.workflows else { return denied() }
            guard let w = cfg.workflows.first(where: { $0.id == target }) else { return unknown() }
            model.jobs.start(.workflow, w, done: result)
        case "app.open":
            guard perm.apps else { return denied() }
            guard let a = cfg.quickApps.first(where: { $0.id == target }) else { return unknown() }
            MacActions.open(bundleId: a.bundleId, done: result)
        case "media.toggle", "media.next", "media.prev":
            guard perm.media else { return denied() }
            let key: MacActions.MediaKey = action == "media.toggle" ? .play : action == "media.next" ? .next : .previous
            result(MacActions.media(key), "Needs Accessibility permission")
        case "media.mute":
            guard perm.media else { return denied() }
            result(Volume.toggleMute(), "No output device")
        case "media.volume":
            guard perm.media else { return denied() }
            guard let v = Int(value), (0...100).contains(v) else { return done("error", "Bad volume", "") }
            result(Volume.set(v), "This output device has no volume control")
        case "nav.back", "nav.forward", "nav.reload", "nav.newtab":
            guard perm.system else { return denied() }
            guard model.frontProfile == "browser" else { return done("error", "A browser isn't in front", "") }
            let keys: [String: CGKeyCode] = ["nav.back": 33, "nav.forward": 30, "nav.reload": 15, "nav.newtab": 17]  // [ ] R T
            result(MacActions.keys(keys[action]!, .maskCommand), "Needs Accessibility permission")
        case "mac.lock":
            guard perm.system else { return denied() }
            result(MacActions.lock(), "Needs Accessibility permission")
        case "mac.screenshot":
            guard perm.system else { return denied() }
            MacActions.screenshot(folder: cfg.screenshotFolder, done: result)
        case "refresh":
            model.ai.refresh(force: true)
            model.refreshSlow()
            done("ok", "", "")
        default:
            unknown()
        }
    }
}
