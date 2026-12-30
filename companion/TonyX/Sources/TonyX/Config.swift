// The local registry: projects, repositories, test suites, builds, workflows,
// quick apps and permissions. Edited on the Mac only (config.json in
// ~/Library/Application Support/TonyX); TonyOS only sends IDs.
import Foundation

// Synthesized Decodable ignores default values: missing keys would fail the
// whole file. `d.or(key, default)` keeps every optional key optional.
extension KeyedDecodingContainer {
    func or<T: Decodable>(_ key: Key, _ def: T) throws -> T { try decodeIfPresent(T.self, forKey: key) ?? def }
}

struct Command: Codable, Hashable {
    var exec: String          // absolute path of the executable
    var args: [String] = []   // passed as-is: no shell

    enum CodingKeys: String, CodingKey { case exec, args }
    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: CodingKeys.self)
        exec = try c.decode(String.self, forKey: .exec)
        args = try c.or(.args, [])
    }
}

struct ProjectSpec: Codable, Identifiable, Hashable {
    var id: String
    var name: String
    var kind: String = "custom"     // node, vite, next, python, fastapi, flask, expo, custom
    var cwd: String
    var start: Command
    var stop: Command? = nil        // optional graceful stop; the process group is signalled after it
    var ports: [Int] = []
    var env: [String: String] = [:]
    var envProfile: String? = nil
    var healthURL: String? = nil
    var startupTimeout: Int = 60    // seconds
    var restart: String = "never"   // never | on-failure
    var maxRestarts: Int = 3

    enum CodingKeys: String, CodingKey {
        case id, name, kind, cwd, start, stop, ports, env, envProfile, healthURL, startupTimeout, restart, maxRestarts
    }
    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: CodingKeys.self)
        id = try c.decode(String.self, forKey: .id)
        name = try c.or(.name, id)
        kind = try c.or(.kind, "custom")
        cwd = try c.decode(String.self, forKey: .cwd)
        start = try c.decode(Command.self, forKey: .start)
        stop = try c.decodeIfPresent(Command.self, forKey: .stop)
        ports = try c.or(.ports, [])
        env = try c.or(.env, [:])
        envProfile = try c.decodeIfPresent(String.self, forKey: .envProfile)
        healthURL = try c.decodeIfPresent(String.self, forKey: .healthURL)
        startupTimeout = try c.or(.startupTimeout, 60)
        restart = try c.or(.restart, "never")
        maxRestarts = try c.or(.maxRestarts, 3)
    }
}

struct RepoSpec: Codable, Identifiable, Hashable {
    var id: String
    var name: String
    var path: String
    var openWith: String? = nil     // bundle id (com.microsoft.VSCode); nil = Finder
}

struct JobSpec: Codable, Identifiable, Hashable {
    var id: String
    var name: String
    var cwd: String
    var exec: String
    var args: [String] = []
    var env: [String: String] = [:]
    var timeout: Int = 1800         // seconds
    var confirm: Bool = false       // TonyOS asks before running it

    enum CodingKeys: String, CodingKey { case id, name, cwd, exec, args, env, timeout, confirm }
    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: CodingKeys.self)
        id = try c.decode(String.self, forKey: .id)
        name = try c.or(.name, id)
        cwd = try c.decode(String.self, forKey: .cwd)
        exec = try c.decode(String.self, forKey: .exec)
        args = try c.or(.args, [])
        env = try c.or(.env, [:])
        timeout = try c.or(.timeout, 1800)
        confirm = try c.or(.confirm, false)
    }
}

struct QuickAppSpec: Codable, Identifiable, Hashable {
    var id: String
    var name: String
    var bundleId: String
}

struct Permissions: Codable, Hashable {
    var projects = true
    var tests = true
    var builds = true
    var workflows = true
    var apps = true
    var media = true
    var system = true   // lock, screenshot, browser shortcuts

    init() {}
    enum CodingKeys: String, CodingKey { case projects, tests, builds, workflows, apps, media, system }
    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: CodingKeys.self)
        projects = try c.or(.projects, true)
        tests = try c.or(.tests, true)
        builds = try c.or(.builds, true)
        workflows = try c.or(.workflows, true)
        apps = try c.or(.apps, true)
        media = try c.or(.media, true)
        system = try c.or(.system, true)
    }
}

struct AppConfig: Codable {
    var permissions = Permissions()
    var envProfiles: [String: [String: String]] = [:]
    var projects: [ProjectSpec] = []
    var repos: [RepoSpec] = []
    var testSuites: [JobSpec] = []
    var builds: [JobSpec] = []
    var workflows: [JobSpec] = []
    var quickApps: [QuickAppSpec] = []
    var profiles: [String: String] = [:]  // bundle id -> dev / browser / terminal / media (adds to the built-in list)
    var screenshotFolder: String? = nil

