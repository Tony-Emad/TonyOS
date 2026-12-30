import TonyXCore
import XCTest

final class ProtocolTests: XCTestCase {
    func testFragmentRoundTripOutOfOrder() {
        let payload = Data((0..<1000).map { UInt8($0 % 251) })
        let frags = Frame.fragment(type: 0x12, id: 7, payload: payload, maxFragment: 64)
        XCTAssertEqual(frags.count, Int(ceil(1000.0 / 58.0)))
        let r = Reassembler()
        var result: Reassembler.Result = .pending
        for f in frags.reversed() { result = r.feed(f, nowMs: 100) }
        XCTAssertEqual(result, .done(Message(type: 0x12, id: 7, payload: payload)))
    }

    func testDuplicateFragmentAndTimeout() {
        let frags = Frame.fragment(type: 1, id: 1, payload: Data(repeating: 9, count: 30), maxFragment: 20)
        let r = Reassembler()
        XCTAssertEqual(r.feed(frags[0], nowMs: 0), .pending)
        XCTAssertEqual(r.feed(frags[0], nowMs: 0), .pending)  // duplicate ignored
        // The rest arrives too late: the partial message was dropped
        for f in frags.dropFirst() { XCTAssertNotEqual(r.feed(f, nowMs: 5000), .done(Message(type: 1, id: 1, payload: Data(repeating: 9, count: 30)))) }
    }

    func testBadVersionAndTooBig() {
        var f = Frame.fragment(type: 1, id: 1, payload: Data([1]), maxFragment: 20)[0]
        f[0] = 2
        XCTAssertEqual(Reassembler().feed(f, nowMs: 0), .badVersion)
        XCTAssertTrue(Frame.fragment(type: 1, id: 1, payload: Data(count: 9000), maxFragment: 200).isEmpty)
    }

    func testRecordsCleanTabsAndNewlines() {
        let d = Records.encode([["P", "a\tb", "line\nbreak", "-"]])
        XCTAssertEqual(Records.parse(d), [["P", "a b", "line break", "-"]])
    }

    func testSystemFrameLayout() {
        var s = SystemSnapshot()
        s.cpuX10 = 423
        s.cores = [10, 90]
        s.battery = nil
        let d = [UInt8](s.encode())
        XCTAssertEqual(d[0], 1)
        XCTAssertEqual(UInt16(d[5]) | UInt16(d[6]) << 8, 423)
        XCTAssertEqual(d[7], 2)
        XCTAssertEqual(d.count, 1 + 4 + 2 + 1 + 2 + 12 + 1 + 1 + 1 + 2 + 4 * 5 + 6)
    }

    // RFC 4231 test case 2: the TonyOS side implements its own SHA-256 / HMAC
    func testHMACKnownVector() {
        let mac = TonyXCrypto.hmac(key: Data("Jefe".utf8), Data("what do ya want for nothing?".utf8))
        XCTAssertEqual(TonyXCrypto.hex(mac), "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843")
    }

    func testCommandVerifierRejectsTamperAndReplay() {
        let key = TonyXCrypto.random(32), nonce = TonyXCrypto.random(16)
        func cmd(_ seq: UInt32, _ body: String) -> Data {
            var s = seq.littleEndian
            let b = Data(body.utf8)
            return Data(bytes: &s, count: 4) + b + TonyXCrypto.commandMAC(key: key, macNonce: nonce, seq: seq, body: b)
        }
        let v = CommandVerifier(key: key, macNonce: nonce)
        guard case .success(let c) = v.verify(cmd(1, "X\t5\tproj.start\tapi\t\n")) else { return XCTFail("valid command refused") }
        XCTAssertEqual(c.action, "proj.start")
        XCTAssertEqual(c.target, "api")
        XCTAssertEqual(v.verify(cmd(1, "X\t5\tproj.start\tapi\t\n")), .failure(.replay))
        var tampered = cmd(2, "X\t6\tproj.stop\tapi\t\n")
        tampered[6] ^= 1
        XCTAssertEqual(v.verify(tampered), .failure(.badMAC))
        // Another session (other nonce) can't reuse it
        let other = CommandVerifier(key: key, macNonce: TonyXCrypto.random(16))
        XCTAssertEqual(other.verify(cmd(3, "X\t7\tmac.lock\t\t\n")), .failure(.badMAC))
    }
}
