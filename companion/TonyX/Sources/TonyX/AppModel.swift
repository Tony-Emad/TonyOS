// Ties the services together and produces the telemetry TonyOS gets.
import AppKit
import Foundation
import TonyXCore
import ServiceManagement

final class AppModel: ObservableObject, TelemetrySource {
    let config = ConfigStore()
    let projects = ProjectManager()
    let jobs = JobRunner()
    let git = GitService()
    let ai = AIUsageCenter()
    let link = DeviceLink()
    private let monitor = SystemMonitor()
    private let procSampler = ProcessSampler()

    @Published private(set) var snapshot = SystemSnapshot()
    @Published private(set) var frontApp = ""
    @Published var paused = false {
        didSet { UserDefaults.standard.set(paused, forKey: "tonyx.paused") }
    }
    private(set) var frontBundle = ""
    var frontProfile: String { Profiles.profile(frontBundle, config.config) }

    private var procs: (cpu: [ProcessSampler.Proc], mem: [ProcessSampler.Proc]) = ([], [])
    private var procsAt = Date.distantPast
    private var slowTimer: Timer?
    private var sampledAt = Date.distantPast

    init() {
        paused = UserDefaults.standard.bool(forKey: "tonyx.paused")
        link.router = CommandRouter(model: self)
        link.telemetry = self
        let push: () -> Void = { [weak self] in self?.link.pushNow() }
        config.onChange = { [weak self] in
            guard let self else { return }
            self.projects.apply(self.config.config)
            self.git.refresh(self.config.config.repos)
            push()
        }
        projects.onChange = push
        jobs.onChange = push
        git.onChange = push
        ai.onChange = push
        projects.apply(config.config)
        config.watch()

        let ws = NSWorkspace.shared
        updateFront(ws.frontmostApplication)
        ws.notificationCenter.addObserver(forName: NSWorkspace.didActivateApplicationNotification, object: nil, queue: .main) { [weak self] n in
            self?.updateFront(n.userInfo?[NSWorkspace.applicationUserInfoKey] as? NSRunningApplication)
            push()
        }
        NotificationCenter.default.addObserver(forName: NSApplication.willTerminateNotification, object: nil, queue: .main) { [weak self] _ in
            // Child processes don't outlive the Companion
            self?.projects.stopAll()
            self?.jobs.stopAll()
        }
        slowTimer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in self?.refreshSlow() }
        refreshSlow()
        ai.refresh(force: true)
        link.start()
    }

    private func updateFront(_ app: NSRunningApplication?) {
        frontBundle = app?.bundleIdentifier ?? ""
        frontApp = app?.localizedName ?? ""
    }

    private var slowTicks = 0
    func refreshSlow() {
        slowTicks += 1
        ai.refresh()
        if slowTicks % 3 == 1 { git.refresh(config.config.repos) }  // every 15 s
        // Keep the menu's numbers fresh even with no TonyOS connected
        if Date().timeIntervalSince(sampledAt) > 4 { _ = system() }
    }

    // MARK: TelemetrySource

    func system() -> Data {
        let s = monitor.sample()
        sampledAt = Date()
        snapshot = s
        return s.encode()
    }

    func lists() -> [(MsgType, Data)] {
        let cfg = config.config
        if Date().timeIntervalSince(procsAt) >= 2.5 {
            procs = procSampler.sample(limit: 5)
            procsAt = Date()
        }
        var p: [[String]] = []
        for x in procs.cpu { p.append(["C", String(x.pid), x.name, String(Int((x.cpu * 10).rounded())), String(x.memMB)]) }
        for x in procs.mem { p.append(["M", String(x.pid), x.name, String(Int((x.cpu * 10).rounded())), String(x.memMB)]) }

        var dev = git.records(cfg.repos) + jobs.records(cfg)
        for a in cfg.quickApps where cfg.permissions.apps { dev.append(["A", a.id, a.name]) }

        var ctx: [[String]] = [["F", frontBundle, frontApp, frontProfile]]
        if let v = Volume.get() { ctx.append(["V", String(v.volume), v.muted ? "1" : "0"]) }
        let ax = MacActions.accessibility, perm = cfg.permissions
        for (k, on) in [("media", ax && perm.media), ("keys", ax && perm.system), ("lock", ax && perm.system),
                        ("screenshot", MacActions.screenCapture && perm.system), ("notifications", false)] {
            ctx.append(["K", k, on ? "1" : "0"])
        }
        return [(.procs, Records.encode(p)), (.ai, Records.encode(ai.records())),
                (.projects, Records.encode(projects.records())), (.dev, Records.encode(dev)), (.ctx, Records.encode(ctx))]
    }

    // MARK: Launch at login

    var launchAtLogin: Bool {
        get { SMAppService.mainApp.status == .enabled }
        set {
            do {
                if newValue { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() }
            } catch {
                Log.add("app", "launch at login: \(error.localizedDescription)")
            }
            objectWillChange.send()
        }
    }
}
