// How fragments reach TonyOS: Bluetooth LE (the board) or TCP to the
// simulator on 127.0.0.1:47461 (`make sim`, no Bluetooth there).
import AppKit
import CoreBluetooth
import Foundation
import Network
import TonyXCore

enum Channel { case telemetry, response }

protocol LinkTransport: AnyObject {
    var onReady: ((Bool) -> Void)? { get set }      // true: subscribed, protocol can start; false: lost
    var onFragment: ((Data) -> Void)? { get set }   // from the command characteristic
    var onState: ((String) -> Void)? { get set }    // human readable, for the menu
    var maxFragment: Int { get }
    var deviceLabel: String { get }
    func start()
    func stop()
    func forget()                                    // drop the remembered device
    /// Response fragments are never dropped; telemetry is dropped (oldest first) when the link is congested
    func send(_ frags: [Data], on channel: Channel)
}

// MARK: - Bluetooth LE

final class BLETransport: NSObject, LinkTransport, CBCentralManagerDelegate, CBPeripheralDelegate {
    var onReady: ((Bool) -> Void)?
    var onFragment: ((Data) -> Void)?
    var onState: ((String) -> Void)?

    private var central: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var chars: [CBUUID: CBCharacteristic] = [:]
    private var wanted = false
    private var ready = false
    private var telemetryQueue: [Data] = []
    private var responseQueue: [Data] = []
    private var responseInFlight = false
    private var statusRetries = 0
    private let knownKey = "tonyx.peripheral"

    private let service = CBUUID(string: TonyXUUID.service)
    private let telemetry = CBUUID(string: TonyXUUID.telemetry)
    private let command = CBUUID(string: TonyXUUID.command)
    private let response = CBUUID(string: TonyXUUID.response)
    private let status = CBUUID(string: TonyXUUID.status)

    var deviceLabel: String { peripheral?.name ?? TonyXUUID.deviceName }

    var maxFragment: Int {
        guard let p = peripheral else { return 20 }
        return min(p.maximumWriteValueLength(for: .withoutResponse), p.maximumWriteValueLength(for: .withResponse), 512)
    }

    override init() {
        super.init()
        central = CBCentralManager(delegate: self, queue: nil, options: [CBCentralManagerOptionShowPowerAlertKey: true])
        // After sleep the link is usually gone: look again
        NSWorkspace.shared.notificationCenter.addObserver(forName: NSWorkspace.didWakeNotification, object: nil, queue: .main) { [weak self] _ in
            guard let self, self.wanted else { return }
            Log.add("ble", "woke up: reconnecting")
            self.connectOrScan()
        }
    }

    func start() {
        wanted = true
        connectOrScan()
    }

    func stop() {
        wanted = false
        central.stopScan()
        if let p = peripheral { central.cancelPeripheralConnection(p) }
        setReady(false)
        onState?("Off")
    }

    func forget() {
        UserDefaults.standard.removeObject(forKey: knownKey)
        if let p = peripheral { central.cancelPeripheralConnection(p) }
        peripheral = nil
        if wanted { connectOrScan() }
    }

    private func connectOrScan() {
        guard wanted, central.state == .poweredOn else { return }
        if let p = peripheral, p.state == .connected || p.state == .connecting { return }
        // A board we know: connect directly (CoreBluetooth waits until it appears)
        if let s = UserDefaults.standard.string(forKey: knownKey), let id = UUID(uuidString: s),
           let p = central.retrievePeripherals(withIdentifiers: [id]).first {
            peripheral = p
            p.delegate = self
            onState?("Connecting to \(p.name ?? TonyXUUID.deviceName)")
            central.connect(p)
            // Not seen for a while: scan as well (its address may have changed)
            DispatchQueue.main.asyncAfter(deadline: .now() + 15) { [weak self] in
                guard let self, self.wanted, p.state != .connected else { return }
                self.scan()
            }
            return
        }
        scan()
    }

