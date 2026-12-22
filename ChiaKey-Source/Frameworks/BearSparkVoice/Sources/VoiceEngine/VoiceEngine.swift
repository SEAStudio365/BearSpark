import CoreML
import Foundation

/// Speech to BearSpark text: 16 kHz mono audio in, punctuated Traditional
/// Chinese out. Not thread-safe; use one engine from one queue.
public final class VoiceEngine {
    /// Where everything the engine reads lives.
    public struct Resources {
        /// Holds FireRedEncoder.mlmodelc, FireRedDecoder.mlmodelc, FireRedPunc.mlmodelc,
        /// dict.txt, cmvn.txt and punc-vocab.txt.
        public var models: URL
        /// Holds STPhrases, STCharacters, TWVariantsPhrases and TWVariants (.txt).
        public var openCC: URL
        public var casing: URL
        public var englishWords: URL
        /// BearSpark's Application Support folder, for the user's own words
        /// (SmartMandarinUserData.db) and the readings in the active lexicon.
        /// Nil leaves them out.
        public var personal: URL?

        public init(models: URL, openCC: URL, casing: URL, englishWords: URL, personal: URL? = nil) {
            self.models = models
            self.openCC = openCC
            self.casing = casing
            self.englishWords = englishWords
            self.personal = personal
        }
    }

    public struct Transcript {
        /// The recognizer's own text: Simplified Chinese, English in capitals.
        public var raw: String
        public var text: String
        public var recognitionSeconds: Double
        public var cleanupSeconds: Double
        /// How many stretches became one of the user's own words.
        public var personalWords: Int
    }

    public static let sampleRate = Double(Fbank.sampleRate)

    /// The downloaded models come as .mlpackage, compiled here on first use
    /// (about 2.5 s for all three): a compiled model need not match this
    /// system's Core ML. Each package is removed once compiled.
    public static func compilePackages(in models: URL) throws {
        let fm = FileManager.default
        let packages = (try? fm.contentsOfDirectory(at: models, includingPropertiesForKeys: nil)) ?? []
        for package in packages where package.pathExtension == "mlpackage" {
            let target = package.deletingPathExtension().appendingPathExtension("mlmodelc")
            let compiled = try MLModel.compileModel(at: package)
            try? fm.removeItem(at: target)
            try fm.moveItem(at: compiled, to: target)
            try fm.removeItem(at: package)
        }
    }

    private let fbank = Fbank()
    private let cmvn: CMVN
    private let recognizer: Recognizer
    private let punctuator: Punctuator
    private let cleanup: TextCleanup

    public init(resources r: Resources) throws {
        let m = r.models
        func need(_ name: String) throws -> URL {
            let url = m.appendingPathComponent(name)
            guard FileManager.default.fileExists(atPath: url.path) else { throw VoiceError.missingResource(name) }
            return url
        }
        cmvn = try CMVN(contentsOf: need("cmvn.txt"))
        recognizer = try Recognizer(encoder: need("FireRedEncoder.mlmodelc"), decoder: need("FireRedDecoder.mlmodelc"),
                                    dictionary: need("dict.txt"))
        punctuator = try Punctuator(model: need("FireRedPunc.mlmodelc"), vocabulary: need("punc-vocab.txt"))
        cleanup = try TextCleanup(openCC: r.openCC, casing: r.casing, englishWords: r.englishWords,
                                  personal: r.personal.map { PersonalLexicon(root: $0) })
    }

    /// Has the Neural Engine compile every length now, so no take waits for it.
    /// Slow the very first time after the models arrive (about a minute in all);
    /// the system keeps the result.
    public func prepare() throws { try recognizer.prepareAll() }

    /// Normalised model features for samples at ±1 scale; exposed for testing.
    public func features(_ samples: [Float]) -> [Float] {
        var f = fbank.compute(samples.map { $0 * 32768 })
        cmvn.apply(&f)
        return f
    }

    /// samples: 16 kHz mono at ±1 scale, any length; over 60 s is split at pauses.
    public func transcribe(_ samples: [Float]) throws -> Transcript {
        let t0 = Date()
        defer { recognizer.releaseLongLengths() }
        var raws: [String] = []
        for piece in Recognizer.split(samples) {
            let text = try recognizer.recognize(features: features(Array(piece)))
            if !text.isEmpty { raws.append(text) }
        }
        let t1 = Date()
        // each piece is punctuated on its own: a piece ends at a pause
        var text = ""
        for raw in raws { text += try punctuator.punctuate(raw) }
        let cleaned = cleanup.clean(text)
        return Transcript(raw: raws.joined(separator: " "), text: cleaned.text,
                          recognitionSeconds: t1.timeIntervalSince(t0), cleanupSeconds: Date().timeIntervalSince(t1),
                          personalWords: cleaned.personalWords)
    }

    /// The text clean-up alone (punctuation, conversion, casing, spacing); for testing.
    public func finish(raw: String) throws -> String {
        cleanup.clean(try punctuator.punctuate(raw)).text
    }

    /// How many of the user's own words are loaded; for testing.
    public var personalWordCount: Int {
        cleanup.personal?.refreshIfNeeded()
        return cleanup.personal?.wordCount ?? 0
    }
}