    enum CodingKeys: String, CodingKey {
        case permissions, envProfiles, projects, repos, testSuites, builds, workflows, quickApps, profiles, screenshotFolder
    }

    init() {}

    // Every key is optional in the file
    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: CodingKeys.self)
        permissions = try c.decodeIfPresent(Permissions.self, forKey: .permissions) ?? Permissions()
        envProfiles = try c.decodeIfPresent([String: [String: String]].self, forKey: .envProfiles) ?? [:]
        projects = try c.decodeIfPresent([ProjectSpec].self, forKey: .projects) ?? []
        repos = try c.decodeIfPresent([RepoSpec].self, forKey: .repos) ?? []
        testSuites = try c.decodeIfPresent([JobSpec].self, forKey: .testSuites) ?? []
        builds = try c.decodeIfPresent([JobSpec].self, forKey: .builds) ?? []
        workflows = try c.decodeIfPresent([JobSpec].self, forKey: .workflows) ?? []
        quickApps = try c.decodeIfPresent([QuickAppSpec].self, forKey: .quickApps) ?? []
        profiles = try c.decodeIfPresent([String: String].self, forKey: .profiles) ?? [:]
        screenshotFolder = try c.decodeIfPresent(String.self, forKey: .screenshotFolder)
    }
}

final class ConfigStore: ObservableObject {
    @Published private(set) var config = AppConfig()
    @Published private(set) var problems: [String] = []
    private var watcher: DispatchSourceFileSystemObject?
    var onChange: (() -> Void)?

    init() {
        writeExample()
        if !FileManager.default.fileExists(atPath: Paths.config.path) {
            try? Data(Self.emptyConfig.utf8).write(to: Paths.config)
        }
        reload()
    }

    func reload() {
        var problems: [String] = []
        var cfg = AppConfig()
        do {
            let data = try Data(contentsOf: Paths.config)
            cfg = try JSONDecoder().decode(AppConfig.self, from: data)
        } catch {
            problems.append("config.json can't be read: \(error.localizedDescription). Nothing from it is used.")
        }
        cfg = validate(cfg, &problems)
        config = cfg
        self.problems = problems
        Log.add("config", "loaded: \(cfg.projects.count) projects, \(cfg.repos.count) repos, \(cfg.testSuites.count) suites, "
                + "\(cfg.builds.count) builds, \(cfg.workflows.count) workflows, \(problems.count) problems")
        onChange?()
    }

    func setPermissions(_ p: Permissions) {
        guard var json = (try? JSONSerialization.jsonObject(with: Data(contentsOf: Paths.config))) as? [String: Any],
              let pdata = try? JSONEncoder().encode(p),
              let pobj = try? JSONSerialization.jsonObject(with: pdata) else { return }
        json["permissions"] = pobj
        if let out = try? JSONSerialization.data(withJSONObject: json, options: [.prettyPrinted, .sortedKeys]) {
            try? out.write(to: Paths.config, options: .atomic)
            reload()
        }
    }

    // ---- Validation: entries that could run the wrong thing are dropped ----

    private func validate(_ c: AppConfig, _ problems: inout [String]) -> AppConfig {
        var out = c
        var ids = Set<String>()
        func idOK(_ id: String, _ what: String) -> Bool {
            let valid = !id.isEmpty && id.count <= 40 && id.allSatisfy { $0.isLetter || $0.isNumber || $0 == "-" || $0 == "_" }
                && id.allSatisfy(\.isASCII)
            if !valid { problems.append("\(what) id \"\(id)\": use letters, digits, - and _ only (max 40)."); return false }
            if !ids.insert(what + ":" + id).inserted { problems.append("\(what) id \"\(id)\" is used twice."); return false }
            return true
        }
        func dirOK(_ path: String, _ who: String) -> Bool {
            var isDir: ObjCBool = false
            guard path.hasPrefix("/"), FileManager.default.fileExists(atPath: path, isDirectory: &isDir), isDir.boolValue else {
                problems.append("\(who): folder \(path) doesn't exist (absolute paths only).")
                return false
            }
            return true
        }
        func execOK(_ path: String, _ who: String) -> Bool {
            guard path.hasPrefix("/"), FileManager.default.isExecutableFile(atPath: path) else {
                problems.append("\(who): \(path) isn't an executable file (absolute path needed, no shell).")
                return false
            }
            return true
        }
        out.projects = c.projects.filter { p in
            let who = "Project \(p.name)"
            var ok = idOK(p.id, "project") && dirOK(p.cwd, who) && execOK(p.start.exec, who)
            if let s = p.stop { ok = ok && execOK(s.exec, who + " stop") }
            if let h = p.healthURL, URL(string: h)?.scheme?.hasPrefix("http") != true {
                problems.append("\(who): healthURL must be http(s)."); ok = false
            }
            if p.ports.contains(where: { $0 < 1 || $0 > 65535 }) { problems.append("\(who): bad port."); ok = false }
            if let e = p.envProfile, c.envProfiles[e] == nil { problems.append("\(who): env profile \(e) not defined."); ok = false }
            return ok
        }
        out.repos = c.repos.filter { idOK($0.id, "repo") && dirOK($0.path, "Repo \($0.name)") }
        func jobs(_ j: JobSpec, _ kind: String) -> Bool {
            idOK(j.id, kind) && dirOK(j.cwd, "\(kind) \(j.name)") && execOK(j.exec, "\(kind) \(j.name)")
        }
        out.testSuites = c.testSuites.filter { jobs($0, "test suite") }
        out.builds = c.builds.filter { jobs($0, "build") }
        out.workflows = c.workflows.filter { jobs($0, "workflow") }
        out.quickApps = c.quickApps.filter { idOK($0.id, "app") && !$0.bundleId.isEmpty }
        return out
    }

