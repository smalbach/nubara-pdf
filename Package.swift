// swift-tools-version:5.9
import PackageDescription

let package = Package(
    name: "EditorPDF",
    platforms: [.macOS(.v14)],
    targets: [
        .target(name: "PDFCore"),
        .executableTarget(name: "EditorPDF", dependencies: ["PDFCore"]),
        .testTarget(name: "PDFCoreTests", dependencies: ["PDFCore"]),
    ]
)
