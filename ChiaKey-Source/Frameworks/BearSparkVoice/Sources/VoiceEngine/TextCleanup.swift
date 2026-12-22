import Foundation

/// Turns the punctuated model text into what BearSpark types: Traditional
/// Chinese as written in Taiwan, English words spelled properly, and a space
/// between Han characters and English or digits, the way BearSpark's own auto
/// spacing writes them.
final class TextCleanup {
    private let converter: S2TWConverter
    private let casing: [String: String]
    private let englishWords: [String: String]
    let personal: PersonalLexicon?

    init(openCC: URL, casing casingURL: URL, englishWords englishURL: URL, personal: PersonalLexicon? = nil) throws {
        self.personal = personal
        converter = try S2TWConverter(directory: openCC)
        var c: [String: String] = [:]
        for w in try TextCleanup.lines(casingURL) { c[w.lowercased()] = w }
        casing = c
        var e: [String: String] = [:]
        for w in try TextCleanup.lines(englishURL) where !w.hasPrefix("@") {
            let key = w.lowercased()
            // SCOWL lists a few words twice (china, China); keep the plain one
            if e[key] == nil || w == key { e[key] = w }
        }
        englishWords = e
    }

    static func lines(_ url: URL) throws -> [String] {
        try String(contentsOf: url, encoding: .utf8).split(separator: "\n").compactMap {
            let t = $0.trimmingCharacters(in: .whitespaces)
            return t.isEmpty || t.hasPrefix("#") ? nil : t
        }
    }

    /// Returns the text and how many of the user's words went into it.
    func clean(_ punctuated: String) -> (text: String, personalWords: Int) {
        var text = converter.convert(restoreCasing(punctuated))
        var replaced = 0
        if let personal {
            personal.refreshIfNeeded()
            (text, replaced) = personal.correct(text)
        }
        return (TextCleanup.autoSpace(text), replaced)
    }

    /// The recognizer hears every English word in capitals and the punctuator
    /// lower-cases them. A listed word takes the listed spelling; a word of three
    /// letters or more that the English word list knows is an ordinary word;
    /// anything else (USB, AI, PDF) is an acronym and stays in capitals.
    func restoreCasing(_ text: String) -> String {
        var out = ""
        var word = ""
        func flush() {
            guard !word.isEmpty else { return }
            let key = word.lowercased()
            if let listed = casing[key] {
                out += listed
            } else if key.count >= 3, let known = englishWords[key] {
                out += known
            } else {
                out += word.uppercased()
            }
            word = ""
        }
        for s in text.unicodeScalars {
            if Punctuator.isAsciiAlphanumeric(s) || (s == "'" && !word.isEmpty) {
                word.unicodeScalars.append(s)
            } else {
                flush()
                out.unicodeScalars.append(s)
            }
        }
        flush()
        return out
    }

    // Same rule as ManjusriNeedsSpaceBetween in OVIMSmartMandarin.h.
    private static let unitsAfterNumbers: Set<Character> = ["年", "月", "日", "號", "時", "點", "分", "秒"]

    static func isHan(_ c: Character) -> Bool {
        guard let v = c.unicodeScalars.first?.value else { return false }
        return (0x3400...0x4DBF).contains(v) || (0x4E00...0x9FFF).contains(v)
            || (0xF900...0xFAFF).contains(v) || (0x20000...0x3FFFF).contains(v)
    }

    static func isAsciiAlphanumeric(_ c: Character) -> Bool {
        c.unicodeScalars.count == 1 && Punctuator.isAsciiAlphanumeric(c.unicodeScalars.first)
    }

    static func autoSpace(_ text: String) -> String {
        var out = ""
        var previous: Character?
        for c in text {
            if let p = previous {
                if isHan(p) && isAsciiAlphanumeric(c) {
                    out.append(" ")
                } else if isAsciiAlphanumeric(p) && isHan(c) && !(p.isNumber && unitsAfterNumbers.contains(c)) {
                    out.append(" ")
                }
            }
            out.append(c)
            previous = c
        }
        return out
    }
}

/// OpenCC's s2tw on its own dictionaries: forward longest match over STPhrases and
/// STCharacters, then over TWVariantsPhrases and TWVariants on the result.
/// Not s2twp: that one also swaps vocabulary (文件 → 檔案), which rewrites what
/// the speaker said.
struct S2TWConverter {
    private struct Table {
        var map: [String: String] = [:]
        var longest = 1

        mutating func add(_ url: URL) throws {
            for line in try String(contentsOf: url, encoding: .utf8).split(separator: "\n") where !line.hasPrefix("#") {
                let parts = line.split(separator: "\t", maxSplits: 1)
                guard parts.count == 2, let first = parts[1].split(separator: " ").first else { continue }
                let key = String(parts[0])
                if map[key] == nil { map[key] = String(first) }
                longest = max(longest, key.count)
            }
        }

        func convert(_ text: String) -> String {
            let chars = Array(text)
            var out = ""
            var i = 0
            while i < chars.count {
                var matched = false
                var n = min(longest, chars.count - i)
                while n > 0 {
                    if let v = map[String(chars[i..<(i + n)])] {
                        out += v; i += n; matched = true
                        break
                    }
                    n -= 1
                }
                if !matched { out.append(chars[i]); i += 1 }
            }
            return out
        }
    }

    private var simplifiedToTraditional = Table()
    private var taiwanVariants = Table()

    init(directory: URL) throws {
        try simplifiedToTraditional.add(directory.appendingPathComponent("STPhrases.txt"))
        try simplifiedToTraditional.add(directory.appendingPathComponent("STCharacters.txt"))
        try taiwanVariants.add(directory.appendingPathComponent("TWVariantsPhrases.txt"))
        try taiwanVariants.add(directory.appendingPathComponent("TWVariants.txt"))
    }

    func convert(_ text: String) -> String {
        taiwanVariants.convert(simplifiedToTraditional.convert(text))
    }
}
