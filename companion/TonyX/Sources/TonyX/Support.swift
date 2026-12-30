// Logging with redaction, Keychain storage, app paths.
import Foundation
import Security
import os

enum Paths {
    static let support: URL = {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        let dir = base.appendingPathComponent("TonyX", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }()
    static var config: URL { support.appendingPathComponent("config.json") }
    static var exampleConfig: URL { support.appendingPathComponent("config.example.json") }
    static var claudeRelay: URL { support.appendingPathComponent("claude-rate-limits.json") }
    static var processState: URL { support.appendingPathComponent("processes.json") }
    static var home: URL { FileManager.default.homeDirectoryForCurrentUser }
}

/// Removes secrets from text before it is logged, shown or sent to TonyOS.
enum Redact {
    private static let patterns: [NSRegularExpression] = [
        #"(?i)\b(bearer)\s+[A-Za-z0-9._\-+/=]{8,}"#,
        #"(?i)\b(token|secret|password|passwd|api[_-]?key|authorization|cookie)\b(\s*[=:]\s*|"\s*:\s*")[^\s",;]+"#,
        #"\bsk-[A-Za-z0-9_\-]{12,}"#,
        #"\b(lls|lld|ghp|gho|github_pat|xox[abp])[-_][A-Za-z0-9_\-]{10,}"#,
        #"\beyJ[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{10,}\.[A-Za-z0-9_\-]{5,}"#,  // JWT
    ].compactMap { try? NSRegularExpression(pattern: $0) }

    static func text(_ s: String) -> String {
        var out = s
        for re in patterns {
            let range = NSRange(out.startIndex..., in: out)
            out = re.stringByReplacingMatches(in: out, range: range, withTemplate: "$1 [redacted]")
        }
        return out
    }
}

final class Log: ObservableObject {
    static let shared = Log()
    struct Line: Identifiable {
        let id = UUID()
        let time: Date
        let tag: String
        let text: String
    }
    @Published private(set) var lines: [Line] = []
    private let os = Logger(subsystem: "com.tonyos.tonyx", category: "app")
    private static let fileQueue = DispatchQueue(label: "tonyx.log")

    /// companion.log next to config.json (redacted; rotated at 1 MB) for diagnostics
    private static func toFile(_ text: String) {
        fileQueue.async {
            let url = Paths.support.appendingPathComponent("companion.log")
            if let size = try? FileManager.default.attributesOfItem(atPath: url.path)[.size] as? Int, size > 1_000_000 {
                try? FileManager.default.removeItem(at: url.appendingPathExtension("old"))
                try? FileManager.default.moveItem(at: url, to: url.appendingPathExtension("old"))
            }
            if let h = try? FileHandle(forWritingTo: url) {
                h.seekToEndOfFile()
                h.write(Data(text.utf8))
                try? h.close()
            } else {
                try? Data(text.utf8).write(to: url)
            }
        }
    }

    static func add(_ tag: String, _ text: String) { shared.add(tag, text) }

    func add(_ tag: String, _ text: String) {
        let clean = Redact.text(text)
        os.info("\(tag, privacy: .public): \(clean, privacy: .public)")
        let line = Line(time: Date(), tag: tag, text: clean)
        Self.toFile("\(ISO8601DateFormatter().string(from: line.time)) \(tag): \(clean)\n")
        DispatchQueue.main.async {
            self.lines.append(line)
            if self.lines.count > 400 { self.lines.removeFirst(self.lines.count - 400) }
        }
    }
}

/// The TonyOS pairing key lives in the login Keychain, never in files.
enum Keychain {
    private static let service = "com.tonyos.tonyx"
    private static let account = "tonyos-device-key"

    struct DeviceKey: Codable {
        let key: String   // hex, 32 bytes
        let keyId: String // hex, 8 bytes
        let device: String
    }

    // The key in use. Kept here too, so a Keychain that can't be written (an item an
    // older build owns, ACL tied to its signature) never makes us send a stale key.
    private static var current: DeviceKey?
    private static var loaded = false

    static func load() -> DeviceKey? {
        if loaded { return current }
        loaded = true
        let q: [String: Any] = [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: service,
                                kSecAttrAccount as String: account, kSecReturnData as String: true,
                                kSecMatchLimit as String: kSecMatchLimitOne,
                                kSecUseAuthenticationUI as String: kSecUseAuthenticationUISkip]  // never a password prompt
        var out: AnyObject?
        if SecItemCopyMatching(q as CFDictionary, &out) == errSecSuccess, let d = out as? Data {
            current = try? JSONDecoder().decode(DeviceKey.self, from: d)
        }
        return current
    }

    @discardableResult
    static func save(_ k: DeviceKey) -> Bool {
        current = k
        loaded = true
        guard let data = try? JSONEncoder().encode(k) else { return false }
        let match: [String: Any] = [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: service,
                                    kSecAttrAccount as String: account,
                                    kSecUseAuthenticationUI as String: kSecUseAuthenticationUISkip]
        var rc = SecItemUpdate(match as CFDictionary, [kSecValueData as String: data] as CFDictionary)
        if rc == errSecItemNotFound {
            let add: [String: Any] = [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: service,
                                      kSecAttrAccount as String: account, kSecValueData as String: data,
                                      kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
                                      kSecAttrLabel as String: "TonyX – TonyOS key"]
            rc = SecItemAdd(add as CFDictionary, nil)
        }
        if rc != errSecSuccess {
            Log.add("security", "couldn't save the key in the Keychain (\(rc)); using it for this run, TonyOS re-pairs it next time")
        }
        return rc == errSecSuccess
    }

    static func delete() {
        current = nil
        loaded = true
        let q: [String: Any] = [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: service,
                                kSecAttrAccount as String: account]
        SecItemDelete(q as CFDictionary)
    }
}

extension Date {
    var unix: UInt32 { UInt32(clamping: Int(timeIntervalSince1970)) }
}

func monotonicMs() -> UInt64 { DispatchTime.now().uptimeNanoseconds / 1_000_000 }
