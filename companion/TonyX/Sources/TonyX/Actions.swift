// Mac actions TonyOS may ask for, all through supported APIs:
// media / browser keys and Lock (CGEvent, needs Accessibility), volume
// (CoreAudio), screenshots (screencapture, needs Screen Recording), apps
// (NSWorkspace). The router maps each action to a permission category.
import AppKit
import ApplicationServices
import CoreAudio
import Foundation

enum MacActions {
    static var accessibility: Bool { AXIsProcessTrusted() }
    static var screenCapture: Bool { CGPreflightScreenCaptureAccess() }

    static func askAccessibility() {
        let opt = [kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: true] as CFDictionary
        _ = AXIsProcessTrustedWithOptions(opt)
    }

    // NX_KEYTYPE_* media keys as system-defined events
    enum MediaKey: Int32 { case mute = 7, play = 16, next = 17, previous = 18 }

    static func media(_ key: MediaKey) -> Bool {
        guard accessibility else { return false }
        for down in [true, false] {
            let flags = NSEvent.ModifierFlags(rawValue: down ? 0xA00 : 0xB00)
            let data1 = Int((key.rawValue << 16) | ((down ? 0xA : 0xB) << 8))
            guard let ev = NSEvent.otherEvent(with: .systemDefined, location: .zero, modifierFlags: flags, timestamp: 0,
                                              windowNumber: 0, context: nil, subtype: 8, data1: data1, data2: -1) else { return false }
            ev.cgEvent?.post(tap: .cghidEventTap)
        }
        return true
    }

    /// A key combination to the app in front (browser shortcuts, lock screen)
    static func keys(_ code: CGKeyCode, _ flags: CGEventFlags) -> Bool {
        guard accessibility, let src = CGEventSource(stateID: .hidSystemState) else { return false }
        let down = CGEvent(keyboardEventSource: src, virtualKey: code, keyDown: true)
        let up = CGEvent(keyboardEventSource: src, virtualKey: code, keyDown: false)
        down?.flags = flags
        up?.flags = flags
        down?.post(tap: .cghidEventTap)
        up?.post(tap: .cghidEventTap)
        return down != nil
    }

    /// Ctrl-Cmd-Q, the system "Lock Screen" shortcut
    static func lock() -> Bool { keys(12, [.maskControl, .maskCommand]) }

    static func screenshot(folder: String?, done: @escaping (Bool, String) -> Void) {
        guard screenCapture else { return done(false, "Needs Screen Recording permission for TonyX for Mac") }
        let dir = folder ?? (Paths.home.appendingPathComponent("Desktop").path)
        let f = DateFormatter()
        f.dateFormat = "yyyy-MM-dd 'at' HH.mm.ss"
        let path = (dir as NSString).appendingPathComponent("TonyX \(f.string(from: Date())).png")
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/sbin/screencapture")
        p.arguments = ["-x", path]
        p.terminationHandler = { proc in
            DispatchQueue.main.async { done(proc.terminationStatus == 0, proc.terminationStatus == 0 ? "" : "screencapture failed") }
        }
        do { try p.run() } catch { done(false, error.localizedDescription) }
    }

    static func open(bundleId: String, done: @escaping (Bool, String) -> Void) {
        guard let url = NSWorkspace.shared.urlForApplication(withBundleIdentifier: bundleId) else {
            return done(false, "App not installed")
        }
        NSWorkspace.shared.openApplication(at: url, configuration: NSWorkspace.OpenConfiguration()) { _, err in
            DispatchQueue.main.async { done(err == nil, err?.localizedDescription ?? "") }
        }
    }
}

