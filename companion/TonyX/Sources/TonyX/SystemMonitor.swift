// Real-time Mac telemetry from supported APIs:
// CPU: host_processor_info (per-core ticks) - memory: host_statistics64 +
// kern.memorystatus_vm_pressure_level - battery: IOKit power sources - disk:
// volume resource values - network: getifaddrs byte counters - processes:
// libproc - uptime: kern.boottime. Temperatures and GPU load have no supported
// public API, so they are always reported as unavailable.
import AppKit
import Darwin
import Foundation
import IOKit.ps
import TonyXCore

final class SystemMonitor {
    private var lastTicks: [[UInt32]] = []   // per core: user, system, idle, nice
    private var lastNet: (rx: UInt64, tx: UInt64, at: UInt64)?
    private var netRx32: [String: UInt32] = [:], netTx32: [String: UInt32] = [:]
    private var netRxTotal: UInt64 = 0, netTxTotal: UInt64 = 0

    func sample() -> SystemSnapshot {
        var s = SystemSnapshot()
        s.macTime = Date().unix
        let (total, cores) = cpu()
        s.cpuX10 = total.map { Int(($0 * 10).rounded()) }
        s.cores = cores.map { UInt8(clamping: Int($0.rounded())) }
        memory(&s)
        battery(&s)
        disk(&s)
        network(&s)
        s.uptime = uptime()
        return s
    }

    // MARK: CPU

