// Menu bar menu and the settings window.
import AppKit
import TonyXCore
import SwiftUI

@main
enum Entry {
    static func main() {
        // Claude Code status line relay: no UI, exits right away
        if CommandLine.arguments.contains("--claude-statusline") { ClaudeRelay.run() }
        TonyXApp.main()
    }
}

struct TonyXApp: App {
    @StateObject private var model = AppModel()

    var body: some Scene {
        // A normal window at launch (and when the app is opened again): the menu bar
        // icon alone can hide behind the notch
        Window("TonyX", id: "main") {
            MainWindow(model: model, link: model.link, ai: model.ai, projects: model.projects)
        }
        .windowResizability(.contentSize)
        MenuBarExtra {
            MenuContent(model: model, link: model.link, projects: model.projects)
        } label: {
            Image(systemName: model.link.state == .ready ? "dot.radiowaves.left.and.right" : "antenna.radiowaves.left.and.right.slash")
        }
        .menuBarExtraStyle(.window)
        Settings {
            SettingsView(model: model, link: model.link, config: model.config, ai: model.ai, log: Log.shared)
        }
    }
}

func stateText(_ s: DeviceLink.State) -> (String, Color) {
    switch s {
    case .off: return ("Off", .secondary)
    case .searching: return ("Looking for TonyOS", .orange)
    case .handshake: return ("Connecting", .orange)
    case .needsPairing(let why): return ("Not paired – \(why)", .orange)
    case .pairing: return ("Allow this Mac on TonyOS…", .blue)
    case .ready: return ("Connected", .green)
    }
}

struct MenuContent: View {
    @ObservedObject var model: AppModel
    @ObservedObject var link: DeviceLink
    @ObservedObject var projects: ProjectManager

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                let (t, c) = stateText(link.state)
                Circle().fill(c).frame(width: 9, height: 9)
                VStack(alignment: .leading, spacing: 1) {
                    Text("TonyX").font(.headline)
                    Text(t).font(.caption).foregroundStyle(.secondary)
                }
                Spacer()
                if case .needsPairing = link.state {
                    Button("Pair") { link.pair() }.buttonStyle(.borderedProminent)
                }
            }
            Text(link.transportText).font(.caption2).foregroundStyle(.secondary)
            if model.paused {
                Label("Paused: TonyOS commands are refused", systemImage: "pause.circle").font(.caption).foregroundStyle(.orange)
            }
            Divider()
            let s = model.snapshot
            HStack(spacing: 16) {
                stat("CPU", s.cpuX10.map { String(format: "%.0f%%", Double($0) / 10) } ?? "--")
                stat("Memory", s.memTotalMB > 0 ? String(format: "%.1f / %.0f GB", Double(s.memUsedMB) / 1024, Double(s.memTotalMB) / 1024) : "--")
                stat("Swap", String(format: "%.1f GB", Double(s.swapUsedMB) / 1024))
                stat("Battery", s.battery.map { "\($0)%" } ?? "—")
            }
            if !projects.entries.isEmpty {
                Divider()
                Text("Projects").font(.caption).foregroundStyle(.secondary)
                ForEach(projects.entries, id: \.spec.id) { e in
                    HStack {
                        Circle().fill(color(e.state)).frame(width: 7, height: 7)
                        Text(e.spec.name).lineLimit(1)
                        Spacer()
                        if e.state == .running || e.state == .starting {
                            Button("Stop") { projects.stop(e.spec.id) { _, _ in } }.controlSize(.small)
                        } else {
                            Button("Start") { projects.start(e.spec.id) { _, _ in } }.controlSize(.small)
                        }
                    }
                }
            }
            Divider()
            HStack {
                Toggle("Pause", isOn: $model.paused).toggleStyle(.switch).controlSize(.mini)
                Spacer()
                SettingsLink { Text("Settings…") }
                Button("Quit") { NSApp.terminate(nil) }
            }
        }
        .padding(14)
        .frame(width: 320)
    }

    private func stat(_ k: String, _ v: String) -> some View {
        VStack(alignment: .leading) {
            Text(k).font(.caption2).foregroundStyle(.secondary)
            Text(v).font(.system(.body, design: .rounded).monospacedDigit())
        }
    }

    private func color(_ s: ProjectManager.State) -> Color {
        switch s {
        case .running: return .green
        case .starting, .stopping: return .orange
        case .failed: return .red
        case .stopped: return .secondary
        }
    }
}