    func watch() {
        let fd = open(Paths.config.path, O_EVTONLY)
        guard fd >= 0 else { return }
        let src = DispatchSource.makeFileSystemObjectSource(fileDescriptor: fd, eventMask: [.write, .rename, .delete], queue: .main)
        src.setEventHandler { [weak self] in
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) {
                self?.reload()
                self?.watcher?.cancel()
                self?.watch()  // editors replace the file: watch the new one
            }
        }
        src.setCancelHandler { close(fd) }
        watcher?.cancel()
        watcher = src
        src.resume()
    }

    private func writeExample() {
        try? Data(Self.example.utf8).write(to: Paths.exampleConfig, options: .atomic)
    }

    static let emptyConfig = """
    {
      "permissions": { "projects": true, "tests": true, "builds": true, "workflows": true, "apps": true, "media": true, "system": true },
      "envProfiles": {},
      "projects": [],
      "repos": [],
      "testSuites": [],
      "builds": [],
      "workflows": [],
      "quickApps": [],
      "profiles": {}
    }
    """

    static let example = """
    {
      "permissions": { "projects": true, "tests": true, "builds": true, "workflows": true, "apps": true, "media": true, "system": true },
      "envProfiles": { "dev": { "NODE_ENV": "development" } },
      "projects": [
        {
          "id": "api", "name": "Node API", "kind": "node",
          "cwd": "/Users/you/Code/my-api",
          "start": { "exec": "/opt/homebrew/bin/npm", "args": ["run", "start:dev"] },
          "ports": [3000], "envProfile": "dev", "env": { "PORT": "3000" },
          "healthURL": "http://127.0.0.1:3000/health",
          "startupTimeout": 90, "restart": "on-failure", "maxRestarts": 3
        },
        {
          "id": "dashboard", "name": "Dashboard", "kind": "vite",
          "cwd": "/Users/you/Code/my-dashboard",
          "start": { "exec": "/opt/homebrew/bin/npm", "args": ["run", "dev", "--", "--port", "5173", "--strictPort"] },
          "ports": [5173], "healthURL": "http://127.0.0.1:5173/"
        },
        {
          "id": "api-py", "name": "FastAPI service", "kind": "fastapi",
          "cwd": "/Users/you/Code/api",
          "start": { "exec": "/Users/you/Code/api/.venv/bin/uvicorn", "args": ["app.main:app", "--port", "8000"] },
          "ports": [8000], "healthURL": "http://127.0.0.1:8000/health"
        }
      ],
      "repos": [
        { "id": "tonyos", "name": "TonyOS", "path": "/Users/you/Code/TonyOS", "openWith": "com.microsoft.VSCode" }
      ],
      "testSuites": [
        { "id": "e2e", "name": "Dashboard e2e", "cwd": "/Users/you/Code/my-dashboard",
          "exec": "/opt/homebrew/bin/npx", "args": ["playwright", "test", "--reporter=json"], "timeout": 1200 }
      ],
      "builds": [
        { "id": "fw", "name": "TonyOS firmware", "cwd": "/Users/you/Code/TonyOS", "exec": "/opt/homebrew/bin/pio", "args": ["run"] }
      ],
      "workflows": [
        { "id": "migrate", "name": "DB migrate", "cwd": "/Users/you/Code/my-api",
          "exec": "/opt/homebrew/bin/npm", "args": ["run", "migrate:dev"], "confirm": true }
      ],
      "quickApps": [
        { "id": "vscode", "name": "VS Code", "bundleId": "com.microsoft.VSCode" },
        { "id": "terminal", "name": "Terminal", "bundleId": "com.apple.Terminal" }
      ],
      "profiles": { "com.example.MyEditor": "dev" },
      "screenshotFolder": "/Users/you/Desktop"
    }
    """
}
