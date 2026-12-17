// swift-tools-version: 6.0
// Built in a temporary directory by build.sh only when requested.
import PackageDescription

let package = Package(
    name: "HirselGoogle",
    platforms: [.macOS("26.0")],
    products: [.library(name: "HirselAppleServices", type: .dynamic, targets: ["GoogleHost"])],
    dependencies: [
        .package(url: "https://github.com/google/GoogleSignIn-iOS.git", exact: "10.1.0")
    ],
    targets: [
        .target(name: "GoogleHost", dependencies: [.product(name: "GoogleSignIn", package: "GoogleSignIn-iOS")])
    ]
)
