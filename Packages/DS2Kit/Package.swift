// swift-tools-version:5.9
import PackageDescription

// Platform-independent DS2 / bridge logic. Builds and tests on Linux too:
//   swift test  (or: docker run --rm -v $PWD:/p -w /p swift:5.10 swift test)
let package = Package(
    name: "DS2Kit",
    platforms: [.iOS(.v16), .macOS(.v13)],
    products: [.library(name: "DS2Kit", targets: ["DS2Kit"])],
    targets: [
        .target(name: "DS2Kit"),
        .testTarget(name: "DS2KitTests", dependencies: ["DS2Kit"], resources: [.copy("ms42_sample.csv")]),
    ]
)