struct SettingsView: View {
    @ObservedObject var model: AppModel
    @ObservedObject var link: DeviceLink
    @ObservedObject var config: ConfigStore
    @ObservedObject var ai: AIUsageCenter
    @ObservedObject var log: Log
    @State private var relayMessage = ""

    var body: some View {
        TabView {
            device.tabItem { Label("Device", systemImage: "dot.radiowaves.left.and.right") }
            registry.tabItem { Label("Projects", systemImage: "folder") }
            aiTab.tabItem { Label("AI", systemImage: "gauge.with.dots.needle.33percent") }
            permissions.tabItem { Label("Permissions", systemImage: "lock.shield") }
            diagnostics.tabItem { Label("Diagnostics", systemImage: "stethoscope") }
        }
        .frame(width: 620, height: 460)
    }

    private var device: some View {
        Form {
            Section("Connection") {
                LabeledContent("Status", value: stateText(link.state).0)
                LabeledContent("Transport", value: link.transportText)
                if !link.deviceFirmware.isEmpty { LabeledContent("TonyOS", value: link.deviceFirmware) }
                if !link.lastCommand.isEmpty { LabeledContent("Last command", value: link.lastCommand) }
                Toggle("Connect to the TonyOS simulator instead (127.0.0.1)", isOn: $link.useSimulator)
            }
            Section("Pairing") {
                LabeledContent("Paired", value: link.paired ? "Yes (key in the Keychain)" : "No")
                HStack {
                    if case .needsPairing = link.state { Button("Pair with TonyOS") { link.pair() } }
                    Button("Forget TonyOS", role: .destructive) { link.forget() }
                }
                Text("Pairing: turn TonyX on in TonyOS (TonyX > settings). macOS asks for the 6-digit code TonyOS shows; then click Pair and allow this Mac on TonyOS.")
                    .font(.caption).foregroundStyle(.secondary)
            }
            Section("General") {
                Toggle("Launch at login", isOn: Binding(get: { model.launchAtLogin }, set: { model.launchAtLogin = $0 }))
                Toggle("Pause (refuse every TonyOS command)", isOn: $model.paused)
            }
        }
        .formStyle(.grouped)
    }

