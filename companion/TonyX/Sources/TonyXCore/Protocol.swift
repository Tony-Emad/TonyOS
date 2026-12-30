// TonyX wire format, version 1 (docs/tonyx/PROTOCOL.md).
// Mirrors src/core/tonyx_proto.cpp on TonyOS.
import CryptoKit
import Foundation

public enum TonyXUUID {
    public static let service = "7A6F0101-5E1F-4B3A-9A7C-546F6E794F53"
    public static let telemetry = "7A6F0102-5E1F-4B3A-9A7C-546F6E794F53"
    public static let command = "7A6F0103-5E1F-4B3A-9A7C-546F6E794F53"
    public static let response = "7A6F0104-5E1F-4B3A-9A7C-546F6E794F53"
    public static let status = "7A6F0105-5E1F-4B3A-9A7C-546F6E794F53"
    public static let deviceName = "TonyX"
}

public enum MsgType: UInt8 {
    case hello = 0x01, welcome = 0x02, auth = 0x03, ready = 0x04
    case sys = 0x10, procs = 0x11, ai = 0x12, projects = 0x13, dev = 0x14, ctx = 0x15
    case ack = 0x20
    case pairReq = 0x30, pairKey = 0x31, pairDeny = 0x32
    case cmd = 0x40, config = 0x41
    case error = 0x7F
}

public struct Message: Equatable {
    public let type: UInt8
    public let id: UInt16
    public let payload: Data
    public init(type: UInt8, id: UInt16, payload: Data) {
        self.type = type
        self.id = id
        self.payload = payload
    }
}

public enum Frame {
    public static let version: UInt8 = 1
    public static let header = 6
    public static let maxMessage = 8 * 1024
    public static let maxFragments = 64

    /// Splits a message into fragments of at most `maxFragment` bytes (header included).
    /// Empty when it doesn't fit in 64 fragments.
    public static func fragment(type: UInt8, id: UInt16, payload: Data, maxFragment: Int) -> [Data] {
        guard maxFragment > header, payload.count <= maxMessage else { return [] }
        let room = maxFragment - header
        let count = payload.isEmpty ? 1 : (payload.count + room - 1) / room
        guard count <= maxFragments else { return [] }
        let bytes = [UInt8](payload)
        return (0..<count).map { i in
            var f = Data([version, type, UInt8(id & 0xFF), UInt8(id >> 8), UInt8(i), UInt8(count)])
            let start = i * room
            f.append(contentsOf: bytes[start..<min(start + room, bytes.count)])
            return f
        }
    }
}

/// Joins fragments back into messages (one per channel).
public final class Reassembler {
    public enum Result: Equatable { case pending, done(Message), bad, badVersion }

    private struct Partial {
        var count: Int
        var pieces: [Data?]
        var bytes = 0
        var started: UInt64
    }
    private var parts: [UInt32: Partial] = [:]
    public static let timeoutMs: UInt64 = 2000

    public init() {}
    public func reset() { parts.removeAll() }

    public func feed(_ frag: Data, nowMs: UInt64) -> Result {
        parts = parts.filter { nowMs &- $0.value.started <= Self.timeoutMs }
        let b = [UInt8](frag)
        guard b.count >= Frame.header else { return .bad }
        guard b[0] == Frame.version else { return .badVersion }
        let type = b[1], index = Int(b[4]), count = Int(b[5])
        let id = UInt16(b[2]) | UInt16(b[3]) << 8
        guard count >= 1, count <= Frame.maxFragments, index < count else { return .bad }
        let body = Data(b[Frame.header...])
        if count == 1 { return .done(Message(type: type, id: id, payload: body)) }
        let key = UInt32(type) << 16 | UInt32(id)
        if let p = parts[key], p.count != count { parts[key] = nil }
        if parts[key] == nil {
            if parts.count >= 4, let oldest = parts.min(by: { $0.value.started < $1.value.started }) {
                parts[oldest.key] = nil
            }
            parts[key] = Partial(count: count, pieces: Array(repeating: nil, count: count), started: nowMs)
        }
        guard var p = parts[key] else { return .bad }
        if p.pieces[index] != nil { return .pending }
        p.bytes += body.count
        guard p.bytes <= Frame.maxMessage else {
            parts[key] = nil
            return .bad
        }
        p.pieces[index] = body
        if p.pieces.contains(where: { $0 == nil }) {
            parts[key] = p
            return .pending
        }
        parts[key] = nil
        var all = Data()
        for piece in p.pieces { all.append(piece!) }
        return .done(Message(type: type, id: id, payload: all))
    }
}

