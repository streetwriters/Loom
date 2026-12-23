// swift-tools-version: 6.0
import PackageDescription

// React Native's autolinking opens this package through a symlink in `<app>/ios/build/generated/autolinking/libs`, and
// the relative paths below start there.
let package = Package(
    name: "LoomMotion",
    platforms: [.iOS("15.1")],
    products: [
        .library(name: "LoomMotion", targets: ["LoomMotion"]),
    ],
    dependencies: [
        .package(name: "ReactNative", path: "../../../../xcframeworks"),
    ],
    targets: [
        .target(
            name: "LoomMotion",
            dependencies: [
                .product(name: "ReactHeaders", package: "ReactNative"),
                .product(name: "ReactNativeHeaders", package: "ReactNative"),
                .product(name: "ReactNativeDependenciesHeaders", package: "ReactNative"),
            ],
            path: "src",
            sources: ["React", "ReactCommon"],
            publicHeadersPath: "ReactCommon",
            cxxSettings: [
                .headerSearchPath("ReactCommon"),
                .define("LOOM_RENDERER", to: "1"),
                .define("DEBUG", .when(configuration: .debug)),
                .define("NDEBUG", .when(configuration: .release)),
            ],
            linkerSettings: [.linkedFramework("CoreMotion")]
        ),
    ],
    cxxLanguageStandard: .cxx20
)