    private var registry: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Projects, repositories, test suites, builds, workflows and quick apps are set up in config.json on this Mac. TonyOS only sends their IDs. Executables need absolute paths and run without a shell.")
                .font(.callout).foregroundStyle(.secondary)
            HStack {
                Button("Open config.json") { NSWorkspace.shared.open(Paths.config) }
                Button("Open the example") { NSWorkspace.shared.open(Paths.exampleConfig) }
                Button("Reload") { config.reload() }
                Spacer()
                Button("Show folder") { NSWorkspace.shared.activateFileViewerSelecting([Paths.config]) }
            }
            List {
                Section("Loaded") {
                    let c = config.config
                    Text("\(c.projects.count) projects · \(c.repos.count) repos · \(c.testSuites.count) test suites · \(c.builds.count) builds · \(c.workflows.count) workflows · \(c.quickApps.count) apps")
                    ForEach(c.projects) { p in
                        VStack(alignment: .leading) {
                            Text(p.name).bold()
                            Text("\(p.start.exec) \(p.start.args.joined(separator: " "))").font(.caption.monospaced()).foregroundStyle(.secondary)
                            Text(p.cwd + (p.ports.isEmpty ? "" : " · ports \(p.ports.map(String.init).joined(separator: ", "))")).font(.caption).foregroundStyle(.secondary)
                        }
                    }
                }
                if !config.problems.isEmpty {
                    Section("Problems (these entries are skipped)") {
                        ForEach(config.problems, id: \.self) { Text($0).foregroundStyle(.red).font(.caption) }
                    }
                }
            }
        }
        .padding()
    }

    private var aiTab: some View {
        Form {
            ForEach(ai.providers, id: \.id) { p in
                Section(p.name) {
                    let r = ai.reports[p.id]
                    LabeledContent("Status", value: r?.status.rawValue ?? "…")
                    LabeledContent("Source", value: p.sourceDescription)
                    if let r, !r.account.isEmpty { LabeledContent("Account", value: r.account) }
                    ForEach(r?.windows ?? [], id: \.label) { w in
                        LabeledContent(w.label, value: w.usedPct.map { String(format: "%.0f%% used", $0) } ?? "Quota unavailable")
                    }
                    if let m = r?.message, !m.isEmpty { Text(m).font(.caption).foregroundStyle(.secondary) }
                }
            }
            Section("Claude Code status line relay") {
                Text("Claude Code gives its plan limits only to a status line command. This sets TonyX for Mac as that command; it saves just the limits and prints a short line (model, 5h %, 7d %).")
                    .font(.caption).foregroundStyle(.secondary)
                HStack {
                    Button(ClaudeRelay.installed() ? "Installed" : "Install relay") {
                        switch ClaudeRelay.install() {
                        case .done: relayMessage = "Done. It updates after Claude Code's next reply."
                        case .alreadyHasStatusLine(let cmd): relayMessage = "You already have a status line (\(cmd)). Not changed: set statusLine.command to \(ClaudeRelay.command) yourself to use the relay."
                        case .failed(let e): relayMessage = "Couldn't install: \(e)"
                        }
                    }.disabled(ClaudeRelay.installed())
                    Button("Refresh now") { ai.refresh(force: true) }
                }
                if !relayMessage.isEmpty { Text(relayMessage).font(.caption) }
            }
            Text("Codex limits come from the Codex CLI's own session logs. They show your ChatGPT plan's Codex limits, not OpenAI API billing.")
                .font(.caption).foregroundStyle(.secondary)
        }
        .formStyle(.grouped)
    }

    private var permissions: some View {
        let p = config.config.permissions
        func toggle(_ title: String, _ kp: WritableKeyPath<Permissions, Bool>) -> some View {
            Toggle(title, isOn: Binding(get: { p[keyPath: kp] }, set: { v in var n = p; n[keyPath: kp] = v; config.setPermissions(n) }))
        }
        return Form {
            Section("TonyOS may…") {
                toggle("Start, stop and restart projects", \.projects)
                toggle("Run test suites", \.tests)
                toggle("Run builds", \.builds)
                toggle("Run workflows", \.workflows)
                toggle("Open quick apps", \.apps)
                toggle("Control media and volume", \.media)
                toggle("Lock, take screenshots, send browser shortcuts", \.system)
            }
            Section("macOS permissions") {
                LabeledContent("Accessibility (media keys, shortcuts, lock)", value: MacActions.accessibility ? "Allowed" : "Not allowed")
                LabeledContent("Screen Recording (screenshots)", value: MacActions.screenCapture ? "Allowed" : "Not allowed")
                HStack {
                    Button("Ask for Accessibility") { MacActions.askAccessibility() }
                    Button("Ask for Screen Recording") { _ = CGRequestScreenCaptureAccess() }
                }
                Text("Reading other apps' notifications isn't possible with public macOS APIs, so TonyOS shows that feature as unavailable.")
                    .font(.caption).foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
    }

    private var diagnostics: some View {
        VStack(alignment: .leading) {
            HStack {
                Text("Log (secrets are redacted)").font(.headline)
                Spacer()
                Button("Copy") {
                    let f = DateFormatter()
                    f.dateFormat = "HH:mm:ss"
                    let text = log.lines.map { "\(f.string(from: $0.time)) \($0.tag): \($0.text)" }.joined(separator: "\n")
                    NSPasteboard.general.clearContents()
                    NSPasteboard.general.setString(text, forType: .string)
                }
            }
            List(log.lines.reversed()) { l in
                HStack(alignment: .top) {
                    Text(l.time, style: .time).font(.caption.monospaced()).foregroundStyle(.secondary)
                    Text(l.tag).font(.caption.bold()).frame(width: 64, alignment: .leading)
                    Text(l.text).font(.caption).textSelection(.enabled)
                }
            }
        }
        .padding()
    }
}


// MARK: - Main window

let claudeOrange = Color(red: 0.85, green: 0.47, blue: 0.34)

/// "5:39 PM · in 2 h 14 min" today, "Thu, Nov 12 at 8:59 AM · in 5 d 18 h" later
func resetLine(_ d: Date?) -> String {
    guard let d else { return "" }
    let left = d.timeIntervalSinceNow
    guard left > 0 else { return "Resetting now" }
    let f = DateComponentsFormatter()
    f.allowedUnits = left >= 86400 ? [.day, .hour] : [.hour, .minute]
    f.unitsStyle = .abbreviated
    return resetText(d) + " · in " + (f.string(from: left) ?? "")
}

struct Card<Content: View>: View {
    let title: String
    var trailing: AnyView? = nil
    @ViewBuilder var content: Content
    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text(title.uppercased()).font(.caption.weight(.semibold)).foregroundStyle(.secondary).tracking(0.8)
                Spacer()
                if let trailing { trailing }
            }
            content
        }
        .padding(14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 14).fill(.background.secondary))
        .overlay(RoundedRectangle(cornerRadius: 14).strokeBorder(.separator.opacity(0.5)))
    }
}

