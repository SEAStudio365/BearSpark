// BearSpark's voice input helper: records while the input method says the key
// is held, recognizes, and sends the text back. A background app (LSUIElement)
// in BearSpark.app/Contents/SharedSupport. Only this process opens the
// microphone, but macOS attributes a nested app of the same team to the outer
// bundle: the permission, and the NSMicrophoneUsageDescription it requires,
// belong to BearSpark.app (Takao-Info.plist), and a missing one is a crash.
//
// The input method talks to it over two CFMessagePorts named after the input
// method's bundle id; see ChiaKeyVoiceInput.h for its side.
//
//   <ime id>.voice      this helper listens: start, stop, cancel, quit
//   <ime id>.voice.ime  the input method listens: listening, recognizing, text, failed,
//                       and the microphone level while recording
import AppKit
import AVFoundation
import os
import VoiceEngine

enum Message: Int32 {
    // input method → helper
    case start = 1, stop = 2, cancel = 3, quit = 4
    case reload = 5   // from Preferences: the models were installed or removed
    // helper → input method
    case listening = 11, recognizing = 12, text = 13, failed = 14
    case level = 15   // a Float32 RMS, about 20 times a second, for the indicator
}

let imeIdentifier: String = {
    let args = CommandLine.arguments
    if let i = args.firstIndex(of: "--ime"), i + 1 < args.count { return args[i + 1] }
    // …/BearSpark.app/Contents/SharedSupport/BearSparkVoice.app
    let outer = Bundle.main.bundleURL.deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    return Bundle(url: outer)?.bundleIdentifier ?? "com.seastudio.inputmethod.BearSpark"
}()

let logger = Logger(subsystem: "com.seastudio.inputmethod.BearSpark.Voice", category: "helper")
func log(_ s: String) { logger.log("\(s, privacy: .public)") }

/// Where the downloaded models live. One place for release and dev builds:
/// 1.3 GB is not worth keeping twice.
let modelsDirectory = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
    .appendingPathComponent("BearSpark/Voice/Models")

final class Recorder {
    private let engine = AVAudioEngine()
    private let lock = NSLock()
    private var samples: [Float] = []
    private(set) var running = false
    /// Called on the main queue with each buffer's RMS while recording.
    var onLevel: ((Float) -> Void)?
    static let maxSeconds = 120.0

    func start() throws {
        lock.withLock { samples.removeAll(keepingCapacity: true) }
        let input = engine.inputNode
        let format = input.outputFormat(forBus: 0)
        guard format.sampleRate > 0,
              let target = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: VoiceEngine.sampleRate,
                                         channels: 1, interleaved: false),
              let converter = AVAudioConverter(from: format, to: target)
        else { throw NSError(domain: "BearSparkVoice", code: 1, userInfo: [NSLocalizedDescriptionKey: "沒有可用的麥克風"]) }
        input.installTap(onBus: 0, bufferSize: 1024, format: format) { [weak self] buffer, _ in
            guard let self else { return }
            let capacity = AVAudioFrameCount(Double(buffer.frameLength) * VoiceEngine.sampleRate / format.sampleRate) + 32
            guard let out = AVAudioPCMBuffer(pcmFormat: target, frameCapacity: capacity) else { return }
            var given = false
            converter.convert(to: out, error: nil) { _, status in
                if given { status.pointee = .noDataNow; return nil }
                given = true
                status.pointee = .haveData
                return buffer
            }
            let chunk = UnsafeBufferPointer(start: out.floatChannelData![0], count: Int(out.frameLength))
            if !chunk.isEmpty, let onLevel = self.onLevel {
                var sum: Float = 0
                for x in chunk { sum += x * x }
                let rms = (sum / Float(chunk.count)).squareRoot()
                DispatchQueue.main.async { onLevel(rms) }
            }
            self.lock.withLock {
                if Double(self.samples.count) < Recorder.maxSeconds * VoiceEngine.sampleRate {
                    self.samples.append(contentsOf: chunk)
                }
            }
        }
        engine.prepare()
        try engine.start()
        running = true
    }

    /// Stops and returns what was heard.
    func stop() -> [Float] {
        guard running else { return [] }
        engine.stop()
        engine.inputNode.removeTap(onBus: 0)
        running = false
        return lock.withLock { samples }
    }

    /// True when the loudest 100 ms is still too quiet to be speech, as when
    /// the key was held for a Command-click.
    static func isSilent(_ s: [Float]) -> Bool {
        let window = Int(VoiceEngine.sampleRate / 10)
        guard s.count >= 3 * window else { return true }   // under 0.3 s
        var loudest: Float = 0
        var i = 0
        while i + window <= s.count {
            var sum: Float = 0
            for j in i..<(i + window) { sum += s[j] * s[j] }
            loudest = max(loudest, (sum / Float(window)).squareRoot())
            i += window / 2
        }
        return loudest < 0.005
    }
}

final class Helper: NSObject, NSApplicationDelegate {
    private let recorder = Recorder()
    private let work = DispatchQueue(label: "BearSparkVoice.recognition")
    private var engine: VoiceEngine?
    private var engineError: String?
    private var port: CFMessagePort?
    private var take = 0   // which recording a result belongs to; a newer one drops it

