// swift-tools-version:5.9
import PackageDescription

let package = Package(
    name: "NubaraPDF",
    platforms: [.macOS(.v14)],
    targets: [
        .target(name: "PDFCore"),
        .executableTarget(name: "NubaraPDF", dependencies: ["PDFCore"]),
        .testTarget(name: "PDFCoreTests", dependencies: ["PDFCore"]),
    ]
)