struct UsageBar: View {
    let label: String
    let pct: Double?        // used
    let left: Bool          // show "% left"
    let color: Color
    let detail: String
    var estimated = false
    var body: some View {
        VStack(alignment: .leading, spacing: 5) {
            HStack {
                Text(label)
                if estimated {
                    Text("Estimate").font(.caption2.weight(.semibold)).padding(.horizontal, 6).padding(.vertical, 1)
                        .background(Capsule().fill(.quaternary))
                }
                Spacer()
                if let pct {
                    Text((estimated ? "≈ " : "") + (left ? String(format: "%.0f%% left", 100 - pct) : String(format: "%.0f%%", pct)))
                        .monospacedDigit().foregroundStyle(pct >= 85 ? .red : .primary)
                } else {
                    Text("Unavailable").foregroundStyle(.secondary)
                }
            }
            GeometryReader { g in
                ZStack(alignment: .leading) {
                    Capsule().fill(.quaternary)
                    Capsule().fill(pct.map { $0 >= 85 } == true ? Color.red : color)
                        .frame(width: g.size.width * CGFloat(max(0, min(1, (left ? 100 - (pct ?? 0) : (pct ?? 0)) / 100))))
                }
            }
            .frame(height: 7)
            .animation(.easeOut(duration: 0.4), value: pct)
            if !detail.isEmpty { Text(detail).font(.caption).foregroundStyle(.secondary) }
        }
    }
}

struct Ring: View {
    let title: String
    let value: Double   // 0..100
    let text: String
    let sub: String
    let color: Color
    var body: some View {
        VStack(spacing: 6) {
            ZStack {
                Circle().trim(from: 0, to: 0.75).stroke(.quaternary, style: StrokeStyle(lineWidth: 9, lineCap: .round)).rotationEffect(.degrees(135))
                Circle().trim(from: 0, to: 0.75 * max(0, min(1, value / 100)))
                    .stroke(color, style: StrokeStyle(lineWidth: 9, lineCap: .round)).rotationEffect(.degrees(135))
                    .animation(.easeOut(duration: 0.5), value: value)
                Text(text).font(.system(.title3, design: .rounded).weight(.semibold)).monospacedDigit()
            }
            .frame(width: 84, height: 84)
            Text(title).font(.caption.weight(.semibold)).foregroundStyle(.secondary)
            Text(sub).font(.caption2).foregroundStyle(.secondary).monospacedDigit()
        }
        .frame(maxWidth: .infinity)
    }
}