/// Output volume of the default device (CoreAudio; no permission needed)
enum Volume {
    private static func device() -> AudioObjectID? {
        var id = AudioObjectID(0)
        var size = UInt32(MemoryLayout<AudioObjectID>.size)
        var addr = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyDefaultOutputDevice,
                                              mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
        return AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &size, &id) == noErr ? id : nil
    }

    private static func addr(_ sel: AudioObjectPropertySelector, _ el: UInt32) -> AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(mSelector: sel, mScope: kAudioDevicePropertyScopeOutput, mElement: el)
    }

    /// The main element, or the first two channels on devices without one
    private static func elements(_ dev: AudioObjectID, _ sel: AudioObjectPropertySelector) -> [UInt32] {
        var a = addr(sel, kAudioObjectPropertyElementMain)
        if AudioObjectHasProperty(dev, &a) { return [kAudioObjectPropertyElementMain] }
        return [1, 2].filter { var b = addr(sel, $0); return AudioObjectHasProperty(dev, &b) }
    }

    static func get() -> (volume: Int, muted: Bool)? {
        guard let dev = device() else { return nil }
        let els = elements(dev, kAudioDevicePropertyVolumeScalar)
        guard !els.isEmpty else { return nil }
        var total: Float32 = 0
        for el in els {
            var v: Float32 = 0
            var size = UInt32(MemoryLayout<Float32>.size)
            var a = addr(kAudioDevicePropertyVolumeScalar, el)
            AudioObjectGetPropertyData(dev, &a, 0, nil, &size, &v)
            total += v
        }
        var muted: UInt32 = 0
        var size = UInt32(MemoryLayout<UInt32>.size)
        var m = addr(kAudioDevicePropertyMute, kAudioObjectPropertyElementMain)
        if AudioObjectHasProperty(dev, &m) { AudioObjectGetPropertyData(dev, &m, 0, nil, &size, &muted) }
        return (Int((total / Float32(els.count) * 100).rounded()), muted != 0)
    }

    static func set(_ pct: Int) -> Bool {
        guard let dev = device() else { return false }
        var v = Float32(max(0, min(100, pct))) / 100
        var ok = false
        for el in elements(dev, kAudioDevicePropertyVolumeScalar) {
            var a = addr(kAudioDevicePropertyVolumeScalar, el)
            ok = AudioObjectSetPropertyData(dev, &a, 0, nil, UInt32(MemoryLayout<Float32>.size), &v) == noErr || ok
        }
        return ok
    }

    static func toggleMute() -> Bool {
        guard let dev = device(), let now = get() else { return false }
        var m = addr(kAudioDevicePropertyMute, kAudioObjectPropertyElementMain)
        guard AudioObjectHasProperty(dev, &m) else { return MacActions.media(.mute) }
        var v: UInt32 = now.muted ? 0 : 1
        return AudioObjectSetPropertyData(dev, &m, 0, nil, UInt32(MemoryLayout<UInt32>.size), &v) == noErr
    }
}

/// The app in front decides the Home layout on TonyOS
enum Profiles {
    static let builtIn: [String: String] = [
        "com.microsoft.VSCode": "dev", "com.microsoft.VSCodeInsiders": "dev", "com.todesktop.230313mzl4w4u92": "dev",
        "com.apple.dt.Xcode": "dev", "dev.zed.Zed": "dev", "com.sublimetext.4": "dev",
        "com.apple.Safari": "browser", "com.google.Chrome": "browser", "company.thebrowser.Browser": "browser",
        "org.mozilla.firefox": "browser", "com.microsoft.edgemac": "browser", "com.brave.Browser": "browser",
        "com.apple.Terminal": "terminal", "com.googlecode.iterm2": "terminal", "dev.warp.Warp-Stable": "terminal",
        "com.mitchellh.ghostty": "terminal", "net.kovidgoyal.kitty": "terminal",
        "com.apple.Music": "media", "com.spotify.client": "media", "com.apple.podcasts": "media",
    ]

    static func profile(_ bundle: String, _ cfg: AppConfig) -> String {
        if let p = cfg.profiles[bundle] { return p }
        if bundle.hasPrefix("com.jetbrains.") { return "dev" }
        return builtIn[bundle] ?? ""
    }
}