/// Tab-separated records, one per line; the first field is the tag.
public enum Records {
    public static func clean(_ s: String) -> String {
        String(s.map { $0 == "\t" || $0 == "\n" || $0 == "\r" ? " " : $0 })
    }

    public static func line(_ fields: [String]) -> String {
        fields.map(clean).joined(separator: "\t") + "\n"
    }

    public static func encode(_ lines: [[String]]) -> Data {
        Data(lines.map(line).joined().utf8)
    }

    public static func parse(_ data: Data) -> [[String]] {
        let text = String(decoding: data, as: UTF8.self)
        return text.split(separator: "\n", omittingEmptySubsequences: true).map { l in
            l.split(separator: "\t", omittingEmptySubsequences: false).map(String.init)
        }
    }

    /// A number field, or "-" when unknown
    public static func num<T: BinaryInteger>(_ v: T?) -> String { v.map { String($0) } ?? "-" }
}

/// The binary system frame (SYS, layout 1).
public struct SystemSnapshot: Equatable {
    public var macTime: UInt32 = 0
    public var cpuX10: Int? = nil
    public var cores: [UInt8] = []
    public var memTotalMB: UInt32 = 0
    public var memUsedMB: UInt32 = 0
    public var memAvailMB: UInt32 = 0
    public var pressure: UInt8? = nil      // 0 normal, 1 warning, 2 critical
    // Shown on the Mac only: not part of the SYS frame, so the panel's layout is unchanged
    public var swapUsedMB: UInt32 = 0
    public var swapTotalMB: UInt32 = 0
    public var battery: UInt8? = nil       // %, nil: no battery
    public var charging = false
    public var onAC = false
    public var batteryPresent = false
    public var batteryMinutes: UInt16? = nil
    public var diskTotalGBx10: UInt32 = 0
    public var diskFreeGBx10: UInt32 = 0
    public var netDown: UInt32 = 0
    public var netUp: UInt32 = 0
    public var uptime: UInt32 = 0
    // No supported public macOS API: always sent as unavailable
    public var cpuTempX10: Int16? = nil
    public var gpuTempX10: Int16? = nil
    public var gpuX10: UInt16? = nil

    public init() {}

    public func encode() -> Data {
        var d = Data([1])
        func u8(_ v: UInt8) { d.append(v) }
        func u16(_ v: UInt16) { withUnsafeBytes(of: v.littleEndian) { d.append(contentsOf: $0) } }
        func u32(_ v: UInt32) { withUnsafeBytes(of: v.littleEndian) { d.append(contentsOf: $0) } }
        u32(macTime)
        u16(cpuX10.map { UInt16(clamping: $0) } ?? 0xFFFF)
        let n = min(cores.count, 32)
        u8(UInt8(n))
        cores.prefix(n).forEach(u8)
        u32(memTotalMB)
        u32(memUsedMB)
        u32(memAvailMB)
        u8(pressure ?? 0xFF)
        u8(battery ?? 0xFF)
        u8((charging ? 1 : 0) | (onAC ? 2 : 0) | (batteryPresent ? 4 : 0))
        u16(batteryMinutes ?? 0xFFFF)
        u32(diskTotalGBx10)
        u32(diskFreeGBx10)
        u32(netDown)
        u32(netUp)
        u32(uptime)
        u16(cpuTempX10.map { UInt16(bitPattern: $0) } ?? 0x7FFF)
        u16(gpuTempX10.map { UInt16(bitPattern: $0) } ?? 0x7FFF)
        u16(gpuX10 ?? 0xFFFF)
        return d
    }
}

