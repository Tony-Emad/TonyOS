// swift-tools-version:5.9
// TonyX for Mac: the macOS side of TonyX (TonyOS).
// `swift build` builds it; scripts/build_app.sh makes the .app bundle (Bluetooth needs its Info.plist).
import PackageDescription

let package = Package(
    name: "TonyX",
    platforms: [.macOS(.v14)],
    targets: [
        // Wire format, crypto and pure parsers: no AppKit, unit-tested
        .target(name: "TonyXCore"),
        .executableTarget(
            name: "TonyX",
            dependencies: ["TonyXCore"],
            linkerSettings: [
                .linkedFramework("CoreBluetooth"),
                .linkedFramework("IOKit"),
                .linkedFramework("CoreAudio"),
                .linkedFramework("ServiceManagement"),
            ]
        ),
        .testTarget(name: "TonyXCoreTests", dependencies: ["TonyXCore"]),
    ]
)
