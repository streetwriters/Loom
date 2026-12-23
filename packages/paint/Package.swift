// swift-tools-version: 6.0
import PackageDescription

// React Native's autolinking opens this package through a symlink in `<app>/ios/build/generated/autolinking/libs`, and
// the relative paths below start there.
let package = Package(
    name: "LoomPaint",
    platforms: [.iOS("15.1")],
    products: [
        .library(name: "LoomPaint", targets: ["LoomPaint"]),
    ],
    dependencies: [
        .package(name: "ReactNative", path: "../../../../xcframeworks"),
    ],
    targets: [
        .target(
            name: "LoomPaint",
            dependencies: [
                .product(name: "ReactHeaders", package: "ReactNative"),
                .product(name: "ReactNativeHeaders", package: "ReactNative"),
                .product(name: "ReactNativeDependenciesHeaders", package: "ReactNative"),
            ],
            path: "src",
            exclude: ["ReactCommon/react/renderer/loom/tests"],
            sources: ["React", "ReactCommon"],
            publicHeadersPath: "ReactCommon",
            cxxSettings: [
                .headerSearchPath("ReactCommon"),
                .define("LOOM_RENDERER", to: "1"),
                .define("DEBUG", .when(configuration: .debug)),
                .define("NDEBUG", .when(configuration: .release)),
            ],
            linkerSettings: [.linkedFramework("UIKit"), .linkedFramework("Metal"), .linkedFramework("QuartzCore"), .linkedFramework("CoreMotion")]
        ),
    ],
    cxxLanguageStandard: .cxx20
)