    func applicationDidFinishLaunching(_ notification: Notification) {
        recorder.onLevel = { [weak self] rms in
            guard let self, self.recorder.running else { return }
            var v = rms
            self.send(.level, data: Data(bytes: &v, count: MemoryLayout<Float>.size))
        }
        guard openPort() else {
            log("another helper already serves \(imeIdentifier); quitting")
            NSApp.terminate(nil)
            return
        }
        AVCaptureDevice.requestAccess(for: .audio) { granted in
            if !granted { log("microphone access denied") }
        }
        work.async { self.loadEngine() }
    }

    private func loadEngine() {
        let data = Bundle.main.resourceURL!.appendingPathComponent("VoiceData")
        engine = nil
        engineError = nil
        EngineState.preparing.write()
        do {
            try VoiceEngine.compilePackages(in: modelsDirectory)
            let e = try VoiceEngine(resources: .init(
                models: modelsDirectory,
                openCC: data.appendingPathComponent("OpenCC"),
                casing: data.appendingPathComponent("voice-casing.txt"),
                englishWords: data.appendingPathComponent("english-words.txt"),
                personal: modelsDirectory.deletingLastPathComponent().deletingLastPathComponent()))
            let t = Date()
            try e.prepare()   // the Neural Engine compiles each length once; the system keeps it
            log(String(format: "ready, prepared in %.1fs", Date().timeIntervalSince(t)))
            engine = e
            EngineState.ready.write()
            let freed = EngineCache.removeStale(preparedSince: t)
            if freed > 0 { log("removed \(freed / 1_000_000) MB of stale Neural Engine cache") }
        } catch {
            engineError = "\(error)"
            EngineState.missing.write()
            log("cannot load the models from \(modelsDirectory.path): \(error)")
        }
    }

    private func openPort() -> Bool {
        var context = CFMessagePortContext(version: 0, info: Unmanaged.passUnretained(self).toOpaque(),
                                           retain: nil, release: nil, copyDescription: nil)
        let callback: CFMessagePortCallBack = { _, msgid, _, info in
            let helper = Unmanaged<Helper>.fromOpaque(info!).takeUnretainedValue()
            if let m = Message(rawValue: msgid) { helper.receive(m) }
            return nil
        }
        var shouldFree: DarwinBoolean = false
        guard let p = CFMessagePortCreateLocal(nil, "\(imeIdentifier).voice" as CFString, callback, &context, &shouldFree)
        else { return false }
        port = p
        CFRunLoopAddSource(CFRunLoopGetMain(), CFMessagePortCreateRunLoopSource(nil, p, 0), .commonModes)
        return true
    }

    private func send(_ m: Message, _ text: String = "") {
        send(m, data: text.data(using: .utf8)!)
    }

    private func send(_ m: Message, data: Data) {
        guard let remote = CFMessagePortCreateRemote(nil, "\(imeIdentifier).voice.ime" as CFString) else {
            log("the input method is not listening")
            return
        }
        CFMessagePortSendRequest(remote, m.rawValue, data as CFData, 1, 0, nil, nil)
        CFMessagePortInvalidate(remote)
    }

    private func receive(_ m: Message) {
        log("received \(m)")
        switch m {
        case .start:
            take += 1
            if recorder.running { _ = recorder.stop() }
            if AVCaptureDevice.authorizationStatus(for: .audio) == .denied {
                send(.failed, "麥克風權限被關閉了，請到「系統設定 › 隱私權與安全性 › 麥克風」打開 BearSparkVoice")
                return
            }
            do {
                try recorder.start()
                send(.listening)
            } catch {
                send(.failed, "無法開始錄音：\(error.localizedDescription)")
            }
        case .stop:
            let samples = recorder.stop()
            if Recorder.isSilent(samples) {
                send(.text, "")
                return
            }
            send(.recognizing)
            let current = take
            work.async {
                let reply: (Message, String)
                var usage: (speech: Double, wait: Double)?
                if let engine = self.engine {
                    do {
                        let t = try autoreleasepool { try engine.transcribe(samples) }
                        let speech = Double(samples.count) / VoiceEngine.sampleRate
                        log(String(format: "%.1fs of speech in %.2fs, %d personal words", speech,
                                   t.recognitionSeconds + t.cleanupSeconds, t.personalWords))
                        reply = (.text, t.text)
                        usage = (speech, t.recognitionSeconds + t.cleanupSeconds)
                    } catch {
                        reply = (.failed, "辨識失敗：\(error)")
                    }
                } else {
                    reply = (.failed, self.engineError.map { _ in "還沒下載語音模型，請到偏好設定的「語音」分頁下載" }
                                          ?? "語音模型準備中，第一次約需 1～2 分鐘，請稍候再試")
                    // the models may have arrived since; the next take will find them
                    if self.engineError != nil { self.loadEngine() }
                }
                DispatchQueue.main.async {
                    guard current == self.take else { return }
                    self.send(reply.0, reply.1)
                    if let usage {
                        UsageStats.record(text: reply.1, speechSeconds: usage.speech, waitSeconds: usage.wait)
                    }
                }
            }
        case .cancel:
            take += 1
            _ = recorder.stop()
        case .reload:
            log("reloading the models")
            work.async { self.loadEngine() }
        case .quit:
            _ = recorder.stop()
            NSApp.terminate(nil)
        default:
            break
        }
    }
}

let app = NSApplication.shared
let helper = Helper()
app.delegate = helper
app.setActivationPolicy(.accessory)
app.run()