struct MainWindow: View {
    @ObservedObject var model: AppModel
    @ObservedObject var link: DeviceLink
    @ObservedObject var ai: AIUsageCenter
    @ObservedObject var projects: ProjectManager
    @State private var relayNote = ""
    @State private var calibrating = false

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                header
                if link.state != .ready { setup }
                live
                usage
                projectList
                footer
            }
            .padding(18)
        }
        .frame(width: 560, height: 720)
        .sheet(isPresented: $calibrating) { CalibrateSheet(ai: ai, done: { calibrating = false }) }
    }

    // MARK: Header

    private var header: some View {
        HStack(spacing: 14) {
            Image(nsImage: NSApp.applicationIconImage).resizable().frame(width: 58, height: 58)
            VStack(alignment: .leading, spacing: 4) {
                Text("TonyX").font(.title.bold())
                let (t, c) = stateText(link.state)
                HStack(spacing: 6) {
                    Circle().fill(c).frame(width: 8, height: 8)
                    Text(t).font(.callout)
                }
                .padding(.horizontal, 10).padding(.vertical, 4)
                .background(Capsule().fill(c.opacity(0.14)))
            }
            Spacer()
            if case .needsPairing = link.state {
                Button("Pair") { link.pair() }.buttonStyle(.borderedProminent).controlSize(.large)
            }
        }
    }

    // MARK: Setup checklist

    private var setup: some View {
        let found = link.transportText.hasPrefix("Connected") || link.state != .searching
        let bonded = link.state != .searching && link.state != .off
        return Card(title: "Connect your TonyOS panel") {
            step(1, done: found, active: !found, "Open TonyX on the panel", "It turns the panel's Bluetooth for this Mac on.")
            step(2, done: bonded, active: found && !bonded, "Type the 6-digit code", "macOS asks for the code the panel shows.")
            step(3, done: link.state == .ready, active: bonded, "Tap Allow on the panel",
                 link.state == .pairing ? "The panel is asking now." : "Then data starts flowing.")
            Text(link.transportText).font(.caption).foregroundStyle(.secondary)
        }
    }

    private func step(_ n: Int, done: Bool, active: Bool, _ title: String, _ hint: String) -> some View {
        HStack(alignment: .top, spacing: 10) {
            ZStack {
                Circle().fill(done ? Color.green : active ? Color.accentColor : Color.secondary.opacity(0.25)).frame(width: 24, height: 24)
                if done { Image(systemName: "checkmark").font(.caption.bold()).foregroundStyle(.white) }
                else { Text("\(n)").font(.caption.bold()).foregroundStyle(active ? .white : .secondary) }
            }
            VStack(alignment: .leading, spacing: 2) {
                Text(title).fontWeight(active ? .semibold : .regular).foregroundStyle(done ? .secondary : .primary)
                if active { Text(hint).font(.caption).foregroundStyle(.secondary) }
            }
        }
    }

    // MARK: Live

    private var live: some View {
        let s = model.snapshot
        let cpu = Double(s.cpuX10 ?? 0) / 10
        let ram = s.memTotalMB > 0 ? 100 * Double(s.memUsedMB) / Double(s.memTotalMB) : 0
        let swap = s.swapTotalMB > 0 ? 100 * Double(s.swapUsedMB) / Double(s.swapTotalMB) : 0
        return Card(title: "This Mac") {
            HStack {
                Ring(title: "CPU", value: cpu, text: String(format: "%.0f%%", cpu), sub: "\(s.cores.count) cores",
                     color: cpu >= 85 ? .red : cpu >= 70 ? .orange : .cyan)
                Ring(title: "MEMORY", value: ram, text: String(format: "%.0f%%", ram),
                     sub: String(format: "%.1f / %.0f GB", Double(s.memUsedMB) / 1024, Double(s.memTotalMB) / 1024),
                     color: s.pressure == 2 ? .red : s.pressure == 1 ? .orange : .purple)
                Ring(title: "SWAP", value: swap, text: String(format: "%.1f GB", Double(s.swapUsedMB) / 1024),
                     sub: s.swapTotalMB > 0 ? String(format: "of %.0f GB", Double(s.swapTotalMB) / 1024) : "Not in use",
                     color: s.swapUsedMB >= 4096 ? .red : s.swapUsedMB >= 1024 ? .orange : .teal)
                if let b = s.battery {
                    Ring(title: "BATTERY", value: Double(b), text: "\(b)%", sub: s.charging ? "Charging" : s.onAC ? "Plugged in" : "On battery",
                         color: b <= 15 && !s.onAC ? .red : .green)
                }
            }
        }
    }

    // MARK: AI usage

    private var usage: some View {
        VStack(spacing: 14) {
            ForEach(ai.providers, id: \.id) { p in
                let r = ai.reports[p.id]
                Card(title: p.name, trailing: AnyView(Text(r?.account ?? "").font(.caption).foregroundStyle(.secondary))) {
                    let windows = r?.windows ?? []
                    if p.id == "claude" && (windows.isEmpty || windows.contains(where: \.estimated)) {
                        HStack {
                            Text(windows.isEmpty ? "" : "Estimated from this Mac's tokens. Exact after any terminal `claude` reply.")
                                .font(.caption).foregroundStyle(.secondary)
                            Spacer()
                            Button("Calibrate…") { calibrating = true }
                        }
                        if !ClaudeRelay.installed() || windows.isEmpty { relayCallout }
                    }
                    ForEach(Array(windows.enumerated()), id: \.offset) { i, w in
                        UsageBar(label: w.label, pct: w.usedPct, left: r?.showLeft ?? false,
                                 color: p.id == "claude" ? (i == 0 ? claudeOrange : .gray) : .green,
                                 detail: w.resetsAt != nil ? (w.estimated ? "≈ " : "") + resetLine(w.resetsAt) : w.note,
                                 estimated: w.estimated)
                    }
                    ForEach(Array((r?.extras ?? []).enumerated()), id: \.offset) { _, e in
                        HStack { Text(e.0); Spacer(); Text(e.1).foregroundStyle(.secondary) }
                    }
                    if let t = r?.tokens {
                        Divider()
                        HStack {
                            tokenStat("Today", t.today.total)
                            tokenStat("Last 5 h", t.last5h.total)
                            tokenStat("Output", t.today.output)
                            tokenStat("Cache read", t.today.cacheRead)
                        }
                        Text("Tokens counted from local logs: activity, not quota.").font(.caption2).foregroundStyle(.tertiary)
                    }
                    if let m = r?.message, !m.isEmpty, !(p.id == "claude" && windows.isEmpty) {
                        Text(m).font(.caption).foregroundStyle(.orange)
                    }
                }
            }
        }
    }

    private var relayCallout: some View {
        HStack(alignment: .top, spacing: 10) {
            Image(systemName: "gauge.with.dots.needle.67percent").font(.title2).foregroundStyle(claudeOrange)
            VStack(alignment: .leading, spacing: 4) {
                Text("Show Claude's 5-hour and weekly limits").fontWeight(.semibold)
                Text(ClaudeRelay.installed()
                     ? "Turned on. Claude Code sends them only when it runs in a terminal (`claude`): the VS Code extension doesn't run status lines. One terminal reply updates them for your whole account."
                     : "Claude Code shares them with one status line command. TonyX saves only the limits.")
                    .font(.caption).foregroundStyle(.secondary)
                if !relayNote.isEmpty { Text(relayNote).font(.caption).foregroundStyle(.orange) }
            }
            Spacer()
            if !ClaudeRelay.installed() {
                Button("Turn on") {
                    switch ClaudeRelay.install() {
                    case .done: relayNote = ""; ai.refresh(force: true)
                    case .alreadyHasStatusLine(let cmd): relayNote = "You already use a status line (\(cmd)). Set its command to \(ClaudeRelay.command) to use TonyX."
                    case .failed(let e): relayNote = e
                    }
                }
                .buttonStyle(.borderedProminent).tint(claudeOrange)
            }
        }
        .padding(10)
        .background(RoundedRectangle(cornerRadius: 10).fill(claudeOrange.opacity(0.10)))
    }

    private func tokenStat(_ k: String, _ v: Int) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(tokens(v)).font(.system(.headline, design: .rounded)).monospacedDigit()
            Text(k).font(.caption2).foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func tokens(_ n: Int) -> String {
        n >= 1_000_000 ? String(format: "%.1fM", Double(n) / 1e6) : n >= 1000 ? String(format: "%.1fK", Double(n) / 1e3) : "\(n)"
    }

    // MARK: Projects

    private var projectList: some View {
        Card(title: "Projects", trailing: AnyView(Button("Edit…") { NSWorkspace.shared.open(Paths.config) }.buttonStyle(.link))) {
            if projects.entries.isEmpty {
                Text("No projects yet. Add them in config.json (Edit…); the example next to it shows every field.")
                    .font(.callout).foregroundStyle(.secondary)
            }
            ForEach(projects.entries, id: \.spec.id) { e in
                HStack {
                    Circle().fill(e.state == .running ? .green : e.state == .failed ? .red : e.state == .stopped ? .secondary : .orange)
                        .frame(width: 8, height: 8)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(e.spec.name)
                        if !e.lastError.isEmpty { Text(e.lastError).font(.caption).foregroundStyle(.red).lineLimit(1) }
                    }
                    Spacer()
                    if let port = e.spec.ports.first { Text(":\(port)").font(.caption.monospaced()).foregroundStyle(.secondary) }
                    if e.state == .running || e.state == .starting {
                        Button("Stop") { projects.stop(e.spec.id) { _, _ in } }
                    } else {
                        Button("Start") { projects.start(e.spec.id) { _, _ in } }.buttonStyle(.borderedProminent)
                    }
                }
            }
        }
    }

    // MARK: Footer

    private var footer: some View {
        HStack {
            Toggle("Pause commands", isOn: $model.paused).toggleStyle(.switch).controlSize(.small)
            Spacer()
            SettingsLink { Text("Settings…") }
            Button("Quit") { NSApp.terminate(nil) }
        }
        .font(.callout)
    }
}