    private func cpu() -> (Double?, [Double]) {
        var count: natural_t = 0
        var info: processor_info_array_t?
        var infoCount: mach_msg_type_number_t = 0
        guard host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &count, &info, &infoCount) == KERN_SUCCESS,
              let info else { return (nil, []) }
        defer {
            vm_deallocate(mach_task_self_, vm_address_t(bitPattern: info), vm_size_t(Int(infoCount) * MemoryLayout<integer_t>.stride))
        }
        var now: [[UInt32]] = []
        for i in 0..<Int(count) {
            let base = Int(CPU_STATE_MAX) * i
            now.append([UInt32(bitPattern: info[base + Int(CPU_STATE_USER)]),
                        UInt32(bitPattern: info[base + Int(CPU_STATE_SYSTEM)]),
                        UInt32(bitPattern: info[base + Int(CPU_STATE_IDLE)]),
                        UInt32(bitPattern: info[base + Int(CPU_STATE_NICE)])])
        }
        defer { lastTicks = now }
        guard lastTicks.count == now.count else { return (nil, []) }  // first sample: no delta yet
        var per: [Double] = []
        var busyAll: UInt64 = 0, allAll: UInt64 = 0
        for (a, b) in zip(lastTicks, now) {
            let d = zip(a, b).map { UInt64($1 &- $0) }  // counters wrap
            let busy = d[0] + d[1] + d[3], all = busy + d[2]
            busyAll += busy
            allAll += all
            per.append(all == 0 ? 0 : 100.0 * Double(busy) / Double(all))
        }
        return (allAll == 0 ? 0 : 100.0 * Double(busyAll) / Double(allAll), per)
    }

    // MARK: Memory

    private func memory(_ s: inout SystemSnapshot) {
        let total = ProcessInfo.processInfo.physicalMemory
        s.memTotalMB = UInt32(total / 1_048_576)
        var stats = vm_statistics64()
        var size = mach_msg_type_number_t(MemoryLayout<vm_statistics64>.stride / MemoryLayout<integer_t>.stride)
        let kr = withUnsafeMutablePointer(to: &stats) {
            $0.withMemoryRebound(to: integer_t.self, capacity: Int(size)) { host_statistics64(mach_host_self(), HOST_VM_INFO64, $0, &size) }
        }
        if kr == KERN_SUCCESS {
            let page = UInt64(vm_kernel_page_size)
            // Activity Monitor's "Memory Used": app memory + wired + compressed
            let app = UInt64(stats.internal_page_count) &- UInt64(stats.purgeable_count)
            let used = (app + UInt64(stats.wire_count) + UInt64(stats.compressor_page_count)) * page
            s.memUsedMB = UInt32(min(used, total) / 1_048_576)
            s.memAvailMB = UInt32((total - min(used, total)) / 1_048_576)
        }
        // Swap: macOS grows it in 1 GB steps as needed
        var swap = xsw_usage()
        var swapLen = MemoryLayout<xsw_usage>.size
        if sysctlbyname("vm.swapusage", &swap, &swapLen, nil, 0) == 0 {
            s.swapUsedMB = UInt32(swap.xsu_used / 1_048_576)
            s.swapTotalMB = UInt32(swap.xsu_total / 1_048_576)
        }
        var level: Int32 = 0
        var len = MemoryLayout<Int32>.size
        if sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &len, nil, 0) == 0 {
            s.pressure = level == 4 ? 2 : level == 2 ? 1 : level == 1 ? 0 : nil
        }
    }

    // MARK: Battery

    private func battery(_ s: inout SystemSnapshot) {
        guard let blob = IOPSCopyPowerSourcesInfo()?.takeRetainedValue(),
              let list = IOPSCopyPowerSourcesList(blob)?.takeRetainedValue() as? [CFTypeRef] else { return }
        for ps in list {
            guard let d = IOPSGetPowerSourceDescription(blob, ps)?.takeUnretainedValue() as? [String: Any],
                  (d[kIOPSTypeKey] as? String) == kIOPSInternalBatteryType else { continue }
            let cur = d[kIOPSCurrentCapacityKey] as? Int ?? 0
            let max = d[kIOPSMaxCapacityKey] as? Int ?? 100
            s.batteryPresent = d[kIOPSIsPresentKey] as? Bool ?? true
            s.battery = UInt8(clamping: max > 0 ? cur * 100 / max : cur)
            s.charging = d[kIOPSIsChargingKey] as? Bool ?? false
            s.onAC = (d[kIOPSPowerSourceStateKey] as? String) == kIOPSACPowerValue
            let mins = s.charging ? d[kIOPSTimeToFullChargeKey] as? Int : d[kIOPSTimeToEmptyKey] as? Int
            if let m = mins, m > 0 { s.batteryMinutes = UInt16(clamping: m) }  // -1 = still calculating
            return
        }
    }

    // MARK: Disk

    private func disk(_ s: inout SystemSnapshot) {
        let keys: Set<URLResourceKey> = [.volumeTotalCapacityKey, .volumeAvailableCapacityForImportantUsageKey]
        guard let v = try? URL(fileURLWithPath: "/").resourceValues(forKeys: keys) else { return }
        if let t = v.volumeTotalCapacity { s.diskTotalGBx10 = UInt32(Double(t) / 1e8) }
        if let f = v.volumeAvailableCapacityForImportantUsage { s.diskFreeGBx10 = UInt32(Double(f) / 1e8) }
    }

    // MARK: Network (bytes per second since the last sample)

    private func network(_ s: inout SystemSnapshot) {
        var ifap: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&ifap) == 0, let first = ifap else { return }
        defer { freeifaddrs(ifap) }
        var p: UnsafeMutablePointer<ifaddrs>? = first
        while let a = p {
            defer { p = a.pointee.ifa_next }
            guard let addr = a.pointee.ifa_addr, addr.pointee.sa_family == UInt8(AF_LINK),
                  let data = a.pointee.ifa_data else { continue }
            let name = String(cString: a.pointee.ifa_name)
            if name.hasPrefix("lo") { continue }
            let d = data.assumingMemoryBound(to: if_data.self).pointee
            // 32-bit counters: add the wrapped difference
            if let prev = netRx32[name] { netRxTotal += UInt64(d.ifi_ibytes &- prev) }
            if let prev = netTx32[name] { netTxTotal += UInt64(d.ifi_obytes &- prev) }
            netRx32[name] = d.ifi_ibytes
            netTx32[name] = d.ifi_obytes
        }
        let now = monotonicMs()
        if let l = lastNet, now > l.at {
            let dt = Double(now - l.at) / 1000
            s.netDown = UInt32(clamping: Int(Double(netRxTotal - l.rx) / dt))
            s.netUp = UInt32(clamping: Int(Double(netTxTotal - l.tx) / dt))
        }
        lastNet = (netRxTotal, netTxTotal, now)
    }

    private func uptime() -> UInt32 {
        var tv = timeval()
        var len = MemoryLayout<timeval>.size
        var mib: [Int32] = [CTL_KERN, KERN_BOOTTIME]
        guard sysctl(&mib, 2, &tv, &len, nil, 0) == 0 else { return 0 }
        return UInt32(clamping: Int(Date().timeIntervalSince1970) - tv.tv_sec)
    }
}

