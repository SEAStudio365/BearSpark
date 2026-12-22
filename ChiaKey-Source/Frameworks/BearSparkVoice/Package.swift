// swift-tools-version: 6.0
// Voice input's recognition engine: FireRedASR2-AED and FireRedPunc on Core ML,
// plus the text clean-up that turns their output into Traditional Chinese.
// The dictation helper links VoiceEngine; voice-cli runs it on audio files.
import PackageDescription

let package = Package(
    name: "BearSparkVoice",
    platforms: [.macOS(.v15)],  // Core ML state (the decoder's K/V cache) and multifunction models
    products: [
        .library(name: "VoiceEngine", targets: ["VoiceEngine"]),
        .executable(name: "voice-cli", targets: ["voice-cli"]),
    ],
    targets: [
        .target(name: "VoiceEngine"),
        .executableTarget(name: "voice-cli", dependencies: ["VoiceEngine"]),
        // Scripts/build-voice-helper.sh wraps it into BearSparkVoice.app
        .executableTarget(name: "BearSparkVoiceHelper", dependencies: ["VoiceEngine"]),
    ],
    swiftLanguageModes: [.v5]
)
