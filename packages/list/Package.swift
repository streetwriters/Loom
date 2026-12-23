// swift-tools-version: 6.0
import PackageDescription

// React Native's autolinking opens this package through a symlink in `<app>/ios/build/generated/autolinking/libs`, and
// the relative paths below start there.
let package = Package(
    name: "LoomList",
    platforms: [.iOS("15.1")],
    products: [
        .library(name: "LoomList", targets: ["LoomList"]),
    ],
    dependencies: [
        .package(name: "ReactNative", path: "../../../../xcframeworks"),
    ],
    targets: [
        .target(
            name: "LoomList",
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
                .headerSearchPath("React/Views/LoomList"),
                .define("LOOM_RENDERER", to: "1"),
                .define("DEBUG", .when(configuration: .debug)),
                .define("NDEBUG", .when(configuration: .release)),
            ],
            linkerSettings: [.linkedFramework("UIKit")]
        ),
    ],
    cxxLanguageStandard: .cxx20
)
