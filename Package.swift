// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "Dandan",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "translation-probe", targets: ["TranslationProbe"]),
        .executable(name: "Dandan", targets: ["Dandan"])
    ],
    targets: [
        .target(name: "TranslationCore"),
        .executableTarget(name: "TranslationProbe", dependencies: ["TranslationCore"]),
        .executableTarget(
            name: "Dandan",
            dependencies: ["TranslationCore"],
            resources: [.process("StatusIcon.tiff"), .process("Resources")]
        ),
        .testTarget(name: "TranslationCoreTests", dependencies: ["TranslationCore"]),
        .testTarget(name: "DandanTests", dependencies: ["Dandan", "TranslationCore"])
    ]
)
