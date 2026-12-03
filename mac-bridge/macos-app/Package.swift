// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "PaperCrateApp",
    platforms: [
        .macOS(.v13)
    ],
    products: [
        .library(name: "PaperCrateCore", targets: ["PaperCrateCore"]),
        .executable(name: "PaperCrate", targets: ["PaperCrateApp"]),
        .executable(name: "PaperCrateCoreTestRunner", targets: ["PaperCrateCoreTestRunner"])
    ],
    targets: [
        .target(
            name: "PaperCrateCore",
            dependencies: [],
            linkerSettings: [
                .linkedFramework("AppKit"),
                .linkedFramework("Foundation"),
                .linkedFramework("Network"),
                .linkedFramework("Security"),
                .linkedFramework("ServiceManagement")
            ]
        ),
        .executableTarget(
            name: "PaperCrateApp",
            dependencies: ["PaperCrateCore"],
            linkerSettings: [
                .linkedFramework("AppKit"),
                .linkedFramework("Foundation")
            ]
        ),
        .executableTarget(
            name: "PaperCrateCoreTestRunner",
            dependencies: ["PaperCrateCore"]
        ),
        .testTarget(
            name: "PaperCrateCoreTests",
            dependencies: ["PaperCrateCore"]
        )
    ]
)
