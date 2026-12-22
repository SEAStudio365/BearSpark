import CoreML
import Foundation

public enum VoiceError: Error, CustomStringConvertible {
    case missingResource(String)
    case badResource(String)
    case model(String)

    public var description: String {
        switch self {
        case .missingResource(let name): return "missing resource: \(name)"
        case .badResource(let name): return "unreadable resource: \(name)"
        case .model(let what): return "model error: \(what)"
        }
    }
}

/// FireRedASR2-AED on Core ML: an encoder per fixed input length on the Neural
/// Engine, and a greedy decoder on the CPU whose self-attention K/V cache lives
/// in Core ML state.
///
/// Both models are multifunction packages, one function per length (f1000 is
/// 10 s of audio). The shorter lengths stay loaded; the longer ones are loaded
/// for a take that needs them and released after, because each loaded length
/// holds its own working memory.
final class Recognizer {
    static let lengths = [1000, 2000, 3000, 6000]   // input frames, 100 per second
    static let residentLengths: Set<Int> = [1000, 2000]
    static let maxSeconds = 60.0
    private static let sos: Int32 = 3, eos: Int32 = 4, maxTokens = 384

    private let encoderURL: URL
    private let decoderURL: URL
    private let tokens: [Int: String]
    private var loaded: [Int: (encoder: MLModel, decoder: MLModel)] = [:]

    init(encoder: URL, decoder: URL, dictionary: URL) throws {
        encoderURL = encoder
        decoderURL = decoder
        tokens = try Recognizer.readDictionary(dictionary)
    }

    private static func readDictionary(_ url: URL) throws -> [Int: String] {
        var map: [Int: String] = [:]
        for line in try String(contentsOf: url, encoding: .utf8).split(separator: "\n") {
            let parts = line.split(separator: " ")
            if parts.count == 2, let id = Int(parts[1]) { map[id] = String(parts[0]) }
        }
        guard !map.isEmpty else { throw VoiceError.badResource(url.lastPathComponent) }
        return map
    }

    private func models(for length: Int) throws -> (encoder: MLModel, decoder: MLModel) {
        if let m = loaded[length] { return m }
        func load(_ url: URL, _ units: MLComputeUnits) throws -> MLModel {
            let cfg = MLModelConfiguration()
            cfg.functionName = "f\(length)"
            cfg.computeUnits = units
            return try MLModel(contentsOf: url, configuration: cfg)
        }
        // The decoder is refused by the Neural Engine (error -14), and the GPU's
        // graph compiler never finishes on this encoder; see Docs/VoiceInput.md.
        let pair = (try load(encoderURL, .cpuAndNeuralEngine), try load(decoderURL, .cpuOnly))
        loaded[length] = pair
        return pair
    }

    /// Loads every length once so the Neural Engine compiles them now rather than
    /// on the first take that needs each one (13–25 s apiece the very first time).
    func prepareAll() throws {
        for length in Recognizer.lengths {
            _ = try models(for: length)
            if !Recognizer.residentLengths.contains(length) { loaded[length] = nil }
        }
    }

    func releaseLongLengths() {
        for length in loaded.keys where !Recognizer.residentLengths.contains(length) { loaded[length] = nil }
    }

    /// Recognizes normalised features (frames × 80) of at most 60 s.
    /// Returns the model's own text: Simplified Chinese, English in capitals, no punctuation.
    func recognize(features: [Float]) throws -> String {
        let frames = features.count / Fbank.bins
        guard frames > 0 else { return "" }
        guard let length = Recognizer.lengths.first(where: { $0 >= frames }) else {
            throw VoiceError.model("\(frames) frames is longer than the longest model")
        }
        let (encoder, decoder) = try models(for: length)

        let feats = try MLMultiArray(shape: [1, NSNumber(value: length), 80], dataType: .float32)
        let dst = feats.dataPointer.bindMemory(to: Float.self, capacity: length * 80)
        dst.initialize(repeating: 0, count: length * 80)
        features.withUnsafeBufferPointer { dst.update(from: $0.baseAddress!, count: features.count) }
        let encoded = try encoder.prediction(from: MLDictionaryFeatureProvider(dictionary: [
            "feats": feats, "length": Recognizer.scalar(frames)]))
        guard let crossK = encoded.featureValue(for: "cross_k"), let crossV = encoded.featureValue(for: "cross_v")
        else { throw VoiceError.model("encoder output") }

        let encLen = try Recognizer.scalar(Recognizer.validEncoderFrames(frames, length: length))
        let state = decoder.makeState()
        let token = try MLMultiArray(shape: [1, 1], dataType: .int32)
        let pos = try MLMultiArray(shape: [1], dataType: .int32)
        var ids: [Int] = []
        var tok = Recognizer.sos
        for p in 0..<Recognizer.maxTokens {
            token[0] = NSNumber(value: tok)
            pos[0] = NSNumber(value: p)
            let out = try decoder.prediction(from: MLDictionaryFeatureProvider(dictionary: [
                "token": token, "pos": pos, "cross_k": crossK, "cross_v": crossV, "enc_len": encLen,
            ]), using: state)
            guard let best = out.featureValue(for: "best")?.multiArrayValue else { throw VoiceError.model("decoder output") }
            tok = best[0].int32Value
            if tok == Recognizer.eos { break }
            ids.append(Int(tok))
        }
        return ids.map { tokens[$0] ?? "" }.joined()
            .replacingOccurrences(of: "▁", with: " ")
            .trimmingCharacters(in: .whitespaces)
    }

    private static func scalar(_ v: Int) throws -> MLMultiArray {
        let a = try MLMultiArray(shape: [1], dataType: .int32)
        a[0] = NSNumber(value: v)
        return a
    }

    /// Encoder frames that hold real audio, as the encoder's mask counts them: it
    /// pads 6 frames, keeps every other position but the last of the padded input
    /// (mask[:-2:2]), then every other but the last of those again; a kept position
    /// below the real frame count is real.
    static func validEncoderFrames(_ frames: Int, length: Int) -> Int {
        let first = Array(stride(from: 0, to: length + 6 - 2, by: 2))
        return stride(from: 0, to: first.count - 1, by: 2).filter { first[$0] < frames }.count
    }

    /// Splits audio over 60 s at the quietest 100 ms between 45 s and 55 s into each piece.
    static func split(_ samples: [Float]) -> [ArraySlice<Float>] {
        let rate = Fbank.sampleRate
        var pieces: [ArraySlice<Float>] = []
        var rest = samples[...]
        while Double(rest.count) / Double(rate) > maxSeconds {
            let base = rest.startIndex
            let window = rate / 10, step = window / 2
            var best = base + 45 * rate, bestEnergy = Float.infinity
            var s = base + 45 * rate
            while s + window <= base + 55 * rate {
                var e: Float = 0
                for i in s..<(s + window) { e += rest[i] * rest[i] }
                if e < bestEnergy { bestEnergy = e; best = s + window / 2 }
                s += step
            }
            pieces.append(rest[base..<best])
            rest = rest[best...]
        }
        pieces.append(rest)
        return pieces
    }
}