    private func scan() {
        guard !central.isScanning else { return }
        onState?("Looking for \(TonyXUUID.deviceName)")
        // The name is in the scan response, and the advertised UUID may be the remote's: scan for all, match the name
        central.scanForPeripherals(withServices: nil, options: [CBCentralManagerScanOptionAllowDuplicatesKey: false])
    }

    func centralManagerDidUpdateState(_ c: CBCentralManager) {
        switch c.state {
        case .poweredOn: connectOrScan()
        case .unauthorized: onState?("Bluetooth permission denied (System Settings > Privacy > Bluetooth)")
        case .poweredOff: onState?("Bluetooth is off"); setReady(false)
        case .unsupported: onState?("This Mac has no Bluetooth LE")
        default: break
        }
    }

    func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral, advertisementData ad: [String: Any], rssi: NSNumber) {
        let name = (ad[CBAdvertisementDataLocalNameKey] as? String) ?? p.name ?? ""
        let services = (ad[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID]) ?? []
        guard name == TonyXUUID.deviceName || services.contains(service) else { return }
        c.stopScan()
        peripheral = p
        p.delegate = self
        onState?("Connecting to \(name)")
        c.connect(p)
    }

    func centralManager(_ c: CBCentralManager, didConnect p: CBPeripheral) {
        Log.add("ble", "connected to \(p.name ?? "device")")
        UserDefaults.standard.set(p.identifier.uuidString, forKey: knownKey)
        onState?("Connected: reading services")
        chars = [:]
        statusRetries = 0
        p.discoverServices([service])
    }

    func centralManager(_ c: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        Log.add("ble", "connect failed: \(error?.localizedDescription ?? "?")")
        retry()
    }

    func centralManager(_ c: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        Log.add("ble", "disconnected\(error.map { ": " + $0.localizedDescription } ?? "")")
        setReady(false)
        telemetryQueue.removeAll()
        responseQueue.removeAll()
        responseInFlight = false
        retry()
    }

    private func retry() {
        guard wanted else { return }
        onState?("Waiting for \(TonyXUUID.deviceName)")
        // A pending connect never times out: it completes when the board is back
        if let p = peripheral { central.connect(p) } else { scan() }
    }

    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard let s = p.services?.first(where: { $0.uuid == service }) else {
            onState?("This device has no TonyX service (update TonyOS)")
            central.cancelPeripheralConnection(p)
            return
        }
        p.discoverCharacteristics([telemetry, command, response, status], for: s)
    }

    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        for c in s.characteristics ?? [] { chars[c.uuid] = c }
        guard chars[status] != nil, chars[command] != nil else { return }
        // Reading the status needs an encrypted, authenticated link: macOS starts
        // pairing here and asks for the code TonyOS shows
        onState?("Pairing: type the code shown on TonyOS")
        p.readValue(for: chars[status]!)
    }

    func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        if let e = error as? CBATTError, c.uuid == status,
           e.code == .insufficientAuthentication || e.code == .insufficientEncryption {
            statusRetries += 1
            guard statusRetries < 40 else { onState?("Pairing didn't finish"); return central.cancelPeripheralConnection(p) }
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { p.readValue(for: c) }
            return
        }
        if let e = error { return Log.add("ble", "read \(c.uuid): \(e.localizedDescription)") }
        if c.uuid == status {
            if chars[command]?.isNotifying != true {
                p.setNotifyValue(true, for: chars[command]!)
                p.setNotifyValue(true, for: c)
            }
        } else if c.uuid == command, let v = c.value {
            onFragment?(v)
        }
    }

    func peripheral(_ p: CBPeripheral, didUpdateNotificationStateFor c: CBCharacteristic, error: Error?) {
        if let e = error { return Log.add("ble", "subscribe: \(e.localizedDescription)") }
        if c.uuid == command, c.isNotifying {
            onState?("Connected")
            setReady(true)
        }
    }

    private func setReady(_ on: Bool) {
        guard ready != on else { return }
        ready = on
        onReady?(on)
    }

    // MARK: Sending

    func send(_ frags: [Data], on channel: Channel) {
        guard ready else { return }
        switch channel {
        case .response:
            responseQueue += frags
            pumpResponse()
        case .telemetry:
            telemetryQueue += frags
            if telemetryQueue.count > 96 { telemetryQueue.removeFirst(telemetryQueue.count - 96) }  // congested: keep the newest
            pumpTelemetry()
        }
    }

    private func pumpTelemetry() {
        guard let p = peripheral, let c = chars[telemetry] else { return }
        while !telemetryQueue.isEmpty, p.canSendWriteWithoutResponse {
            p.writeValue(telemetryQueue.removeFirst(), for: c, type: .withoutResponse)
        }
    }

    func peripheralIsReady(toSendWriteWithoutResponse p: CBPeripheral) { pumpTelemetry() }

    private func pumpResponse() {
        guard !responseInFlight, !responseQueue.isEmpty, let p = peripheral, let c = chars[response] else { return }
        responseInFlight = true
        p.writeValue(responseQueue.removeFirst(), for: c, type: .withResponse)
    }

    func peripheral(_ p: CBPeripheral, didWriteValueFor c: CBCharacteristic, error: Error?) {
        if let e = error { Log.add("ble", "write: \(e.localizedDescription)") }
        responseInFlight = false
        pumpResponse()
    }
}

