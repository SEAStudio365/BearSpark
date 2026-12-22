import CoreML
import Foundation

/// FireRedPunc (a Chinese BERT) on Core ML: after each token it predicts nothing,
/// ，, 。, ？ or ！. Runs on the CPU: on the GPU every new input length compiles
/// a new graph, and memory grew past 7 GB in testing.
final class Punctuator {
    private static let labels = ["", "，", "。", "？", "！"]
    /// The model takes at most 512 tokens, [CLS] included. Longer text goes through
    /// in overlapping windows, so no cut lands without context on both sides.
    private static let window = 500, keep = 400

    private let model: MLModel
    private let vocab: [String: Int32]
    private let cls: Int32, unk: Int32

    init(model url: URL, vocabulary: URL) throws {
        let cfg = MLModelConfiguration()
        cfg.computeUnits = .cpuOnly
        model = try MLModel(contentsOf: url, configuration: cfg)
        var v: [String: Int32] = [:]
        let lines = try String(contentsOf: vocabulary, encoding: .utf8).components(separatedBy: "\n")
        for (i, t) in lines.enumerated() where !t.isEmpty { v[t] = Int32(i) }
        guard let c = v["[CLS]"], let u = v["[UNK]"] else { throw VoiceError.badResource(vocabulary.lastPathComponent) }
        vocab = v; cls = c; unk = u
    }

    /// Adds punctuation to the recognizer's text. English comes back in lower case,
    /// as BERT tokenizes it; TextCleanup restores the casing.
    func punctuate(_ text: String) throws -> String {
        let (tokens, ids) = tokenize(text)
        guard !ids.isEmpty else { return "" }
        let preds = try predict(ids)
        var out = ""
        for (i, t) in tokens.enumerated() {
            if t.hasPrefix("##") {
                out += t.dropFirst(2)
            } else {
                // two English words in a row: the tokenizer dropped the space between them
                if i > 0, Punctuator.isAsciiAlphanumeric(t.unicodeScalars.first),
                   Punctuator.isAsciiAlphanumeric(tokens[i - 1].unicodeScalars.last), preds[i - 1] == 0 {
                    out += " "
                }
                out += t
            }
            out += Punctuator.labels[preds[i]]
        }
        return out
    }

    static func isAsciiAlphanumeric(_ c: Unicode.Scalar?) -> Bool {
        guard let c else { return false }
        return ("a"..."z").contains(c) || ("A"..."Z").contains(c) || ("0"..."9").contains(c)
    }

    private func predict(_ ids: [Int32]) throws -> [Int] {
        var preds = [Int](repeating: 0, count: ids.count)
        var start = 0
        while start < ids.count {
            let end = min(start + Punctuator.window, ids.count)
            let chunk = try run(Array(ids[start..<end]))
            let last = end == ids.count ? end : start + Punctuator.keep
            for i in start..<last { preds[i] = chunk[i - start] }
            if end == ids.count { break }
            start += Punctuator.keep
        }
        return preds
    }

    private func run(_ ids: [Int32]) throws -> [Int] {
        let n = ids.count + 1
        let input = try MLMultiArray(shape: [1, NSNumber(value: n)], dataType: .int32)
        let p = input.dataPointer.bindMemory(to: Int32.self, capacity: n)
        p[0] = cls
        for (i, id) in ids.enumerated() { p[i + 1] = id }
        let out = try model.prediction(from: MLDictionaryFeatureProvider(dictionary: ["input_ids": input]))
        guard let logits = out.featureValue(for: "logits")?.multiArrayValue else { throw VoiceError.model("punctuation output") }
        let shaped = MLShapedArray<Float>(converting: logits)
        let classes = Punctuator.labels.count
        let scalars = shaped.scalars
        return (1..<n).map { pos in
            let row = scalars[(pos * classes)..<(pos * classes + classes)]
            return row.indices.max(by: { row[$0] < row[$1] })! - pos * classes
        }
    }

    // MARK: - BERT-Chinese tokenizer

    /// Lower case, accents stripped, one token per Han character, punctuation and
    /// spaces split words, then greedy WordPiece. A word WordPiece cannot cover
    /// keeps its own text and reads as [UNK].
    func tokenize(_ text: String) -> (tokens: [String], ids: [Int32]) {
        var tokens: [String] = [], ids: [Int32] = []
        for w in Punctuator.words(text) {
            let chars = Array(w)
            var start = 0
            var pieces: [String]? = []
            while start < chars.count {
                var end = chars.count
                var hit: String?
                while end > start {
                    let sub = (start > 0 ? "##" : "") + String(chars[start..<end])
                    if vocab[sub] != nil { hit = sub; break }
                    end -= 1
                }
                guard let h = hit else { pieces = nil; break }
                pieces!.append(h)
                start = end
            }
            if let ps = pieces {
                tokens += ps; ids += ps.map { vocab[$0]! }
            } else {
                tokens.append(w); ids.append(unk)
            }
        }
        return (tokens, ids)
    }

    private static func isHan(_ v: UInt32) -> Bool {
        (0x4E00...0x9FFF).contains(v) || (0x3400...0x4DBF).contains(v)
            || (0x20000...0x2FA1F).contains(v) || (0xF900...0xFAFF).contains(v)
    }

    static func words(_ text: String) -> [String] {
        var out: [String] = []
        var buf = ""
        let decomposed = text.lowercased().decomposedStringWithCanonicalMapping
        for s in decomposed.unicodeScalars {
            if s.properties.generalCategory == .nonspacingMark { continue }
            if s.properties.isWhitespace {
                if !buf.isEmpty { out.append(buf); buf = "" }
            } else if isHan(s.value) || CharacterSet.punctuationCharacters.contains(s) {
                if !buf.isEmpty { out.append(buf); buf = "" }
                out.append(String(s))
            } else {
                buf.unicodeScalars.append(s)
            }
        }
        if !buf.isEmpty { out.append(buf) }
        return out
    }
}
