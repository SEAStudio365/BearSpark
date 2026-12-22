// Runs voice input's engine on audio files, for checking it without the helper.
//
//   voice-cli <models dir> transcribe <audio>...    text per file, with timings
//   voice-cli <models dir> features <audio> <out>   raw float32 features (frames × 80)
//   voice-cli <models dir> finish <raw text>...     punctuation and clean-up only
//   voice-cli <models dir> prepare                  compile every length for the Neural Engine
//
// The OpenCC and word tables are read from this repo's source tree.
import AVFoundation
import Darwin
import Foundation
import VoiceEngine

func fail(_ message: String) -> Never {
    FileHandle.standardError.write((message + "\n").data(using: .utf8)!)
    exit(1)
}

func footprintMB() -> Double {
    var info = task_vm_info_data_t()
    var count = mach_msg_type_number_t(MemoryLayout<task_vm_info_data_t>.size / MemoryLayout<integer_t>.size)
    _ = withUnsafeMutablePointer(to: &info) {
        $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
            task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &count)
        }
    }
    return Double(info.phys_footprint) / 1e6
}

/// Any audio file AVFoundation reads, as 16 kHz mono float samples.
func readAudio(_ path: String) throws -> [Float] {
    let file = try AVAudioFile(forReading: URL(fileURLWithPath: path))
    let target = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: VoiceEngine.sampleRate,
                               channels: 1, interleaved: false)!
    guard let converter = AVAudioConverter(from: file.processingFormat, to: target) else { fail("cannot convert \(path)") }
    let input = AVAudioPCMBuffer(pcmFormat: file.processingFormat, frameCapacity: AVAudioFrameCount(file.length))!
    try file.read(into: input)
    let capacity = AVAudioFrameCount(Double(file.length) * VoiceEngine.sampleRate / file.processingFormat.sampleRate) + 1024
    let output = AVAudioPCMBuffer(pcmFormat: target, frameCapacity: capacity)!
    var given = false
    var error: NSError?
    converter.convert(to: output, error: &error) { _, status in
        if given { status.pointee = .endOfStream; return nil }
        given = true
        status.pointee = .haveData
        return input
    }
    if let error { throw error }
    return Array(UnsafeBufferPointer(start: output.floatChannelData![0], count: Int(output.frameLength)))
}

let args = CommandLine.arguments
guard args.count >= 3 else { fail("usage: voice-cli <models dir> transcribe|features|finish|prepare ...") }

// Sources/voice-cli/main.swift → ChiaKey-Source
let source = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
    .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
let resources = VoiceEngine.Resources(
    models: URL(fileURLWithPath: args[1]),
    openCC: source.appendingPathComponent("ModulePackages/OVOFHanConvert/OpenCC"),
    casing: source.appendingPathComponent("DataTables/voice-casing.txt"),
    englishWords: source.appendingPathComponent("DataTables/english-words.txt"),
    personal: FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        .appendingPathComponent("BearSpark"))

do {
    print(String(format: "start footprint %.0f MB", footprintMB()))
    let t0 = Date()
    let engine = try VoiceEngine(resources: resources)
    print(String(format: "ready in %.2fs, footprint %.0f MB", Date().timeIntervalSince(t0), footprintMB()))

    switch args[2] {
    case "transcribe":
        for path in args.dropFirst(3) {
            let samples = try readAudio(path)
            // a run loop drains this after every event in the helper; here nothing would
            let t = try autoreleasepool { try engine.transcribe(samples) }
            print(String(format: "== %@ %.1fs  recognition %.2fs  clean-up %.3fs  footprint %.0f MB",
                         (path as NSString).lastPathComponent, Double(samples.count) / VoiceEngine.sampleRate,
                         t.recognitionSeconds, t.cleanupSeconds, footprintMB()))
            print("raw  " + t.raw)
            print("text " + t.text)
        }
    case "features":
        guard args.count == 5 else { fail("usage: voice-cli <models dir> features <audio> <out>") }
        let f = engine.features(try readAudio(args[3]))
        try f.withUnsafeBufferPointer { Data(buffer: $0) }.write(to: URL(fileURLWithPath: args[4]))
        print("\(f.count / 80) frames")
    case "finish":
        print("personal words: \(engine.personalWordCount)")
        for raw in args.dropFirst(3) { print(try engine.finish(raw: raw)) }
    case "prepare":
        let t = Date()
        try engine.prepare()
        print(String(format: "prepared in %.1fs, footprint %.0f MB", Date().timeIntervalSince(t), footprintMB()))
    default:
        fail("unknown command \(args[2])")
    }
} catch {
    fail("error: \(error)")
}