/// Type what Claude's Usage panel shows; the estimate learns the plan's capacity from it
struct CalibrateSheet: View {
    @ObservedObject var ai: AIUsageCenter
    let done: () -> Void
    @State private var session = ""
    @State private var sessionReset = Date().addingTimeInterval(3 * 3600)
    @State private var weekly = ""
    @State private var weeklyReset = Date().addingTimeInterval(3 * 86400)

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Calibrate Claude usage").font(.title3.bold())
            Text("Open Claude's Usage panel (in the VS Code extension or claude.ai) and copy what it shows. TonyX learns how many tokens your plan allows and keeps the % going from your token use.")
                .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            GroupBox("Session (5hr)") {
                HStack {
                    TextField("82", text: $session).frame(width: 60)
                    Text("%")
                    Spacer()
                    DatePicker("Resets at", selection: $sessionReset, displayedComponents: [.hourAndMinute])
                }.padding(4)
            }
            GroupBox("Weekly (7 day)") {
                HStack {
                    TextField("19", text: $weekly).frame(width: 60)
                    Text("%")
                    Spacer()
                    DatePicker("Resets", selection: $weeklyReset, displayedComponents: [.date, .hourAndMinute])
                }.padding(4)
            }
            HStack {
                Spacer()
                Button("Cancel", action: done)
                Button("Save") {
                    // A time earlier than now means tomorrow's
                    var sr = sessionReset
                    if sr < Date() { sr = sr.addingTimeInterval(86400) }
                    ai.calibrateClaude(session: Double(session.replacingOccurrences(of: "%", with: "")), sessionReset: sr,
                                       weekly: Double(weekly.replacingOccurrences(of: "%", with: "")), weeklyReset: weeklyReset)
                    done()
                }
                .buttonStyle(.borderedProminent)
                .disabled(Double(session) == nil && Double(weekly) == nil)
            }
        }
        .padding(20)
        .frame(width: 460)
    }
}