// MARK: - Crypto

public enum TonyXCrypto {
    public static func hmac(key: Data, _ parts: Data...) -> Data {
        var h = HMAC<SHA256>(key: SymmetricKey(data: key))
        for p in parts { h.update(data: p) }
        return Data(h.finalize())
    }

    /// AUTH: HMAC(key, "PDA1" | device nonce | mac nonce)
    public static func authProof(key: Data, deviceNonce: Data, macNonce: Data) -> Data {
        hmac(key: key, Data("PDA1".utf8), deviceNonce, macNonce)
    }

    /// CMD: first 16 bytes of HMAC(key, "PDC1" | mac nonce | seq LE | body)
    public static func commandMAC(key: Data, macNonce: Data, seq: UInt32, body: Data) -> Data {
        var s = seq.littleEndian
        let seqData = Data(bytes: &s, count: 4)
        return hmac(key: key, Data("PDC1".utf8), macNonce, seqData, body).prefix(16)
    }

    public static func random(_ n: Int) -> Data {
        var g = SystemRandomNumberGenerator()
        return Data((0..<n).map { _ in UInt8.random(in: 0...255, using: &g) })
    }

    public static func hex(_ d: Data) -> String { d.map { String(format: "%02x", $0) }.joined() }

    public static func unhex(_ s: String) -> Data? {
        guard s.count % 2 == 0 else { return nil }
        var out = Data()
        var it = s.makeIterator()
        while let a = it.next(), let b = it.next() {
            guard let v = UInt8(String([a, b]), radix: 16) else { return nil }
            out.append(v)
        }
        return out
    }

    /// Constant-time comparison
    public static func equal(_ a: Data, _ b: Data) -> Bool {
        guard a.count == b.count else { return false }
        return zip(a, b).reduce(UInt8(0)) { $0 | ($1.0 ^ $1.1) } == 0
    }
}

/// Checks TonyOS commands: a valid MAC and a sequence number above the last one
/// (replays fail in this session; a new session has a new nonce).
public final class CommandVerifier {
    public enum Failure: Error, Equatable { case malformed, badMAC, replay }
    public struct Command: Equatable {
        public let seq: UInt32
        public let id: String
        public let action: String
        public let target: String
        public let value: String
    }

    private let key: Data
    private let macNonce: Data
    public private(set) var lastSeq: UInt32 = 0

    public init(key: Data, macNonce: Data) {
        self.key = key
        self.macNonce = macNonce
    }

    public func verify(_ payload: Data) -> Result<Command, Failure> {
        let b = [UInt8](payload)
        guard b.count > 4 + 16 else { return .failure(.malformed) }
        let seq = UInt32(b[0]) | UInt32(b[1]) << 8 | UInt32(b[2]) << 16 | UInt32(b[3]) << 24
        let body = Data(b[4..<(b.count - 16)])
        let mac = Data(b[(b.count - 16)...])
        let want = TonyXCrypto.commandMAC(key: key, macNonce: macNonce, seq: seq, body: body)
        guard TonyXCrypto.equal(mac, want) else { return .failure(.badMAC) }
        guard seq > lastSeq else { return .failure(.replay) }
        guard let r = Records.parse(body).first, r.first == "X", r.count >= 3 else { return .failure(.malformed) }
        lastSeq = seq
        func f(_ i: Int) -> String { i < r.count ? r[i] : "" }
        return .success(Command(seq: seq, id: f(1), action: f(2), target: f(3), value: f(4)))
    }
}