/// Top processes by CPU and memory. Only processes macOS lets this user
/// inspect (its own, without admin rights).
final class ProcessSampler {
    struct Proc {
        let pid: Int32
        let name: String
        let cpu: Double
        let memMB: Int
    }
    private var lastCPU: [Int32: UInt64] = [:]  // ns
    private var lastAt: UInt64 = 0
    private let timebase: (numer: UInt32, denom: UInt32) = {
        var t = mach_timebase_info_data_t()
        mach_timebase_info(&t)
        return (t.numer, t.denom)
    }()

    func sample(limit: Int = 5) -> (cpu: [Proc], mem: [Proc]) {
        let n = proc_listallpids(nil, 0)
        guard n > 0 else { return ([], []) }
        var pids = [pid_t](repeating: 0, count: Int(n) + 32)
        let got = proc_listallpids(&pids, Int32(pids.count * MemoryLayout<pid_t>.size))
        let now = monotonicMs()
        let dtNs = Double(now &- lastAt) * 1e6
        var procs: [Proc] = []
        var seen: [Int32: UInt64] = [:]
        for pid in pids.prefix(Int(max(got, 0))) where pid > 0 {
            var info = proc_taskinfo()
            let size = Int32(MemoryLayout<proc_taskinfo>.size)
            guard proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &info, size) == size else { continue }
            // Mach time units on Apple Silicon: convert to ns
            let ticks = info.pti_total_user + info.pti_total_system
            let ns = ticks * UInt64(timebase.numer) / UInt64(max(timebase.denom, 1))
            seen[pid] = ns
            var cpu = 0.0
            if let prev = lastCPU[pid], lastAt > 0, dtNs > 0, ns >= prev { cpu = 100.0 * Double(ns - prev) / dtNs }
            procs.append(Proc(pid: pid, name: Self.name(pid), cpu: cpu, memMB: Int(info.pti_resident_size / 1_048_576)))
        }
        lastCPU = seen
        lastAt = now
        let byCPU = procs.sorted { $0.cpu > $1.cpu }.prefix(limit)
        let byMem = procs.sorted { $0.memMB > $1.memMB }.prefix(limit)
        return (Array(byCPU), Array(byMem))
    }

    private static func name(_ pid: pid_t) -> String {
        // Runs off the main thread: no AppKit here. "Foo.app/Contents/MacOS/Foo" -> "Foo"
        var buf = [CChar](repeating: 0, count: 4 * Int(MAXPATHLEN))
        if proc_pidpath(pid, &buf, UInt32(buf.count)) > 0 {
            let path = String(cString: buf)
            if let r = path.range(of: ".app/Contents/MacOS/") {
                return ((path[..<r.lowerBound]) as Substring).split(separator: "/").last.map(String.init) ?? path
            }
            return (path as NSString).lastPathComponent
        }
        var nb = [CChar](repeating: 0, count: 256)
        proc_name(pid, &nb, UInt32(nb.count))
        return String(cString: nb)
    }
}