// MARK: - Simulator (TCP)

final class SimTransport: LinkTransport {
    var onReady: ((Bool) -> Void)?
    var onFragment: ((Data) -> Void)?
    var onState: ((String) -> Void)?
    let maxFragment = 244
    let deviceLabel = "TonyOS simulator"
    private var conn: NWConnection?
    private var wanted = false
    private var buffer = Data()

    func start() {
        wanted = true
        connect()
    }

    func stop() {
        wanted = false
        conn?.cancel()
        conn = nil
        onState?("Off")
    }

    func forget() {}

    private func connect() {
        guard wanted, conn == nil else { return }
        onState?("Connecting to the simulator (127.0.0.1:47461)")
        let c = NWConnection(host: "127.0.0.1", port: 47461, using: .tcp)
        conn = c
        buffer = Data()
        c.stateUpdateHandler = { [weak self, weak c] st in
            guard let self, let c, self.conn === c else { return }
            switch st {
            case .ready:
                self.onState?("Connected to the simulator")
                self.receive(c)
                self.onReady?(true)
            case .failed, .cancelled, .waiting:
                c.cancel()
                self.conn = nil
                self.onReady?(false)
                self.onState?("Simulator not running (make sim, TonyX on)")
                DispatchQueue.main.asyncAfter(deadline: .now() + 2) { [weak self] in self?.connect() }
            default: break
            }
        }
        c.start(queue: .main)
    }

    private func receive(_ c: NWConnection) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 65536) { [weak self, weak c] data, _, done, err in
            guard let self, let c, self.conn === c else { return }
            if let d = data { self.buffer.append(d); self.parse() }
            if done || err != nil { c.cancel(); return }
            self.receive(c)
        }
    }

    private func parse() {
        while buffer.count >= 2 {
            let b = [UInt8](buffer.prefix(2))
            let len = Int(b[0]) | Int(b[1]) << 8
            guard buffer.count >= 2 + len, len >= 1 else { return }
            let pkt = buffer.subdata(in: buffer.startIndex + 2 ..< buffer.startIndex + 2 + len)
            buffer.removeFirst(2 + len)
            if pkt.first == 2 { onFragment?(Data(pkt.dropFirst())) }   // command; 3 = status (unused here)
        }
    }

    func send(_ frags: [Data], on channel: Channel) {
        guard let c = conn else { return }
        var out = Data()
        for f in frags {
            let len = UInt16(f.count + 1)
            out.append(contentsOf: [UInt8(len & 0xFF), UInt8(len >> 8), channel == .telemetry ? 0 : 1])
            out.append(f)
        }
        c.send(content: out, completion: .contentProcessed { _ in })
    }
}
